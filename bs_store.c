/* bs_store.c — Broadsheet offline bundle reader and atomic library.json store. */
#include "bs_store.h"
#include "bs_json.h"
#include "bs_model.h"
#include "g80app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BS_MAX_FRONT_BYTES   (32u * 1024u * 1024u)
#define BS_MAX_ARTICLE_BYTES (4u * 1024u * 1024u)
#define BS_MAX_SMALL_BYTES   (1024u * 1024u)

static char *dup_str(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static int file_exists(const char *p)
{
    struct stat sb;
    return p && *p && stat(p, &sb) == 0 && S_ISREG(sb.st_mode);
}

static int has_front_json(const char *dir)
{
    if (!dir || !*dir) return 0;
    char p[600];
    if (snprintf(p, sizeof p, "%s/front.json", dir) >= (int)sizeof p) return 0;
    return file_exists(p);
}

/* Derive <medium> by walking up two path components from <medium>/<top>/<id>. */
static int parent_two_up(const char *path, char *out, size_t cap)
{
    if (!path || !*path) return -1;
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t n = strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    for (int step = 0; step < 2; step++) {
        char *sl = strrchr(tmp, '/');
        if (!sl) return -1;
        if (sl == tmp) { tmp[1] = 0; break; }
        *sl = 0;
    }
    snprintf(out, cap, "%s", tmp);
    return 0;
}

static void find_data_dir(const char *app_dir, const char *data_dir_env, const char *override_data,
                          char *out, size_t cap)
{
    const char *env_bd = getenv("G80_BROADSHEET_DATA");
    const char *cands[6];
    char buf1[600] = "", buf2[600] = "", buf3[600] = "", med[512] = "";
    int nc = 0;

    if (override_data && *override_data) cands[nc++] = override_data;
    if (env_bd && *env_bd) cands[nc++] = env_bd;
    if (data_dir_env && *data_dir_env) {
        snprintf(buf1, sizeof buf1, "%s/news", data_dir_env);
        cands[nc++] = buf1;
        cands[nc++] = data_dir_env;
    }
    if (app_dir && parent_two_up(app_dir, med, sizeof med) == 0) {
        snprintf(buf2, sizeof buf2, "%s/g80news/data", med);
        cands[nc++] = buf2;
    }
    if (app_dir && *app_dir) {
        snprintf(buf3, sizeof buf3, "%s/data", app_dir);
        cands[nc++] = buf3;
    }

    for (int i = 0; i < nc; i++) {
        if (has_front_json(cands[i])) {
            snprintf(out, cap, "%s", cands[i]);
            return;
        }
    }
    if (override_data && *override_data) snprintf(out, cap, "%s", override_data);
    else if (env_bd && *env_bd) snprintf(out, cap, "%s", env_bd);
    else if (buf1[0]) snprintf(out, cap, "%s", buf1);
    else snprintf(out, cap, "%s", buf3[0] ? buf3 : ".");
}

static int valid_rel_path(const char *rel)
{
    if (!rel || !*rel || rel[0] == '/') return 0;
    if (strstr(rel, "..") != NULL) {
        /* Reject any '..' path segment */
        const char *p = rel;
        while (*p) {
            const char *sl = strchr(p, '/');
            size_t seg = sl ? (size_t)(sl - p) : strlen(p);
            if (seg == 2 && p[0] == '.' && p[1] == '.') return 0;
            if (!sl) break;
            p = sl + 1;
        }
    }
    return 1;
}

int bs_store_media_path(const bs_store *st, const char *rel, char *out, size_t cap)
{
    if (!st || !valid_rel_path(rel) || !out || cap == 0) return 0;
    int n = snprintf(out, cap, "%s/%s", st->data_dir, rel);
    if (n < 0 || (size_t)n >= cap) { out[0] = 0; return 0; }
    if (!file_exists(out)) { out[0] = 0; return 0; }
    return 1;
}

/* ---------------------------------------------------------------- Free helpers */

static void free_story(bs_story *s)
{
    free(s->id);
    free(s->title);
    free(s->excerpt);
    free(s->byline);
    free(s->channel_name);
    free(s->published_at);
    free(s->access);
    free(s->completeness);
    free(s->accent);
    free(s->local_thumb);
    free(s->local_image);
    memset(s, 0, sizeof *s);
}

static void free_section(bs_section *sec)
{
    free(sec->id);
    free(sec->title);
    for (int i = 0; i < sec->nstories; i++) free_story(&sec->stories[i]);
    free(sec->stories);
    memset(sec, 0, sizeof *sec);
}

static void free_article(bs_article *a)
{
    if (!a) return;
    free(a->id);
    free(a->title);
    free(a->completeness);
    free(a->byline);
    free(a->subtitle);
    free(a->local_thumb);
    free(a->local_image);
    for (int i = 0; i < a->nblocks; i++) {
        free(a->blocks[i].text);
        free(a->blocks[i].local_path);
        free(a->blocks[i].local_poster);
        free(a->blocks[i].local_video);
        free(a->blocks[i].caption);
    }
    free(a->blocks);
    free(a);
}

/* ---------------------------------------------------------------- JSON loaders */

static int parse_manifest(bs_store *st)
{
    char p[600];
    snprintf(p, sizeof p, "%s/manifest.json", st->data_dir);
    size_t len = 0;
    char *raw = g80_read_file(p, BS_MAX_SMALL_BYTES, &len);
    if (!raw) return -1;

    bs_jr jr;
    bs_jr_init(&jr, raw, len);
    if (bs_jr_obj_begin(&jr) < 0) { free(raw); return -1; }
    char key[64];
    double synced_ms = 0;
    char synced_str[64] = "";
    int r;
    while ((r = bs_jr_obj_next(&jr, key, sizeof key)) > 0) {
        if (strcmp(key, "synced_at_ms") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
            bs_jr_num(&jr, &synced_ms);
        } else if (strcmp(key, "synced_at") == 0 && bs_jr_peek(&jr) == BSJ_STR) {
            bs_jr_str(&jr, synced_str, sizeof synced_str);
        } else if (strcmp(key, "section_count") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
            double v = 0; bs_jr_num(&jr, &v); st->stat_sections = (int)v;
        } else if (strcmp(key, "article_count") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
            double v = 0; bs_jr_num(&jr, &v); st->stat_articles = (int)v;
        } else if (strcmp(key, "image_count") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
            double v = 0; bs_jr_num(&jr, &v); st->stat_images = (int)v;
        } else if (strcmp(key, "video_count") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
            double v = 0; bs_jr_num(&jr, &v); st->stat_videos = (int)v;
        } else {
            if (bs_jr_skip(&jr) < 0) break;
        }
    }
    if (synced_ms > 0) st->synced_at_ms = (int64_t)synced_ms;
    else if (synced_str[0]) st->synced_at_ms = bs_parse_date_ms(synced_str);
    free(raw);
    return r < 0 ? -1 : 0;
}

static int parse_story_obj(bs_jr *jr, bs_story *out)
{
    memset(out, 0, sizeof *out);
    if (bs_jr_obj_begin(jr) < 0) return -1;
    char key[64];
    int r;
    while ((r = bs_jr_obj_next(jr, key, sizeof key)) > 0) {
        bsj_type t = bs_jr_peek(jr);
        if (strcmp(key, "id") == 0 && t == BSJ_STR) {
            free(out->id); out->id = bs_jr_str_alloc(jr, 256);
        } else if (strcmp(key, "title") == 0 && t == BSJ_STR) {
            free(out->title); out->title = bs_jr_str_alloc(jr, 2048);
        } else if (strcmp(key, "excerpt") == 0 && t == BSJ_STR) {
            free(out->excerpt); out->excerpt = bs_jr_str_alloc(jr, 4096);
        } else if (strcmp(key, "byline") == 0 && t == BSJ_STR) {
            free(out->byline); out->byline = bs_jr_str_alloc(jr, 1024);
        } else if (strcmp(key, "published_at") == 0 && t == BSJ_STR) {
            free(out->published_at); out->published_at = bs_jr_str_alloc(jr, 128);
            if (out->published_at) out->published_ms = bs_parse_date_ms(out->published_at);
        } else if (strcmp(key, "access") == 0 && t == BSJ_STR) {
            free(out->access); out->access = bs_jr_str_alloc(jr, 64);
        } else if (strcmp(key, "completeness") == 0 && t == BSJ_STR) {
            free(out->completeness); out->completeness = bs_jr_str_alloc(jr, 64);
        } else if (strcmp(key, "local_thumb") == 0 && t == BSJ_STR) {
            free(out->local_thumb); out->local_thumb = bs_jr_str_alloc(jr, 512);
        } else if (strcmp(key, "local_image") == 0 && t == BSJ_STR) {
            free(out->local_image); out->local_image = bs_jr_str_alloc(jr, 512);
        } else if (strcmp(key, "reading_minutes") == 0 && t == BSJ_NUM) {
            double v = 0; bs_jr_num(jr, &v); out->reading_minutes = (int)v;
        } else if (strcmp(key, "has_video") == 0 && t == BSJ_BOOL) {
            bs_jr_bool(jr, &out->has_video);
        } else if (strcmp(key, "channel") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(jr) < 0) return -1;
            char ck[64]; int cr;
            while ((cr = bs_jr_obj_next(jr, ck, sizeof ck)) > 0) {
                if (strcmp(ck, "name") == 0 && bs_jr_peek(jr) == BSJ_STR) {
                    free(out->channel_name); out->channel_name = bs_jr_str_alloc(jr, 256);
                } else if (bs_jr_skip(jr) < 0) { return -1; }
            }
            if (cr < 0) return -1;
        } else if (strcmp(key, "colors") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(jr) < 0) return -1;
            char ck[64]; int cr;
            while ((cr = bs_jr_obj_next(jr, ck, sizeof ck)) > 0) {
                if (strcmp(ck, "accent") == 0 && bs_jr_peek(jr) == BSJ_STR) {
                    free(out->accent); out->accent = bs_jr_str_alloc(jr, 32);
                } else if (bs_jr_skip(jr) < 0) { return -1; }
            }
            if (cr < 0) return -1;
        } else if (strcmp(key, "image") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(jr) < 0) return -1;
            char ik[64]; int ir;
            while ((ir = bs_jr_obj_next(jr, ik, sizeof ik)) > 0) {
                if (strcmp(ik, "width") == 0 && bs_jr_peek(jr) == BSJ_NUM) {
                    double v = 0; bs_jr_num(jr, &v); out->img_w = (int)v;
                } else if (strcmp(ik, "height") == 0 && bs_jr_peek(jr) == BSJ_NUM) {
                    double v = 0; bs_jr_num(jr, &v); out->img_h = (int)v;
                } else if (bs_jr_skip(jr) < 0) { return -1; }
            }
            if (ir < 0) return -1;
        } else {
            if (bs_jr_skip(jr) < 0) return -1;
        }
    }
    return r < 0 ? -1 : 0;
}

static int parse_section_obj(bs_jr *jr, bs_section *sec)
{
    memset(sec, 0, sizeof *sec);
    if (bs_jr_obj_begin(jr) < 0) return -1;
    char key[64];
    int r;
    while ((r = bs_jr_obj_next(jr, key, sizeof key)) > 0) {
        bsj_type t = bs_jr_peek(jr);
        if (strcmp(key, "id") == 0 && t == BSJ_STR) {
            free(sec->id); sec->id = bs_jr_str_alloc(jr, 128);
        } else if (strcmp(key, "title") == 0 && t == BSJ_STR) {
            free(sec->title); sec->title = bs_jr_str_alloc(jr, 256);
        } else if (strcmp(key, "articles") == 0 && t == BSJ_ARR) {
            if (bs_jr_arr_begin(jr) < 0) return -1;
            int ar;
            while ((ar = bs_jr_arr_next(jr)) > 0) {
                bs_story st;
                if (parse_story_obj(jr, &st) < 0) { free_story(&st); return -1; }
                if (sec->nstories == sec->cap) {
                    int nc = sec->cap ? sec->cap * 2 : 16;
                    bs_story *ns = realloc(sec->stories, (size_t)nc * sizeof *ns);
                    if (!ns) { free_story(&st); return -1; }
                    sec->stories = ns;
                    sec->cap = nc;
                }
                sec->stories[sec->nstories++] = st;
            }
            if (ar < 0) return -1;
        } else {
            if (bs_jr_skip(jr) < 0) return -1;
        }
    }
    return r < 0 ? -1 : 0;
}

static int parse_front(bs_store *st)
{
    char p[600];
    snprintf(p, sizeof p, "%s/front.json", st->data_dir);
    size_t len = 0;
    char *raw = g80_read_file(p, BS_MAX_FRONT_BYTES, &len);
    if (!raw) return -1;

    bs_jr jr;
    bs_jr_init(&jr, raw, len);
    if (bs_jr_obj_begin(&jr) < 0) { free(raw); return -1; }

    int sec_cap = 0;
    char key[64];
    int r;
    while ((r = bs_jr_obj_next(&jr, key, sizeof key)) > 0) {
        if (strcmp(key, "sections") == 0 && bs_jr_peek(&jr) == BSJ_ARR) {
            if (bs_jr_arr_begin(&jr) < 0) { free(raw); return -1; }
            int ar;
            while ((ar = bs_jr_arr_next(&jr)) > 0) {
                bs_section sec;
                if (parse_section_obj(&jr, &sec) < 0) { free_section(&sec); free(raw); return -1; }
                if (sec.nstories <= 0) {
                    free_section(&sec);
                    continue;
                }
                if (st->nsections == sec_cap) {
                    int nc = sec_cap ? sec_cap * 2 : 16;
                    bs_section *ns = realloc(st->sections, (size_t)nc * sizeof *ns);
                    if (!ns) { free_section(&sec); free(raw); return -1; }
                    st->sections = ns;
                    sec_cap = nc;
                }
                st->sections[st->nsections++] = sec;
            }
            if (ar < 0) { free(raw); return -1; }
        } else {
            if (bs_jr_skip(&jr) < 0) { free(raw); return -1; }
        }
    }
    free(raw);
    st->data_found = 1;
    if (st->stat_sections == 0) st->stat_sections = st->nsections;
    return r < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- Library load / save */

static void parse_library_file(bs_store *st, const char *path)
{
    size_t len = 0;
    char *raw = g80_read_file(path, BS_MAX_SMALL_BYTES, &len);
    if (!raw) return;

    bs_jr jr;
    bs_jr_init(&jr, raw, len);
    if (bs_jr_obj_begin(&jr) < 0) { free(raw); return; }

    char key[64];
    int r;
    while ((r = bs_jr_obj_next(&jr, key, sizeof key)) > 0) {
        bsj_type t = bs_jr_peek(&jr);
        if (strcmp(key, "read") == 0 && t == BSJ_ARR) {
            if (bs_jr_arr_begin(&jr) < 0) break;
            int ar;
            while ((ar = bs_jr_arr_next(&jr)) > 0) {
                if (bs_jr_peek(&jr) == BSJ_STR) {
                    char *id = bs_jr_str_alloc(&jr, 256);
                    if (id && *id) bs_store_mark_read(st, id, 1, 0);
                    free(id);
                } else if (bs_jr_skip(&jr) < 0) { break; }
            }
        } else if (strcmp(key, "progress") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(&jr) < 0) break;
            char pk[256]; int pr;
            while ((pr = bs_jr_obj_next(&jr, pk, sizeof pk)) > 0) {
                if (bs_jr_peek(&jr) == BSJ_NUM) {
                    double v = 0; bs_jr_num(&jr, &v);
                    bs_store_set_progress(st, pk, v, 0);
                } else if (bs_jr_skip(&jr) < 0) { break; }
            }
        } else if (strcmp(key, "prefs") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(&jr) < 0) break;
            char pk[64]; int pr;
            while ((pr = bs_jr_obj_next(&jr, pk, sizeof pk)) > 0) {
                bsj_type pt = bs_jr_peek(&jr);
                if (strcmp(pk, "text_step") == 0 && pt == BSJ_NUM) {
                    double v = 0; bs_jr_num(&jr, &v);
                    int iv = (int)v;
                    if (iv < 0) iv = 0;
                    if (iv >= BS_NUM_READER_SIZES) iv = BS_NUM_READER_SIZES - 1;
                    st->text_step = iv;
                } else if (strcmp(pk, "theme_mode") == 0 && pt == BSJ_STR) {
                    char v[32]; bs_jr_str(&jr, v, sizeof v);
                    if (strcmp(v, "light") == 0) st->theme_mode = BS_THEME_LIGHT;
                    else if (strcmp(v, "dark") == 0) st->theme_mode = BS_THEME_DARK;
                    else st->theme_mode = BS_THEME_AUTO;
                } else if (strcmp(pk, "layout_mode") == 0 && pt == BSJ_STR) {
                    char v[32]; bs_jr_str(&jr, v, sizeof v);
                    st->layout_mode = (strcmp(v, "big") == 0) ? BS_LAYOUT_BIG : BS_LAYOUT_DYNAMIC;
                } else if (strcmp(pk, "read_mode") == 0 && pt == BSJ_STR) {
                    char v[32]; bs_jr_str(&jr, v, sizeof v);
                    if (strcmp(v, "keep") == 0) st->read_mode = BS_READ_KEEP;
                    else if (strcmp(v, "hide") == 0) st->read_mode = BS_READ_HIDE;
                    else st->read_mode = BS_READ_DIM;
                } else if (strcmp(pk, "jog_invert") == 0 && pt == BSJ_BOOL) {
                    bs_jr_bool(&jr, &st->jog_invert);
                } else if (bs_jr_skip(&jr) < 0) { break; }
            }
        } else if (strcmp(key, "last_story") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(&jr) < 0) break;
            char lk[32]; int lr;
            int sec_i = 0;
            char sid[128] = "";
            while ((lr = bs_jr_obj_next(&jr, lk, sizeof lk)) > 0) {
                if (strcmp(lk, "section") == 0 && bs_jr_peek(&jr) == BSJ_NUM) {
                    double v = 0; bs_jr_num(&jr, &v); sec_i = (int)v;
                } else if (strcmp(lk, "id") == 0 && bs_jr_peek(&jr) == BSJ_STR) {
                    bs_jr_str(&jr, sid, sizeof sid);
                } else if (bs_jr_skip(&jr) < 0) { break; }
            }
            if (sid[0]) {
                st->has_last_story = 1;
                st->last_section = sec_i;
                snprintf(st->last_story_id, sizeof st->last_story_id, "%s", sid);
            }
        } else {
            if (bs_jr_skip(&jr) < 0) break;
        }
    }
    st->lib_dirty = 0;
    free(raw);
}

typedef struct {
    char *b;
    size_t n;
    size_t cap;
    int err;
} strbuf;

static void sb_append(strbuf *sb, const char *s, size_t len)
{
    if (sb->err) return;
    if (sb->n + len + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 1024;
        while (nc < sb->n + len + 1) nc *= 2;
        char *nb = realloc(sb->b, nc);
        if (!nb) { sb->err = 1; return; }
        sb->b = nb;
        sb->cap = nc;
    }
    memcpy(sb->b + sb->n, s, len);
    sb->n += len;
    sb->b[sb->n] = 0;
}

static void sb_str(strbuf *sb, const char *s)
{
    sb_append(sb, s, strlen(s));
}

static void sb_quote(strbuf *sb, const char *s)
{
    char tmp[1024];
    tmp[0] = 0;                 /* g80j_quote appends at the buffer's first NUL: start empty */
    size_t need = g80j_quote(tmp, sizeof tmp, s ? s : "");
    if (need < sizeof tmp) {
        sb_append(sb, tmp, need);
    } else {
        char *big = malloc(need + 1);
        if (!big) { sb->err = 1; return; }
        big[0] = 0;
        g80j_quote(big, need + 1, s ? s : "");
        sb_append(sb, big, need);
        free(big);
    }
}

int bs_store_save_library(bs_store *st, int force)
{
    if (!st || !st->lib_path[0]) return -1;
    if (!force && !st->lib_dirty) return 0;

    strbuf sb = {0};
    sb_str(&sb, "{\n  \"read\": [");
    for (int i = 0; i < st->nread; i++) {
        if (i > 0) sb_str(&sb, ", ");
        sb_quote(&sb, st->read_ids[i]);
    }
    sb_str(&sb, "],\n  \"progress\": {");
    for (int i = 0; i < st->nprog; i++) {
        if (i > 0) sb_str(&sb, ", ");
        sb_quote(&sb, st->progress[i].id);
        char num[32];
        snprintf(num, sizeof num, ": %.4f", st->progress[i].frac);
        sb_str(&sb, num);
    }
    const char *th = st->theme_mode == BS_THEME_LIGHT ? "light" :
                     (st->theme_mode == BS_THEME_DARK ? "dark" : "auto");
    const char *ly = st->layout_mode == BS_LAYOUT_BIG ? "big" : "dynamic";
    const char *rm = st->read_mode == BS_READ_KEEP ? "keep" :
                     (st->read_mode == BS_READ_HIDE ? "hide" : "dim");
    char prefs[256];
    snprintf(prefs, sizeof prefs,
             "},\n  \"prefs\": {\n    \"text_step\": %d,\n    \"theme_mode\": \"%s\",\n"
             "    \"layout_mode\": \"%s\",\n    \"read_mode\": \"%s\",\n    \"jog_invert\": %s\n  }",
             st->text_step, th, ly, rm, st->jog_invert ? "true" : "false");
    sb_str(&sb, prefs);

    if (st->has_last_story && st->last_story_id[0]) {
        char ls[64];
        snprintf(ls, sizeof ls, ",\n  \"last_story\": {\n    \"section\": %d,\n    \"id\": ", st->last_section);
        sb_str(&sb, ls);
        sb_quote(&sb, st->last_story_id);
        sb_str(&sb, "\n  }");
    }
    sb_str(&sb, "\n}\n");

    int rc = -1;
    if (!sb.err && sb.b) {
        rc = g80_write_atomic(st->lib_path, sb.b, sb.n);
        if (rc == 0) st->lib_dirty = 0;
    }
    free(sb.b);
    return rc;
}

/* ---------------------------------------------------------------- Article loader */

static int add_art_block(bs_article *a, bs_art_block blk)
{
    if (a->nblocks == a->cap) {
        int nc = a->cap ? a->cap * 2 : 16;
        bs_art_block *nb = realloc(a->blocks, (size_t)nc * sizeof *nb);
        if (!nb) return -1;
        a->blocks = nb;
        a->cap = nc;
    }
    a->blocks[a->nblocks++] = blk;
    return 0;
}

static void free_block_fields(bs_art_block *b)
{
    free(b->text);
    free(b->local_path);
    free(b->local_poster);
    free(b->local_video);
    free(b->caption);
    memset(b, 0, sizeof *b);
}

static int parse_blocks_arr(bs_jr *jr, bs_article *a)
{
    if (bs_jr_arr_begin(jr) < 0) return -1;
    int ar;
    while ((ar = bs_jr_arr_next(jr)) > 0) {
        if (bs_jr_peek(jr) != BSJ_OBJ) {
            if (bs_jr_skip(jr) < 0) return -1;
            continue;
        }
        if (bs_jr_obj_begin(jr) < 0) return -1;
        char btype[32] = "";
        char *text = NULL, *lpath = NULL, *lposter = NULL, *lvideo = NULL, *cap = NULL;
        char *gal_path = NULL, *gal_cap = NULL;
        int gal_count = 0;
        int level = 2;

        char key[64];
        int r;
        while ((r = bs_jr_obj_next(jr, key, sizeof key)) > 0) {
            bsj_type t = bs_jr_peek(jr);
            if (strcmp(key, "type") == 0 && t == BSJ_STR) {
                bs_jr_str(jr, btype, sizeof btype);
            } else if (strcmp(key, "text") == 0 && t == BSJ_STR) {
                free(text); text = bs_jr_str_alloc(jr, 65536);
            } else if (strcmp(key, "level") == 0 && t == BSJ_NUM) {
                double v = 2; bs_jr_num(jr, &v); level = (int)v;
            } else if (strcmp(key, "local_path") == 0 && t == BSJ_STR) {
                free(lpath); lpath = bs_jr_str_alloc(jr, 512);
            } else if (strcmp(key, "local_poster") == 0 && t == BSJ_STR) {
                free(lposter); lposter = bs_jr_str_alloc(jr, 512);
            } else if (strcmp(key, "local_video") == 0 && t == BSJ_STR) {
                free(lvideo); lvideo = bs_jr_str_alloc(jr, 512);
            } else if (strcmp(key, "caption") == 0 && t == BSJ_STR) {
                free(cap); cap = bs_jr_str_alloc(jr, 4096);
            } else if (strcmp(key, "images") == 0 && t == BSJ_ARR) {
                if (bs_jr_arr_begin(jr) < 0) { r = -1; break; }
                int gr;
                while ((gr = bs_jr_arr_next(jr)) > 0) {
                    if (gal_count == 0 && bs_jr_peek(jr) == BSJ_OBJ) {
                        if (bs_jr_obj_begin(jr) < 0) { gr = -1; break; }
                        char gk[64]; int gkr;
                        while ((gkr = bs_jr_obj_next(jr, gk, sizeof gk)) > 0) {
                            if (strcmp(gk, "local_path") == 0 && bs_jr_peek(jr) == BSJ_STR) {
                                free(gal_path); gal_path = bs_jr_str_alloc(jr, 512);
                            } else if (strcmp(gk, "caption") == 0 && bs_jr_peek(jr) == BSJ_STR) {
                                free(gal_cap); gal_cap = bs_jr_str_alloc(jr, 4096);
                            } else if (bs_jr_skip(jr) < 0) { gkr = -1; break; }
                        }
                        if (gkr < 0) { gr = -1; break; }
                    } else if (bs_jr_skip(jr) < 0) { gr = -1; break; }
                    gal_count++;
                }
                if (gr < 0) { r = -1; break; }
            } else {
                if (bs_jr_skip(jr) < 0) { r = -1; break; }
            }
        }
        if (r < 0) {
            free(text); free(lpath); free(lposter); free(lvideo); free(cap);
            free(gal_path); free(gal_cap);
            return -1;
        }

        bs_art_block blk;
        memset(&blk, 0, sizeof blk);
        blk.level = level;
        if (strcmp(btype, "paragraph") == 0 && text && *text) {
            blk.kind = BS_BLK_PARAGRAPH; blk.text = text; text = NULL;
        } else if (strcmp(btype, "heading") == 0 && text && *text) {
            blk.kind = BS_BLK_HEADING; blk.text = text; text = NULL;
        } else if (strcmp(btype, "quote") == 0 && text && *text) {
            blk.kind = BS_BLK_QUOTE; blk.text = text; text = NULL;
        } else if (strcmp(btype, "caption") == 0 && text && *text) {
            blk.kind = BS_BLK_CAPTION; blk.text = text; text = NULL;
        } else if (strcmp(btype, "image") == 0 || strcmp(btype, "gallery") == 0) {
            blk.kind = BS_BLK_IMAGE;
            if (strcmp(btype, "gallery") == 0) {
                if (!lpath && gal_path) { lpath = gal_path; gal_path = NULL; }
                if ((!cap || !*cap) && gal_cap) { free(cap); cap = gal_cap; gal_cap = NULL; }
                if (gal_count > 1) {
                    size_t clen = cap ? strlen(cap) : 0;
                    char *nc = malloc(clen + 64);
                    if (nc) {
                        if (clen > 0) snprintf(nc, clen + 64, "%s  \xc2\xb7  +%d more photos", cap, gal_count - 1);
                        else snprintf(nc, clen + 64, "+%d more photos", gal_count - 1);
                        free(cap);
                        cap = nc;
                    }
                }
            }
            blk.local_path = lpath; lpath = NULL;
            blk.caption = cap; cap = NULL;
        } else if (strcmp(btype, "video") == 0) {
            blk.kind = BS_BLK_VIDEO;
            blk.local_poster = lposter; lposter = NULL;
            blk.local_video = lvideo; lvideo = NULL;
            blk.caption = cap; cap = NULL;
        } else if (strcmp(btype, "divider") == 0) {
            blk.kind = BS_BLK_DIVIDER;
        } else {
            free(text); free(lpath); free(lposter); free(lvideo); free(cap);
            free(gal_path); free(gal_cap);
            continue;
        }

        free(text); free(lpath); free(lposter); free(lvideo); free(cap);
        free(gal_path); free(gal_cap);
        if (add_art_block(a, blk) < 0) {
            free_block_fields(&blk);
            return -1;
        }
    }
    return ar < 0 ? -1 : 0;
}

static bs_article *load_article_file(const char *path)
{
    size_t len = 0;
    char *raw = g80_read_file(path, BS_MAX_ARTICLE_BYTES, &len);
    if (!raw) return NULL;

    bs_article *a = calloc(1, sizeof *a);
    if (!a) { free(raw); return NULL; }

    bs_jr jr;
    bs_jr_init(&jr, raw, len);
    if (bs_jr_obj_begin(&jr) < 0) { free(raw); free_article(a); return NULL; }

    char key[64];
    int r;
    while ((r = bs_jr_obj_next(&jr, key, sizeof key)) > 0) {
        bsj_type t = bs_jr_peek(&jr);
        if (strcmp(key, "id") == 0 && t == BSJ_STR) {
            free(a->id); a->id = bs_jr_str_alloc(&jr, 256);
        } else if (strcmp(key, "title") == 0 && t == BSJ_STR) {
            free(a->title); a->title = bs_jr_str_alloc(&jr, 2048);
        } else if (strcmp(key, "completeness") == 0 && t == BSJ_STR) {
            free(a->completeness); a->completeness = bs_jr_str_alloc(&jr, 64);
        } else if (strcmp(key, "byline") == 0 && t == BSJ_STR) {
            free(a->byline); a->byline = bs_jr_str_alloc(&jr, 1024);
        } else if (strcmp(key, "local_thumb") == 0 && t == BSJ_STR) {
            free(a->local_thumb); a->local_thumb = bs_jr_str_alloc(&jr, 512);
        } else if (strcmp(key, "local_image") == 0 && t == BSJ_STR) {
            free(a->local_image); a->local_image = bs_jr_str_alloc(&jr, 512);
        } else if (strcmp(key, "body") == 0 && t == BSJ_OBJ) {
            if (bs_jr_obj_begin(&jr) < 0) { r = -1; break; }
            char bk[64]; int br;
            while ((br = bs_jr_obj_next(&jr, bk, sizeof bk)) > 0) {
                bsj_type bt = bs_jr_peek(&jr);
                if (strcmp(bk, "word_count") == 0 && bt == BSJ_NUM) {
                    double v = 0; bs_jr_num(&jr, &v); a->word_count = (int)v;
                } else if (strcmp(bk, "byline") == 0 && bt == BSJ_STR) {
                    char *s = bs_jr_str_alloc(&jr, 1024);
                    if (s && *s) { free(a->byline); a->byline = s; } else free(s);
                } else if (strcmp(bk, "subtitle") == 0 && bt == BSJ_STR) {
                    free(a->subtitle); a->subtitle = bs_jr_str_alloc(&jr, 4096);
                } else if (strcmp(bk, "blocks") == 0 && bt == BSJ_ARR) {
                    if (parse_blocks_arr(&jr, a) < 0) { br = -1; break; }
                } else {
                    if (bs_jr_skip(&jr) < 0) { br = -1; break; }
                }
            }
            if (br < 0) { r = -1; break; }
        } else {
            if (bs_jr_skip(&jr) < 0) { r = -1; break; }
        }
    }
    free(raw);
    if (r < 0) { free_article(a); return NULL; }
    return a;
}

/* ---------------------------------------------------------------- Public API */

bs_store *bs_store_open(const char *app_dir, const char *data_dir_env, const char *lib_path,
                        const char *override_data)
{
    bs_store *st = calloc(1, sizeof *st);
    if (!st) return NULL;
    st->text_step = BS_DEFAULT_SIZE_STEP;
    st->theme_mode = BS_THEME_AUTO;
    st->layout_mode = BS_LAYOUT_DYNAMIC;
    st->read_mode = BS_READ_DIM;

    find_data_dir(app_dir, data_dir_env, override_data, st->data_dir, sizeof st->data_dir);
    if (lib_path && *lib_path) {
        snprintf(st->lib_path, sizeof st->lib_path, "%s", lib_path);
    } else {
        snprintf(st->lib_path, sizeof st->lib_path, "%s/library.json", st->data_dir);
    }

    parse_manifest(st);
    parse_front(st);
    if (st->synced_at_ms <= 0) st->synced_at_ms = bs_epoch_ms();

    if (file_exists(st->lib_path)) {
        parse_library_file(st, st->lib_path);
    } else {
        char legacy[600];
        snprintf(legacy, sizeof legacy, "%s/library.json", st->data_dir);
        if (file_exists(legacy)) {
            parse_library_file(st, legacy);
            st->lib_dirty = 1;
        }
    }
    return st;
}

void bs_store_free(bs_store *st)
{
    if (!st) return;
    for (int i = 0; i < st->nsections; i++) free_section(&st->sections[i]);
    free(st->sections);
    for (int i = 0; i < st->nread; i++) free(st->read_ids[i]);
    for (int i = 0; i < st->nprog; i++) free(st->progress[i].id);
    free(st->progress);
    for (int i = 0; i < st->nart_cache; i++) free_article(st->art_cache[i]);
    free(st);
}

int bs_store_is_read(const bs_store *st, const char *story_id)
{
    if (!st || !story_id || !*story_id) return 0;
    for (int i = 0; i < st->nread; i++) {
        if (strcmp(st->read_ids[i], story_id) == 0) return 1;
    }
    return 0;
}

void bs_store_mark_read(bs_store *st, const char *story_id, int read_flag, int save_now)
{
    if (!st || !story_id || !*story_id) return;
    int found = -1;
    for (int i = 0; i < st->nread; i++) {
        if (strcmp(st->read_ids[i], story_id) == 0) { found = i; break; }
    }
    if (read_flag) {
        if (found < 0) {
            if (st->nread >= BS_MAX_READ_IDS) {
                free(st->read_ids[0]);
                memmove(&st->read_ids[0], &st->read_ids[1],
                        (size_t)(BS_MAX_READ_IDS - 1) * sizeof(char *));
                st->nread = BS_MAX_READ_IDS - 1;
            }
            char *d = dup_str(story_id);
            if (d) {
                st->read_ids[st->nread++] = d;
                st->lib_dirty = 1;
            }
        }
    } else if (found >= 0) {
        free(st->read_ids[found]);
        memmove(&st->read_ids[found], &st->read_ids[found + 1],
                (size_t)(st->nread - 1 - found) * sizeof(char *));
        st->nread--;
        st->lib_dirty = 1;
    }
    if (save_now) bs_store_save_library(st, 0);
}

double bs_store_get_progress(const bs_store *st, const char *story_id)
{
    if (!st || !story_id || !*story_id) return 0.0;
    for (int i = 0; i < st->nprog; i++) {
        if (strcmp(st->progress[i].id, story_id) == 0) return st->progress[i].frac;
    }
    return 0.0;
}

void bs_store_set_progress(bs_store *st, const char *story_id, double frac, int save_now)
{
    if (!st || !story_id || !*story_id) return;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    /* Round to 4 decimals as in model.py */
    frac = (double)((long)(frac * 10000.0 + 0.5)) / 10000.0;
    for (int i = 0; i < st->nprog; i++) {
        if (strcmp(st->progress[i].id, story_id) == 0) {
            if (st->progress[i].frac != frac) {
                st->progress[i].frac = frac;
                st->lib_dirty = 1;
            }
            if (save_now) bs_store_save_library(st, 0);
            return;
        }
    }
    if (st->nprog == st->prog_cap) {
        int nc = st->prog_cap ? st->prog_cap * 2 : 32;
        bs_prog_entry *np = realloc(st->progress, (size_t)nc * sizeof *np);
        if (!np) return;
        st->progress = np;
        st->prog_cap = nc;
    }
    char *d = dup_str(story_id);
    if (!d) return;
    st->progress[st->nprog++] = (bs_prog_entry){d, frac};
    st->lib_dirty = 1;
    if (save_now) bs_store_save_library(st, 0);
}

void bs_store_set_last_story(bs_store *st, int section_idx, const char *story_id)
{
    if (!st || !story_id || !*story_id) return;
    st->has_last_story = 1;
    st->last_section = section_idx;
    snprintf(st->last_story_id, sizeof st->last_story_id, "%s", story_id);
    st->lib_dirty = 1;
    bs_store_save_library(st, 0);
}

const bs_article *bs_store_get_article(bs_store *st, const char *story_id)
{
    if (!st || !story_id || !*story_id) return NULL;
    for (int i = 0; i < st->nart_cache; i++) {
        if (st->art_cache[i]->id && strcmp(st->art_cache[i]->id, story_id) == 0) {
            /* Move to MRU end */
            bs_article *hit = st->art_cache[i];
            memmove(&st->art_cache[i], &st->art_cache[i + 1],
                    (size_t)(st->nart_cache - 1 - i) * sizeof(bs_article *));
            st->art_cache[st->nart_cache - 1] = hit;
            return hit;
        }
    }
    char sid[256], path[700];
    bs_safe_id(story_id, sid, sizeof sid);
    if (snprintf(path, sizeof path, "%s/articles/%s.json", st->data_dir, sid) >= (int)sizeof path)
        return NULL;
    bs_article *art = load_article_file(path);
    if (!art) return NULL;
    if (!art->id) art->id = dup_str(story_id);

    if (st->nart_cache >= BS_ART_CACHE_CAP) {
        free_article(st->art_cache[0]);
        memmove(&st->art_cache[0], &st->art_cache[1],
                (size_t)(BS_ART_CACHE_CAP - 1) * sizeof(bs_article *));
        st->nart_cache = BS_ART_CACHE_CAP - 1;
    }
    st->art_cache[st->nart_cache++] = art;
    return art;
}
