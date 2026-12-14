/* bs_json.c — Fast streaming JSON pull reader (RFC 8259, UTF-8 + \uXXXX surrogate pairs). */
#include "bs_json.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BSJ_MAX_DEPTH 64

static void fail(bs_jr *r, const char *msg)
{
    if (r->failed) return;
    r->failed = 1;
    snprintf(r->err, sizeof r->err, "offset %zu: %s", r->pos, msg);
}

static void skip_ws(bs_jr *r)
{
    while (r->pos < r->len) {
        char c = r->s[r->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') r->pos++;
        else break;
    }
}

void bs_jr_init(bs_jr *r, const char *s, size_t len)
{
    memset(r, 0, sizeof *r);
    r->s = s ? s : "";
    r->len = s ? len : 0;
}

bsj_type bs_jr_peek(bs_jr *r)
{
    if (r->failed) return BSJ_ERR;
    skip_ws(r);
    if (r->pos >= r->len) return BSJ_EOF;
    unsigned char c = (unsigned char)r->s[r->pos];
    if (c == '"') return BSJ_STR;
    if (c == '{') return BSJ_OBJ;
    if (c == '[') return BSJ_ARR;
    if (c == 't' || c == 'f') return BSJ_BOOL;
    if (c == 'n') return BSJ_NULL;
    if (c == '-' || (c >= '0' && c <= '9')) return BSJ_NUM;
    fail(r, "unexpected character");
    return BSJ_ERR;
}

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return -1;
    }
    *out = v;
    return 0;
}

static size_t utf8_enc(unsigned cp, char *o)
{
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        o[0] = (char)(0xC0 | (cp >> 6));
        o[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12));
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18));
    o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Decode JSON string. If out != NULL, write up to cap-1 bytes (no split UTF-8); if alloc_out != NULL,
 * dynamically grow up to max_alloc. Always advances r->pos past closing '"'. */
static int parse_str_impl(bs_jr *r, char *out, size_t cap, char **alloc_out, size_t max_alloc)
{
    if (r->failed) return -1;
    skip_ws(r);
    if (r->pos >= r->len || r->s[r->pos] != '"') {
        fail(r, "expected string");
        return -1;
    }
    r->pos++;

    char *dyn = NULL;
    size_t dcap = 0;
    size_t n = 0;
    if (alloc_out) {
        dcap = 64;
        dyn = malloc(dcap);
        if (!dyn) { fail(r, "oom"); return -1; }
        dyn[0] = 0;
    } else if (out && cap > 0) {
        out[0] = 0;
    }

    int trunc = 0;
    while (r->pos < r->len) {
        unsigned char c = (unsigned char)r->s[r->pos];
        if (c == '"') {
            r->pos++;
            if (alloc_out) {
                dyn[n] = 0;
                *alloc_out = dyn;
            } else if (out && cap > 0) {
                out[n] = 0;
            }
            return 0;
        }
        if (c < 0x20) {
            fail(r, "unescaped control char in string");
            free(dyn);
            return -1;
        }

        char seq[4];
        size_t slen = 0;
        if (c == '\\') {
            r->pos++;
            if (r->pos >= r->len) { fail(r, "unterminated escape"); free(dyn); return -1; }
            char e = r->s[r->pos++];
            switch (e) {
            case '"': case '\\': case '/': seq[0] = e; slen = 1; break;
            case 'b': seq[0] = '\b'; slen = 1; break;
            case 'f': seq[0] = '\f'; slen = 1; break;
            case 'n': seq[0] = '\n'; slen = 1; break;
            case 'r': seq[0] = '\r'; slen = 1; break;
            case 't': seq[0] = '\t'; slen = 1; break;
            case 'u': {
                if (r->pos + 4 > r->len) { fail(r, "short \\u escape"); free(dyn); return -1; }
                unsigned cp = 0;
                if (hex4(r->s + r->pos, &cp) < 0) { fail(r, "bad \\u hex"); free(dyn); return -1; }
                r->pos += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (r->pos + 6 <= r->len && r->s[r->pos] == '\\' && r->s[r->pos + 1] == 'u') {
                        unsigned low = 0;
                        if (hex4(r->s + r->pos + 2, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                            r->pos += 6;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else {
                            cp = 0xFFFD;
                        }
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                if (cp == 0) cp = ' ';
                slen = utf8_enc(cp, seq);
                break;
            }
            default:
                fail(r, "invalid escape");
                free(dyn);
                return -1;
            }
        } else if (c < 0x80) {
            seq[0] = (char)c;
            slen = 1;
            r->pos++;
        } else {
            size_t ulen = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
            if (ulen == 1 || r->pos + ulen > r->len) {
                /* Replace stray/invalid UTF-8 byte gracefully rather than failing whole feed */
                seq[0] = '?'; slen = 1; r->pos++;
            } else {
                int valid = 1;
                for (size_t i = 1; i < ulen; i++) {
                    if (((unsigned char)r->s[r->pos + i] & 0xC0) != 0x80) { valid = 0; break; }
                }
                if (!valid) {
                    seq[0] = '?'; slen = 1; r->pos++;
                } else {
                    memcpy(seq, r->s + r->pos, ulen);
                    slen = ulen;
                    r->pos += ulen;
                }
            }
        }

        if (!trunc) {
            if (alloc_out) {
                if (n + slen + 1 > max_alloc) {
                    trunc = 1;
                } else {
                    if (n + slen + 1 > dcap) {
                        size_t nc = dcap;
                        while (nc < n + slen + 1) nc *= 2;
                        if (nc > max_alloc) nc = max_alloc;
                        char *nb = realloc(dyn, nc);
                        if (!nb) { fail(r, "oom"); free(dyn); return -1; }
                        dyn = nb;
                        dcap = nc;
                    }
                    memcpy(dyn + n, seq, slen);
                    n += slen;
                }
            } else if (out && cap > 0) {
                if (n + slen + 1 <= cap) {
                    memcpy(out + n, seq, slen);
                    n += slen;
                } else {
                    trunc = 1;
                }
            }
        }
    }

    fail(r, "unterminated string");
    free(dyn);
    return -1;
}

int bs_jr_str(bs_jr *r, char *out, size_t cap)
{
    return parse_str_impl(r, out, cap, NULL, 0);
}

char *bs_jr_str_alloc(bs_jr *r, size_t max_bytes)
{
    if (max_bytes < 4) max_bytes = 4;
    char *res = NULL;
    if (parse_str_impl(r, NULL, 0, &res, max_bytes) < 0) return NULL;
    return res;
}

int bs_jr_num(bs_jr *r, double *out)
{
    if (r->failed) return -1;
    skip_ws(r);
    size_t start = r->pos;
    if (r->pos < r->len && r->s[r->pos] == '-') r->pos++;
    if (r->pos >= r->len || !isdigit((unsigned char)r->s[r->pos])) {
        fail(r, "expected number");
        return -1;
    }
    if (r->s[r->pos] == '0') {
        r->pos++;
    } else {
        while (r->pos < r->len && isdigit((unsigned char)r->s[r->pos])) r->pos++;
    }
    if (r->pos < r->len && r->s[r->pos] == '.') {
        r->pos++;
        if (r->pos >= r->len || !isdigit((unsigned char)r->s[r->pos])) {
            fail(r, "expected fraction digits");
            return -1;
        }
        while (r->pos < r->len && isdigit((unsigned char)r->s[r->pos])) r->pos++;
    }
    if (r->pos < r->len && (r->s[r->pos] == 'e' || r->s[r->pos] == 'E')) {
        r->pos++;
        if (r->pos < r->len && (r->s[r->pos] == '+' || r->s[r->pos] == '-')) r->pos++;
        if (r->pos >= r->len || !isdigit((unsigned char)r->s[r->pos])) {
            fail(r, "expected exponent digits");
            return -1;
        }
        while (r->pos < r->len && isdigit((unsigned char)r->s[r->pos])) r->pos++;
    }
    size_t n = r->pos - start;
    char buf[128];
    if (n >= sizeof buf) n = sizeof buf - 1;
    memcpy(buf, r->s + start, n);
    buf[n] = 0;
    errno = 0;
    double v = strtod(buf, NULL);
    if (!isfinite(v)) { fail(r, "number overflow"); return -1; }
    if (out) *out = v;
    return 0;
}

int bs_jr_bool(bs_jr *r, int *out)
{
    if (r->failed) return -1;
    skip_ws(r);
    if (r->pos + 4 <= r->len && memcmp(r->s + r->pos, "true", 4) == 0) {
        r->pos += 4;
        if (out) *out = 1;
        return 0;
    }
    if (r->pos + 5 <= r->len && memcmp(r->s + r->pos, "false", 5) == 0) {
        r->pos += 5;
        if (out) *out = 0;
        return 0;
    }
    fail(r, "expected boolean");
    return -1;
}

int bs_jr_null(bs_jr *r)
{
    if (r->failed) return -1;
    skip_ws(r);
    if (r->pos + 4 <= r->len && memcmp(r->s + r->pos, "null", 4) == 0) {
        r->pos += 4;
        return 0;
    }
    fail(r, "expected null");
    return -1;
}

int bs_jr_obj_begin(bs_jr *r)
{
    if (r->failed) return -1;
    skip_ws(r);
    if (r->pos >= r->len || r->s[r->pos] != '{') {
        fail(r, "expected '{'");
        return -1;
    }
    if (r->depth >= BSJ_MAX_DEPTH) { fail(r, "depth > 64"); return -1; }
    r->first[r->depth++] = 1;
    r->pos++;
    return 0;
}

int bs_jr_obj_next(bs_jr *r, char *key, size_t keycap)
{
    if (r->failed || r->depth <= 0) return -1;
    skip_ws(r);
    if (r->pos >= r->len) { fail(r, "unterminated object"); return -1; }
    if (r->s[r->pos] == '}') { r->pos++; r->depth--; return 0; }
    if (!r->first[r->depth - 1]) {
        if (r->s[r->pos] != ',') { fail(r, "expected ',' or '}'"); return -1; }
        r->pos++;
        skip_ws(r);
        if (r->pos >= r->len || r->s[r->pos] == '}') {
            fail(r, "trailing comma in object");
            return -1;
        }
    }
    r->first[r->depth - 1] = 0;
    if (r->pos >= r->len || r->s[r->pos] != '"') {
        fail(r, "expected object key");
        return -1;
    }
    if (bs_jr_str(r, key, keycap) < 0) return -1;
    skip_ws(r);
    if (r->pos >= r->len || r->s[r->pos] != ':') {
        fail(r, "expected ':'");
        return -1;
    }
    r->pos++;
    return 1;
}

int bs_jr_arr_begin(bs_jr *r)
{
    if (r->failed) return -1;
    skip_ws(r);
    if (r->pos >= r->len || r->s[r->pos] != '[') {
        fail(r, "expected '['");
        return -1;
    }
    if (r->depth >= BSJ_MAX_DEPTH) { fail(r, "depth > 64"); return -1; }
    r->first[r->depth++] = 1;
    r->pos++;
    return 0;
}

int bs_jr_arr_next(bs_jr *r)
{
    if (r->failed || r->depth <= 0) return -1;
    skip_ws(r);
    if (r->pos >= r->len) { fail(r, "unterminated array"); return -1; }
    if (r->s[r->pos] == ']') { r->pos++; r->depth--; return 0; }
    if (!r->first[r->depth - 1]) {
        if (r->s[r->pos] != ',') { fail(r, "expected ',' or ']'"); return -1; }
        r->pos++;
        skip_ws(r);
        if (r->pos >= r->len || r->s[r->pos] == ']') {
            fail(r, "trailing comma in array");
            return -1;
        }
    }
    r->first[r->depth - 1] = 0;
    return 1;
}

int bs_jr_skip(bs_jr *r)
{
    if (r->failed) return -1;
    /* Iterative state stack: 0 = array expecting value/], 1 = object expecting key/},
     * 2 = array expecting ,/], 3 = object expecting ,/} */
    enum { ST_ARR_VAL = 0, ST_ARR_NEXT, ST_OBJ_KEY, ST_OBJ_NEXT };
    uint8_t stk[BSJ_MAX_DEPTH];
    int sp = 0;

    for (;;) {
        bsj_type t = bs_jr_peek(r);
        if (t == BSJ_ERR || t == BSJ_EOF) { fail(r, "unexpected EOF"); return -1; }
        if (t == BSJ_STR) {
            if (parse_str_impl(r, NULL, 0, NULL, 0) < 0) return -1;
        } else if (t == BSJ_NUM) {
            if (bs_jr_num(r, NULL) < 0) return -1;
        } else if (t == BSJ_BOOL) {
            if (bs_jr_bool(r, NULL) < 0) return -1;
        } else if (t == BSJ_NULL) {
            if (bs_jr_null(r) < 0) return -1;
        } else if (t == BSJ_ARR) {
            if (sp >= BSJ_MAX_DEPTH) { fail(r, "depth > 64"); return -1; }
            r->pos++;
            skip_ws(r);
            if (r->pos < r->len && r->s[r->pos] == ']') {
                r->pos++;
            } else {
                stk[sp++] = ST_ARR_NEXT;
                continue;
            }
        } else if (t == BSJ_OBJ) {
            if (sp >= BSJ_MAX_DEPTH) { fail(r, "depth > 64"); return -1; }
            r->pos++;
            skip_ws(r);
            if (r->pos < r->len && r->s[r->pos] == '}') {
                r->pos++;
            } else {
                stk[sp++] = ST_OBJ_KEY;
                goto obj_key;
            }
        }

pop_loop:
        if (sp == 0) return 0;
        if (stk[sp - 1] == ST_ARR_NEXT) {
            skip_ws(r);
            if (r->pos >= r->len) { fail(r, "unterminated array"); return -1; }
            if (r->s[r->pos] == ']') { r->pos++; sp--; goto pop_loop; }
            if (r->s[r->pos] != ',') { fail(r, "expected ',' or ']'"); return -1; }
            r->pos++;
            continue;
        } else { /* ST_OBJ_KEY / ST_OBJ_NEXT */
            skip_ws(r);
            if (r->pos >= r->len) { fail(r, "unterminated object"); return -1; }
            if (r->s[r->pos] == '}') { r->pos++; sp--; goto pop_loop; }
            if (r->s[r->pos] != ',') { fail(r, "expected ',' or '}'"); return -1; }
            r->pos++;
obj_key:
            skip_ws(r);
            if (r->pos >= r->len || r->s[r->pos] != '"') { fail(r, "expected key"); return -1; }
            if (parse_str_impl(r, NULL, 0, NULL, 0) < 0) return -1;
            skip_ws(r);
            if (r->pos >= r->len || r->s[r->pos] != ':') { fail(r, "expected ':'"); return -1; }
            r->pos++;
            stk[sp - 1] = ST_OBJ_NEXT;
            continue;
        }
    }
}
