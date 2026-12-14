/* bs_json.h — Fast streaming JSON pull reader (no 1 MB cap; skips unused subtrees cleanly). */
#ifndef BS_JSON_H
#define BS_JSON_H

#include <stddef.h>

typedef enum {
    BSJ_ERR = -1,
    BSJ_EOF = 0,
    BSJ_NULL,
    BSJ_BOOL,
    BSJ_NUM,
    BSJ_STR,
    BSJ_ARR,
    BSJ_OBJ
} bsj_type;

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    int depth;
    unsigned char first[64];
    int failed;
    char err[128];
} bs_jr;

/* Initialize streaming JSON reader over UTF-8 buffer [s, s+len). */
void bs_jr_init(bs_jr *r, const char *s, size_t len);

/* Peek type of next value without consuming it. */
bsj_type bs_jr_peek(bs_jr *r);

/* Enter an object ('{'); returns 0 on success, -1 on error. */
int bs_jr_obj_begin(bs_jr *r);

/* Read next object key into key[keycap]; returns 1 if key read (and ':' consumed), 0 on '}', -1 on error. */
int bs_jr_obj_next(bs_jr *r, char *key, size_t keycap);

/* Enter an array ('['); returns 0 on success, -1 on error. */
int bs_jr_arr_begin(bs_jr *r);

/* Check if next array element exists; consumes ',' if needed. Returns 1 if element ready, 0 on ']', -1 on error. */
int bs_jr_arr_next(bs_jr *r);

/* Read JSON string into out[cap] (truncates safely at UTF-8 boundary if longer, still consumes whole string).
 * Returns 0 on success, -1 on error. */
int bs_jr_str(bs_jr *r, char *out, size_t cap);

/* Read JSON string into newly malloc'd buffer (up to max_bytes; longer truncated safely). NULL on error. */
char *bs_jr_str_alloc(bs_jr *r, size_t max_bytes);

/* Read JSON number into *out; returns 0 on success, -1 on error. */
int bs_jr_num(bs_jr *r, double *out);

/* Read JSON boolean into *out (0/1); returns 0 on success, -1 on error. */
int bs_jr_bool(bs_jr *r, int *out);

/* Read JSON null; returns 0 on success, -1 on error. */
int bs_jr_null(bs_jr *r);

/* Skip any complete JSON value (including nested objects/arrays) without heap allocation. Returns 0 or -1. */
int bs_jr_skip(bs_jr *r);

#endif
