/* bs_store.h — Broadsheet offline SD/USB bundle store & library.json atomic persistence. */
#ifndef BS_STORE_H
#define BS_STORE_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    BS_THEME_AUTO = 0,
    BS_THEME_LIGHT = 1,
    BS_THEME_DARK = 2
} bs_theme_mode;

typedef enum {
    BS_LAYOUT_DYNAMIC = 0,
    BS_LAYOUT_BIG = 1
} bs_layout_mode;

typedef enum {
    BS_READ_DIM = 0,
    BS_READ_KEEP = 1,
    BS_READ_HIDE = 2
} bs_read_mode;

typedef struct {
    char *id;
    char *title;
    char *excerpt;
    char *byline;
    char *channel_name;
    char *published_at;
    int64_t published_ms;
    char *access;
    char *completeness;
    char *accent;
    char *local_thumb;
    char *local_image;
    int img_w;
    int img_h;
    int reading_minutes;
    int has_video;
} bs_story;

typedef struct {
    char *id;
    char *title;
    bs_story *stories;
    int nstories;
    int cap;
} bs_section;

typedef enum {
    BS_BLK_PARAGRAPH = 0,
    BS_BLK_HEADING,
    BS_BLK_QUOTE,
    BS_BLK_CAPTION,
    BS_BLK_IMAGE,
    BS_BLK_VIDEO,
    BS_BLK_DIVIDER
} bs_block_kind;

typedef struct {
    bs_block_kind kind;
    int level;
    char *text;
    char *local_path;
    char *local_poster;
    char *local_video;
    char *caption;
} bs_art_block;

typedef struct {
    char *id;
    char *title;
    char *completeness;
    char *byline;
    char *subtitle;
    char *local_thumb;
    char *local_image;
    int word_count;
    bs_art_block *blocks;
    int nblocks;
    int cap;
} bs_article;

#define BS_MAX_READ_IDS 2000
#define BS_ART_CACHE_CAP 8

typedef struct {
    char *id;
    double frac;
} bs_prog_entry;

typedef struct {
    char data_dir[512];
    char lib_path[512];
    int data_found;

    int64_t synced_at_ms;
    int stat_sections;
    int stat_articles;
    int stat_images;
    int stat_videos;

    bs_section *sections;
    int nsections;

    /* Library state */
    char *read_ids[BS_MAX_READ_IDS];
    int nread;
    bs_prog_entry *progress;
    int nprog;
    int prog_cap;

    int text_step;
    bs_theme_mode theme_mode;
    bs_layout_mode layout_mode;
    bs_read_mode read_mode;
    int jog_invert;

    int has_last_story;
    int last_section;
    char last_story_id[128];

    int lib_dirty;

    /* Small LRU cache of parsed full articles */
    bs_article *art_cache[BS_ART_CACHE_CAP];
    int nart_cache;
} bs_store;

/* Locate data_dir (from override_data, G80_BROADSHEET_DATA, G80_DATA_DIR, <medium>/g80news/data, or app_dir/data)
 * and load manifest.json, front.json, and library.json (at lib_path; imports data_dir/library.json once if missing). */
bs_store *bs_store_open(const char *app_dir, const char *data_dir_env, const char *lib_path,
                        const char *override_data);

void bs_store_free(bs_store *st);

/* Persist library.json atomically if dirty (or always if force != 0). Returns 0 on success, -1 on error. */
int bs_store_save_library(bs_store *st, int force);

int bs_store_is_read(const bs_store *st, const char *story_id);
void bs_store_mark_read(bs_store *st, const char *story_id, int read_flag, int save_now);

double bs_store_get_progress(const bs_store *st, const char *story_id);
void bs_store_set_progress(bs_store *st, const char *story_id, double frac, int save_now);

void bs_store_set_last_story(bs_store *st, int section_idx, const char *story_id);

/* Load (or return cached) full article JSON for story_id. Owned by store; do not free. */
const bs_article *bs_store_get_article(bs_store *st, const char *story_id);

/* Resolve relative bundle path inside data_dir; returns 1 if regular file exists and fills out[cap], else 0. */
int bs_store_media_path(const bs_store *st, const char *rel, char *out, size_t cap);

#endif
