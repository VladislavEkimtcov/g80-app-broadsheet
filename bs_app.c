/* bs_app.c — Broadsheet News C application for the G80 Apps launcher (libg80app). */
#include "g80app.h"
#include "g80_safety.h"
#include "bs_model.h"
#include "bs_store.h"
#include "bs_jpeg.h"
#include "bs_text.h"
#include "bs_video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W G80_APP_W
#define H G80_APP_H

#define HEADER_H      44
#define STRIP_H       46
#define TOP_H         (HEADER_H + STRIP_H + 1)
#define READER_BAR_H  52
#define VIDEO_BAR_H   64
#define GUTTER        28
#define COL_GAP       14
#define ROW_GAP       14
#define DRAG_SLOP     14
#define JOG_FEED_STEP   115
#define JOG_READER_STEP  84

typedef enum {
    VIEW_FRONT = 0,
    VIEW_READER,
    VIEW_VIDEO
} bs_view;

typedef enum {
    ACT_NONE = 0,
    ACT_TOGGLE_THEME,
    ACT_OPEN_MENU,
    ACT_TAB,
    ACT_TAB_SCROLL,
    ACT_READER_BACK,
    ACT_READER_PREV,
    ACT_READER_NEXT,
    ACT_OPT_CLOSE,
    ACT_OPT_SIZE,
    ACT_OPT_THEME,
    ACT_OPT_LAYOUT,
    ACT_OPT_READ_MODE,
    ACT_OPT_MARK_UNREAD,
    ACT_OPT_CONTINUE,
    ACT_OPT_JOG_INVERT,
    ACT_OPT_QUIT
} bs_action;

typedef struct {
    int x, y, w, h;
    bs_action act;
    int payload;
} bs_hitbox;

typedef struct {
    int x, y, w, h;
    int story_idx;
    const bs_story *story;
    bs_slot_kind kind;
} bs_feed_box;

typedef enum {
    RB_DATELINE = 0,
    RB_HEADLINE,
    RB_BYLINE,
    RB_STANDFIRST,
    RB_PARAGRAPH,
    RB_HEADING,
    RB_QUOTE,
    RB_CAPTION,
    RB_IMAGE,
    RB_VIDEO,
    RB_DIVIDER,
    RB_NOTE,
    RB_NEXT_BTN
} bs_rb_kind;

typedef struct {
    bs_rb_kind kind;
    int y, h, w;
    bs_text_layout lay;
    bs_text_layout ch_lay;
    char channel[128];
    char accent[32];
    char path[600];
    char video[600];
} bs_rblock;

typedef struct {
    int y0, y1;
    char video[600];
    char title[256];
} bs_vid_rect;

typedef struct {
    g80_app *a;
    bs_store *store;
    bs_img_cache *images;
    bs_video *video;
    cairo_surface_t *measure_surf;
    cairo_t *measure_cr;

    bs_view view;
    int options_open;
    int opt_focus;
    int light;

    /* Front page */
    int section_idx;
    int tab_scroll_x;
    int *feed_scroll;
    int nsec_scroll;
    bs_feed_box *feed_boxes;
    int nfeed_boxes;
    int feed_max_scroll;
    int visible_map_cap;
    const bs_story **vis_stories;
    int nvis_stories;

    /* Reader */
    int reader_sec_idx;
    int reader_story_idx;
    const bs_story *reader_story;
    const bs_article *reader_article;
    bs_rblock *rblocks;
    int nrblocks;
    int reader_total_h;
    int reader_scroll_y;
    bs_vid_rect vid_rects[16];
    int nvid_rects;
    int has_next_rect;
    int next_rect_y0, next_rect_y1;
    int save_timer_id;

    /* Video */
    char video_title[256];
    int vid_timer_id;

    /* Hitboxes rebuilt each draw */
    bs_hitbox hitboxes[64];
    int nhitboxes;
    bs_hitbox opt_hitboxes[32];
    int nopt_hitboxes;

    /* Touch drag */
    int ptr_down;
    int dragging;
    int suppress_tap;
    int press_x, press_y;
    int last_drag_y;

    g80_safety safety;
} bs_app;

static g80_safety_style broadsheet_safety_style(int light)
{
    g80_safety_style st = light ? g80_safety_style_light() : g80_safety_style_dark();
    if (light) {
        /* Match Broadsheet day editorial paper */
        st.scrim       = 0x161412d8u;
        st.card_bg     = 0xfcfbf7ffu;
        st.card_border = 0xb8292fffu;
        st.badge_bg    = 0xf5e6e6ffu;
        st.badge_text  = 0x8f1d22ffu;
        st.accent      = 0xb8292fffu;
        st.title_col   = 0x141414ffu;
        st.body_col    = 0x3b3835ffu;
        st.hint_col    = 0x6c6660ffu;
        st.btn_fill    = 0x141414ffu;
        st.btn_pressed = 0x2b2927ffu;
        st.btn_text    = 0xfcfbf7ffu;
        st.btn_focus   = 0xb8292fffu;
    } else {
        /* Match Broadsheet night charcoal editorial */
        st.scrim       = 0x070708e6u;
        st.card_bg     = 0x161618ffu;
        st.card_border = 0xd64545d8u;
        st.badge_bg    = 0x331717ffu;
        st.badge_text  = 0xff8a8affu;
        st.accent      = 0xd64545ffu;
        st.title_col   = 0xf4f1eaffu;
        st.body_col    = 0xcbc6bdffu;
        st.hint_col    = 0x908b83ffu;
        st.btn_fill    = 0xd64545ffu;
        st.btn_pressed = 0xa33232ffu;
        st.btn_text    = 0xffffffffu;
        st.btn_focus   = 0xf4f1eaffu;
    }
    st.body = "Do not read articles or watch video while driving. "
              "Shift into Park (P) or confirm you are a passenger to continue.";
    return st;
}

static void sync_safety_theme(bs_app *app)
{
    g80_safety_style st = broadsheet_safety_style(app->light);
    g80_safety_set_style(&app->safety, &st);
}

/* ---------------------------------------------------------------- Helpers */

static void set_rgba(cairo_t *cr, bs_rgba c)
{
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
}

static int resolve_light(const bs_app *app)
{
    if (app->store->theme_mode == BS_THEME_LIGHT) return 1;
    if (app->store->theme_mode == BS_THEME_DARK) return 0;
    return !bs_sun_is_dark(bs_epoch_ms(), NULL, 0, 0);
}

static void update_title(bs_app *app)
{
    if (app->view == VIEW_VIDEO) {
        g80_set_title(app->a, "Playing video");
    } else if (app->view == VIEW_READER && app->reader_story && app->reader_story->title) {
        g80_set_title(app->a, app->reader_story->title);
    } else if (app->store->nsections > 0) {
        int si = app->section_idx;
        if (si < 0 || si >= app->store->nsections) si = 0;
        const bs_section *sec = &app->store->sections[si];
        char buf[96];
        snprintf(buf, sizeof buf, "%s \xc2\xb7 %d stories",
                 sec->title ? sec->title : "News", sec->nstories);
        g80_set_title(app->a, buf);
    } else {
        g80_set_title(app->a, "No stories synced");
    }
}

static void draw_icon(cairo_t *cr, const char *kind, double x, double y, double sz, bs_rgba col)
{
    cairo_save(cr);
    set_rgba(cr, col);
    double lw = sz * 0.11;
    if (lw < 2.0) lw = 2.0;
    cairo_set_line_width(cr, lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    if (strcmp(kind, "menu") == 0) {
        static const double rows[3] = {0.24, 0.50, 0.76};
        for (int i = 0; i < 3; i++) {
            cairo_move_to(cr, x + sz * 0.15, y + sz * rows[i]);
            cairo_line_to(cr, x + sz * 0.85, y + sz * rows[i]);
        }
        cairo_stroke(cr);
    } else if (strcmp(kind, "back") == 0) {
        double cy = y + sz * 0.5;
        cairo_move_to(cr, x + sz * 0.78, cy);
        cairo_line_to(cr, x + sz * 0.22, cy);
        cairo_move_to(cr, x + sz * 0.45, y + sz * 0.25);
        cairo_line_to(cr, x + sz * 0.20, cy);
        cairo_line_to(cr, x + sz * 0.45, y + sz * 0.75);
        cairo_stroke(cr);
    } else if (strcmp(kind, "left") == 0) {
        double cy = y + sz * 0.5;
        cairo_move_to(cr, x + sz * 0.65, y + sz * 0.22);
        cairo_line_to(cr, x + sz * 0.32, cy);
        cairo_line_to(cr, x + sz * 0.65, y + sz * 0.78);
        cairo_stroke(cr);
    } else if (strcmp(kind, "right") == 0) {
        double cy = y + sz * 0.5;
        cairo_move_to(cr, x + sz * 0.35, y + sz * 0.22);
        cairo_line_to(cr, x + sz * 0.68, cy);
        cairo_line_to(cr, x + sz * 0.35, y + sz * 0.78);
        cairo_stroke(cr);
    } else if (strcmp(kind, "play") == 0) {
        cairo_move_to(cr, x + sz * 0.28, y + sz * 0.18);
        cairo_line_to(cr, x + sz * 0.82, y + sz * 0.50);
        cairo_line_to(cr, x + sz * 0.28, y + sz * 0.82);
        cairo_close_path(cr);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

static void add_hitbox(bs_app *app, int x, int y, int w, int h, bs_action act, int payload)
{
    if (app->nhitboxes >= 64) return;
    app->hitboxes[app->nhitboxes++] = (bs_hitbox){x, y, w, h, act, payload};
}

static void add_opt_hitbox(bs_app *app, int x, int y, int w, int h, bs_action act, int payload)
{
    if (app->nopt_hitboxes >= 32) return;
    app->opt_hitboxes[app->nopt_hitboxes++] = (bs_hitbox){x, y, w, h, act, payload};
}

/* ---------------------------------------------------------------- Front Feed Layout */

static void collect_visible_stories(bs_app *app, int sec_idx)
{
    app->nvis_stories = 0;
    if (sec_idx < 0 || sec_idx >= app->store->nsections) return;
    const bs_section *sec = &app->store->sections[sec_idx];
    if (sec->nstories <= 0) return;

    if (sec->nstories > app->visible_map_cap) {
        const bs_story **nv = realloc(app->vis_stories, (size_t)sec->nstories * sizeof *nv);
        if (!nv) return;
        app->vis_stories = nv;
        app->visible_map_cap = sec->nstories;
    }

    if (app->store->read_mode == BS_READ_HIDE) {
        for (int i = 0; i < sec->nstories; i++) {
            if (!bs_store_is_read(app->store, sec->stories[i].id)) {
                app->vis_stories[app->nvis_stories++] = &sec->stories[i];
            }
        }
        if (app->nvis_stories > 0) return;
    }
    for (int i = 0; i < sec->nstories; i++) {
        app->vis_stories[app->nvis_stories++] = &sec->stories[i];
    }
}

static void rebuild_feed_boxes(bs_app *app)
{
    free(app->feed_boxes);
    app->feed_boxes = NULL;
    app->nfeed_boxes = 0;
    app->feed_max_scroll = 0;

    if (app->store->nsections <= 0) return;
    if (app->section_idx < 0 || app->section_idx >= app->store->nsections) app->section_idx = 0;
    collect_visible_stories(app, app->section_idx);
    int n = app->nvis_stories;
    if (n <= 0) return;

    uint8_t *has_img = calloc((size_t)n, 1);
    uint8_t *portrait = calloc((size_t)n, 1);
    bs_slot *slots = calloc((size_t)n, sizeof(bs_slot));
    if (!has_img || !portrait || !slots) {
        free(has_img); free(portrait); free(slots);
        return;
    }

    char tmp_p[600];
    for (int i = 0; i < n; i++) {
        const bs_story *s = app->vis_stories[i];
        const char *rel = (s->local_thumb && *s->local_thumb) ? s->local_thumb : s->local_image;
        has_img[i] = (uint8_t)bs_store_media_path(app->store, rel, tmp_p, sizeof tmp_p);
        portrait[i] = (uint8_t)(s->img_w > 0 && s->img_h > s->img_w);
    }

    int dynamic = (app->store->layout_mode != BS_LAYOUT_BIG);
    int nslots = bs_plan_layout(3, dynamic, has_img, portrait, n, slots, n);

    app->feed_boxes = calloc((size_t)nslots, sizeof(bs_feed_box));
    if (!app->feed_boxes) {
        free(has_img); free(portrait); free(slots);
        return;
    }

    int content_w = W - GUTTER * 2 - 8;
    int col_w = (content_w - COL_GAP * 2) / 3;
    int hero_w = col_w * 2 + COL_GAP;

    int max_row = 0;
    for (int i = 0; i < nslots; i++) {
        if (slots[i].row > max_row) max_row = slots[i].row;
    }

    int y = 14;
    int hero_h = 336;
    int stack_h = (hero_h - ROW_GAP) / 2;

    for (int r = 0; r <= max_row; r++) {
        int has_hero = 0, has_tile = 0, has_compact = 0, has_brief = 0;
        for (int i = 0; i < nslots; i++) {
            if (slots[i].row != r) continue;
            if (slots[i].kind == BS_SLOT_HERO) has_hero = 1;
            else if (slots[i].kind == BS_SLOT_TILE) has_tile = 1;
            else if (slots[i].kind == BS_SLOT_COMPACT) has_compact = 1;
            else if (slots[i].kind == BS_SLOT_BRIEF) has_brief = 1;
        }
        if (r == 0 && has_hero) {
            for (int i = 0; i < nslots; i++) {
                if (slots[i].row != r) continue;
                const bs_story *s = app->vis_stories[slots[i].story];
                if (slots[i].kind == BS_SLOT_HERO) {
                    app->feed_boxes[app->nfeed_boxes++] = (bs_feed_box){
                        GUTTER, y, hero_w, hero_h, slots[i].story, s, BS_SLOT_HERO
                    };
                } else {
                    int sx = GUTTER + (col_w + COL_GAP) * 2;
                    int sy = y + slots[i].stack_index * (stack_h + ROW_GAP);
                    app->feed_boxes[app->nfeed_boxes++] = (bs_feed_box){
                        sx, sy, col_w, stack_h, slots[i].story, s, slots[i].kind
                    };
                }
            }
            y += hero_h + ROW_GAP;
        } else {
            int rh = has_tile ? 250 : ((has_brief && !has_compact) ? 180 : 142);
            int any = 0;
            for (int i = 0; i < nslots; i++) {
                if (slots[i].row != r) continue;
                any = 1;
                const bs_story *s = app->vis_stories[slots[i].story];
                int sx = GUTTER + slots[i].col * (col_w + COL_GAP);
                int sw = col_w * slots[i].span + COL_GAP * (slots[i].span - 1);
                app->feed_boxes[app->nfeed_boxes++] = (bs_feed_box){
                    sx, y, sw, rh, slots[i].story, s, slots[i].kind
                };
            }
            if (any) y += rh + ROW_GAP;
        }
    }

    int total_h = y + 18;
    int vp_h = H - TOP_H;
    app->feed_max_scroll = total_h > vp_h ? (total_h - vp_h) : 0;
    if (app->feed_scroll && app->section_idx < app->nsec_scroll) {
        int cur = app->feed_scroll[app->section_idx];
        if (cur < 0) cur = 0;
        if (cur > app->feed_max_scroll) cur = app->feed_max_scroll;
        app->feed_scroll[app->section_idx] = cur;
    }

    free(has_img);
    free(portrait);
    free(slots);
}

static void ensure_tab_visible(bs_app *app)
{
    if (!app->measure_cr || app->store->nsections <= 0) return;
    int total = 0;
    int sel_x0 = 0, sel_w = 0;
    for (int i = 0; i < app->store->nsections; i++) {
        double tw = 0, th = 0;
        bs_measure_text(app->measure_cr, app->store->sections[i].title,
                        BS_FONT_SANS_BOLD, 15.0, -1, 1.18, 1, &tw, &th);
        int bw = (int)ceil(tw) + 32;
        if (bw < 96) bw = 96;
        if (i == app->section_idx) { sel_x0 = total; sel_w = bw; }
        total += bw;
    }
    int need_arrows = total > (W - GUTTER * 2);
    int strip_w = W - GUTTER * 2 - (need_arrows ? 88 : 0);
    if (sel_x0 < app->tab_scroll_x) app->tab_scroll_x = sel_x0;
    else if (sel_x0 + sel_w > app->tab_scroll_x + strip_w) {
        app->tab_scroll_x = sel_x0 + sel_w - strip_w;
    }
    int max_sc = total > strip_w ? total - strip_w : 0;
    if (app->tab_scroll_x < 0) app->tab_scroll_x = 0;
    if (app->tab_scroll_x > max_sc) app->tab_scroll_x = max_sc;
}

static void select_section(bs_app *app, int idx)
{
    if (app->store->nsections <= 0) return;
    if (idx < 0) idx = 0;
    if (idx >= app->store->nsections) idx = app->store->nsections - 1;
    if (idx == app->section_idx && app->view == VIEW_FRONT) return;
    app->section_idx = idx;
    ensure_tab_visible(app);
    rebuild_feed_boxes(app);
    update_title(app);
    g80_redraw(app->a);
}

/* ---------------------------------------------------------------- Reader Layout */

static void free_reader_blocks(bs_app *app)
{
    for (int i = 0; i < app->nrblocks; i++) {
        bs_layout_free(&app->rblocks[i].lay);
        bs_layout_free(&app->rblocks[i].ch_lay);
    }
    free(app->rblocks);
    app->rblocks = NULL;
    app->nrblocks = 0;
    app->nvid_rects = 0;
    app->has_next_rect = 0;
    app->reader_total_h = 0;
}

static int reader_col_width(const bs_app *app)
{
    int step = app->store->text_step;
    if (step < 0) step = 0;
    if (step >= BS_NUM_READER_SIZES) step = BS_NUM_READER_SIZES - 1;
    double sz = BS_READER_SIZES[step];
    double extra = sz > 24.0 ? (sz - 24.0) * 10.0 : 0.0;
    int cw = (int)(740.0 + extra);
    return cw > 920 ? 920 : cw;
}

static double reader_fraction(const bs_app *app)
{
    int vp_h = H - READER_BAR_H - 3;
    int max_sc = app->reader_total_h > vp_h ? (app->reader_total_h - vp_h) : 0;
    if (max_sc <= 0) return 1.0;
    double f = (double)app->reader_scroll_y / (double)max_sc;
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    return f;
}

static void push_rblock(bs_app *app, int *cap, bs_rblock rb)
{
    if (app->nrblocks == *cap) {
        int nc = *cap ? *cap * 2 : 32;
        bs_rblock *nr = realloc(app->rblocks, (size_t)nc * sizeof *nr);
        if (!nr) {
            bs_layout_free(&rb.lay);
            bs_layout_free(&rb.ch_lay);
            return;
        }
        app->rblocks = nr;
        *cap = nc;
    }
    app->rblocks[app->nrblocks++] = rb;
}

static void layout_reader(bs_app *app)
{
    free_reader_blocks(app);
    const bs_story *s = app->reader_story;
    if (!s || !app->measure_cr) return;
    const bs_article *art = app->reader_article;
    cairo_t *cr = app->measure_cr;

    int step = app->store->text_step;
    if (step < 0) step = 0;
    if (step >= BS_NUM_READER_SIZES) step = BS_NUM_READER_SIZES - 1;
    double sz = BS_READER_SIZES[step];
    int col_w = reader_col_width(app);
    int cap = 0;
    int y = 28;

    /* Dateline */
    char ch_up[128] = "";
    if (s->channel_name && *s->channel_name) {
        size_t i = 0;
        for (; s->channel_name[i] && i + 1 < sizeof ch_up; i++) {
            unsigned char c = (unsigned char)s->channel_name[i];
            ch_up[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : (char)c;
        }
        ch_up[i] = 0;
    }
    char ago[64] = "", rt[64] = "";
    bs_format_ago(s->published_ms, bs_epoch_ms(), ago, sizeof ago);
    if (art && art->word_count > 0) bs_format_reading_time(art->word_count, rt, sizeof rt);
    else if (s->reading_minutes > 0) snprintf(rt, sizeof rt, "%d min read", s->reading_minutes);

    char dateline[320] = "";
    const char *parts[4];
    int np = 0;
    if (ch_up[0]) parts[np++] = ch_up;
    if (ago[0]) parts[np++] = ago;
    if (rt[0]) parts[np++] = rt;
    if (s->access && strcmp(s->access, "news_plus") == 0) parts[np++] = "Apple News+";
    for (int i = 0; i < np; i++) {
        if (i > 0) strncat(dateline, "   \xc2\xb7   ", sizeof dateline - strlen(dateline) - 1);
        strncat(dateline, parts[i], sizeof dateline - strlen(dateline) - 1);
    }
    if (dateline[0]) {
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_DATELINE;
        rb.y = y;
        snprintf(rb.channel, sizeof rb.channel, "%s", ch_up);
        snprintf(rb.accent, sizeof rb.accent, "%s", s->accent ? s->accent : "");
        if (ch_up[0]) {
            bs_layout_build(cr, ch_up, BS_FONT_SANS_BOLD, 14.0, -1, 1.18, 1, &rb.ch_lay);
            const char *rest = dateline + strlen(ch_up);
            bs_layout_build(cr, rest, BS_FONT_SANS, 14.0, col_w - rb.ch_lay.total_w, 1.18, 1, &rb.lay);
            double mh = rb.ch_lay.total_h > rb.lay.total_h ? rb.ch_lay.total_h : rb.lay.total_h;
            rb.h = (int)ceil(mh);
        } else {
            bs_layout_build(cr, dateline, BS_FONT_SANS, 14.0, col_w, 1.18, 0, &rb.lay);
            rb.h = (int)ceil(rb.lay.total_h);
        }
        push_rblock(app, &cap, rb);
        y += rb.h + 14;
    }

    /* Headline */
    if (s->title && *s->title) {
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_HEADLINE;
        rb.y = y;
        bs_layout_build(cr, s->title, BS_FONT_SERIF_BOLD, sz * 1.65, col_w, 1.10, 0, &rb.lay);
        rb.h = (int)ceil(rb.lay.total_h);
        push_rblock(app, &cap, rb);
        y += rb.h + 14;
    }

    /* Byline */
    const char *byline = (art && art->byline && *art->byline) ? art->byline : s->byline;
    if (byline && *byline) {
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_BYLINE;
        rb.y = y;
        bs_layout_build(cr, byline, BS_FONT_SANS, 14.0, col_w, 1.18, 0, &rb.lay);
        rb.h = (int)ceil(rb.lay.total_h);
        push_rblock(app, &cap, rb);
        y += rb.h + 16;
    }

    /* Standfirst */
    const char *sub = (art && art->subtitle && *art->subtitle) ? art->subtitle : s->excerpt;
    if (sub && *sub) {
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_STANDFIRST;
        rb.y = y;
        bs_layout_build(cr, sub, BS_FONT_SERIF_ITALIC, sz, col_w, 1.32, 0, &rb.lay);
        rb.h = (int)ceil(rb.lay.total_h);
        push_rblock(app, &cap, rb);
        y += rb.h + 22;
    }

    /* Lead image if first block isn't already image or video */
    int first_is_media = (art && art->nblocks > 0 &&
                          (art->blocks[0].kind == BS_BLK_IMAGE || art->blocks[0].kind == BS_BLK_VIDEO));
    if (!first_is_media) {
        char img_p[600];
        const char *rel = (s->local_image && *s->local_image) ? s->local_image : s->local_thumb;
        if (bs_store_media_path(app->store, rel, img_p, sizeof img_p)) {
            int iw = 0, ih = 0;
            if (bs_img_get_fit_width(app->images, img_p, col_w, 400, &iw, &ih) != NULL && ih > 0) {
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_IMAGE;
                rb.y = y; rb.h = ih; rb.w = iw;
                snprintf(rb.path, sizeof rb.path, "%s", img_p);
                push_rblock(app, &cap, rb);
                y += ih + 22;
            }
        }
    }

    /* Body blocks */
    if (art) {
        for (int i = 0; i < art->nblocks; i++) {
            const bs_art_block *b = &art->blocks[i];
            if (b->kind == BS_BLK_PARAGRAPH && b->text) {
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_PARAGRAPH;
                rb.y = y;
                bs_layout_build(cr, b->text, BS_FONT_SERIF, sz, col_w, 1.42, 0, &rb.lay);
                rb.h = (int)ceil(rb.lay.total_h);
                push_rblock(app, &cap, rb);
                y += rb.h + 18;
            } else if (b->kind == BS_BLK_HEADING && b->text) {
                double hsz = sz * (b->level <= 2 ? 1.26 : 1.12);
                y += 10;
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_HEADING;
                rb.y = y;
                bs_layout_build(cr, b->text, BS_FONT_SERIF_BOLD, hsz, col_w, 1.15, 0, &rb.lay);
                rb.h = (int)ceil(rb.lay.total_h);
                push_rblock(app, &cap, rb);
                y += rb.h + 14;
            } else if (b->kind == BS_BLK_QUOTE && b->text) {
                y += 6;
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_QUOTE;
                rb.y = y;
                bs_layout_build(cr, b->text, BS_FONT_SERIF_ITALIC, sz * 1.10, col_w - 28, 1.30, 0, &rb.lay);
                rb.h = (int)ceil(rb.lay.total_h);
                push_rblock(app, &cap, rb);
                y += rb.h + 22;
            } else if (b->kind == BS_BLK_CAPTION && b->text) {
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_CAPTION;
                rb.y = y;
                bs_layout_build(cr, b->text, BS_FONT_SANS, 13.5, col_w, 1.25, 0, &rb.lay);
                rb.h = (int)ceil(rb.lay.total_h);
                push_rblock(app, &cap, rb);
                y += rb.h + 16;
            } else if (b->kind == BS_BLK_IMAGE) {
                char img_p[600];
                if (bs_store_media_path(app->store, b->local_path, img_p, sizeof img_p)) {
                    int iw = 0, ih = 0;
                    if (bs_img_get_fit_width(app->images, img_p, col_w, 400, &iw, &ih) != NULL && ih > 0) {
                        bs_rblock rb;
                        memset(&rb, 0, sizeof rb);
                        rb.kind = RB_IMAGE;
                        rb.y = y; rb.h = ih; rb.w = iw;
                        snprintf(rb.path, sizeof rb.path, "%s", img_p);
                        push_rblock(app, &cap, rb);
                        y += ih + 8;
                    }
                }
                if (b->caption && *b->caption) {
                    bs_rblock rb;
                    memset(&rb, 0, sizeof rb);
                    rb.kind = RB_CAPTION;
                    rb.y = y;
                    bs_layout_build(cr, b->caption, BS_FONT_SANS, 13.5, col_w, 1.25, 0, &rb.lay);
                    rb.h = (int)ceil(rb.lay.total_h);
                    push_rblock(app, &cap, rb);
                    y += rb.h + 18;
                } else {
                    y += 12;
                }
            } else if (b->kind == BS_BLK_VIDEO) {
                int vh = (int)lround(col_w * 9.0 / 16.0);
                if (vh > 390) vh = 390;
                if (vh < 240) vh = 240;
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_VIDEO;
                rb.y = y; rb.h = vh; rb.w = col_w;
                if (!bs_store_media_path(app->store, b->local_poster, rb.path, sizeof rb.path))
                    bs_store_media_path(app->store, s->local_image, rb.path, sizeof rb.path);
                bs_store_media_path(app->store, b->local_video, rb.video, sizeof rb.video);
                push_rblock(app, &cap, rb);
                if (app->nvid_rects < 16) {
                    bs_vid_rect *vr = &app->vid_rects[app->nvid_rects++];
                    vr->y0 = y; vr->y1 = y + vh;
                    snprintf(vr->video, sizeof vr->video, "%s", rb.video);
                    snprintf(vr->title, sizeof vr->title, "%s", s->title ? s->title : "Video");
                }
                y += vh + 10;
                if (b->caption && *b->caption) {
                    bs_rblock cb;
                    memset(&cb, 0, sizeof cb);
                    cb.kind = RB_CAPTION;
                    cb.y = y;
                    bs_layout_build(cr, b->caption, BS_FONT_SANS, 13.5, col_w, 1.25, 0, &cb.lay);
                    cb.h = (int)ceil(cb.lay.total_h);
                    push_rblock(app, &cap, cb);
                    y += cb.h + 18;
                } else {
                    y += 12;
                }
            } else if (b->kind == BS_BLK_DIVIDER) {
                y += 10;
                bs_rblock rb;
                memset(&rb, 0, sizeof rb);
                rb.kind = RB_DIVIDER;
                rb.y = y; rb.h = 1;
                push_rblock(app, &cap, rb);
                y += 22;
            }
        }
    }

    /* End note */
    const char *comp = (art && art->completeness) ? art->completeness :
                       (s->completeness ? s->completeness : "summary");
    const char *note = (strcmp(comp, "preview") == 0)
        ? "Apple News+ preview only. Open on Mac for the full story."
        : (strcmp(comp, "summary") == 0 ? "Summary only." : "\xe2\x80\x94");
    y += 16;
    {
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_NOTE;
        rb.y = y;
        bs_layout_build(cr, note, BS_FONT_SANS, 15.0, col_w, 1.2, 0, &rb.lay);
        rb.h = (int)ceil(rb.lay.total_h);
        push_rblock(app, &cap, rb);
        y += rb.h + 20;
    }

    /* Next story button */
    collect_visible_stories(app, app->reader_sec_idx);
    if (app->reader_story_idx + 1 < app->nvis_stories) {
        const bs_story *nxt = app->vis_stories[app->reader_story_idx + 1];
        char nxt_buf[300];
        snprintf(nxt_buf, sizeof nxt_buf, "Next story: %s \xe2\x86\x92", nxt->title ? nxt->title : "");
        bs_rblock rb;
        memset(&rb, 0, sizeof rb);
        rb.kind = RB_NEXT_BTN;
        rb.y = y; rb.h = 64;
        bs_layout_build(cr, nxt_buf, BS_FONT_SERIF_BOLD, 18.0, col_w - 36, 1.15, 1, &rb.lay);
        push_rblock(app, &cap, rb);
        app->has_next_rect = 1;
        app->next_rect_y0 = y;
        app->next_rect_y1 = y + 64;
        y += 64 + 44;
    } else {
        y += 36;
    }
    app->reader_total_h = y;
}

static void open_story(bs_app *app, int sec_idx, int story_idx)
{
    if (app->store->nsections <= 0) return;
    if (sec_idx < 0) sec_idx = 0;
    if (sec_idx >= app->store->nsections) sec_idx = app->store->nsections - 1;
    collect_visible_stories(app, sec_idx);
    if (app->nvis_stories <= 0) return;
    if (story_idx < 0) story_idx = 0;
    if (story_idx >= app->nvis_stories) story_idx = app->nvis_stories - 1;

    const bs_story *s = app->vis_stories[story_idx];
    app->reader_sec_idx = sec_idx;
    app->reader_story_idx = story_idx;
    app->reader_story = s;
    app->reader_article = bs_store_get_article(app->store, s->id);
    bs_store_mark_read(app->store, s->id, 1, 0);
    bs_store_set_last_story(app->store, sec_idx, s->id);

    app->view = VIEW_READER;
    app->options_open = 0;
    layout_reader(app);

    double frac = bs_store_get_progress(app->store, s->id);
    int vp_h = H - READER_BAR_H - 3;
    int max_sc = app->reader_total_h > vp_h ? (app->reader_total_h - vp_h) : 0;
    app->reader_scroll_y = (frac > 0.0 && frac < 0.98) ? (int)lround(max_sc * frac) : 0;
    update_title(app);
    g80_redraw(app->a);
}

static int move_story(bs_app *app, int delta)
{
    collect_visible_stories(app, app->reader_sec_idx);
    int nxt = app->reader_story_idx + delta;
    if (nxt < 0 || nxt >= app->nvis_stories) return 0;
    open_story(app, app->reader_sec_idx, nxt);
    return 1;
}

static void close_reader(bs_app *app)
{
    if (app->reader_story) {
        bs_store_set_progress(app->store, app->reader_story->id, reader_fraction(app), 1);
    }
    app->view = VIEW_FRONT;
    app->options_open = 0;
    rebuild_feed_boxes(app);
    update_title(app);
    g80_redraw(app->a);
}

/* ---------------------------------------------------------------- Video Playback */

static void on_video_timer(g80_app *a, void *ud);

static void close_video(bs_app *app)
{
    bs_video_stop_async(app->video);
    if (app->view == VIEW_VIDEO) {
        app->view = app->reader_story ? VIEW_READER : VIEW_FRONT;
    }
    update_title(app);
    g80_redraw(app->a);
}

static void on_video_timer(g80_app *a, void *ud)
{
    (void)a;
    bs_app *app = ud;
    bs_vid_state st = bs_video_tick(app->video);
    if (st == BS_VID_FINISHED || st == BS_VID_ERROR) {
        if (st == BS_VID_ERROR && bs_video_error(app->video)[0]) {
            g80_toast(app->a, bs_video_error(app->video), 3000);
        }
        close_video(app);
    }
    if (bs_video_state(app->video) == BS_VID_IDLE && app->vid_timer_id > 0) {
        g80_timer_cancel(app->a, app->vid_timer_id);
        app->vid_timer_id = 0;
    }
}

static void play_video(bs_app *app, const char *path, const char *title)
{
    if (!path || !*path) return;
    unsigned long host_wid = 0;
    const char *wid_env = getenv("G80_WID");
    if (wid_env && *wid_env) host_wid = strtoul(wid_env, NULL, 0);

    if (bs_video_start(app->video, path, host_wid, W, H - VIDEO_BAR_H, g80_headless(app->a)) < 0) {
        g80_toast(app->a, bs_video_error(app->video), 3000);
        return;
    }
    app->view = VIEW_VIDEO;
    app->options_open = 0;
    snprintf(app->video_title, sizeof app->video_title, "%s", title ? title : "Video");
    if (app->vid_timer_id == 0 && !g80_headless(app->a)) {
        app->vid_timer_id = g80_timer_add(app->a, 80, 80, 0, on_video_timer, app);
    }
    update_title(app);
    g80_redraw(app->a);
}

/* ---------------------------------------------------------------- Debounced Save & Auto-Theme */

static void on_save_debounce(g80_app *a, void *ud)
{
    (void)a;
    bs_app *app = ud;
    app->save_timer_id = 0;
    bs_store_save_library(app->store, 0);
}

static void schedule_save(bs_app *app)
{
    if (app->save_timer_id > 0) return;
    app->save_timer_id = g80_timer_add(app->a, 1500, 0, 0, on_save_debounce, app);
}

static void on_theme_timer(g80_app *a, void *ud)
{
    bs_app *app = ud;
    if (app->store->theme_mode == BS_THEME_AUTO) {
        int nl = resolve_light(app);
        if (nl != app->light) {
            app->light = nl;
            g80_redraw(a);
        }
    }
}

/* ---------------------------------------------------------------- Scrolling & Actions */

static void scroll_pixels(bs_app *app, int dy)
{
    if (app->view == VIEW_FRONT) {
        if (!app->feed_scroll || app->section_idx >= app->nsec_scroll) return;
        int cur = app->feed_scroll[app->section_idx];
        int nxt = cur + dy;
        if (nxt < 0) nxt = 0;
        if (nxt > app->feed_max_scroll) nxt = app->feed_max_scroll;
        if (nxt != cur) {
            app->feed_scroll[app->section_idx] = nxt;
            g80_redraw(app->a);
        }
    } else if (app->view == VIEW_READER) {
        int vp_h = H - READER_BAR_H - 3;
        int max_sc = app->reader_total_h > vp_h ? (app->reader_total_h - vp_h) : 0;
        int nxt = app->reader_scroll_y + dy;
        if (nxt < 0) nxt = 0;
        if (nxt > max_sc) nxt = max_sc;
        if (nxt != app->reader_scroll_y) {
            app->reader_scroll_y = nxt;
            if (app->reader_story) {
                bs_store_set_progress(app->store, app->reader_story->id, reader_fraction(app), 0);
                schedule_save(app);
            }
            g80_redraw(app->a);
        }
    }
}

static void handle_action(bs_app *app, bs_action act, int payload)
{
    switch (act) {
    case ACT_OPEN_MENU:
        app->options_open = 1;
        app->opt_focus = 0;
        g80_redraw(app->a);
        break;
    case ACT_OPT_CLOSE:
        app->options_open = 0;
        g80_redraw(app->a);
        break;
    case ACT_TOGGLE_THEME:
        app->store->theme_mode = app->light ? BS_THEME_DARK : BS_THEME_LIGHT;
        app->light = resolve_light(app);
        sync_safety_theme(app);
        app->store->lib_dirty = 1;
        bs_store_save_library(app->store, 0);
        g80_redraw(app->a);
        break;
    case ACT_TAB:
        select_section(app, payload);
        break;
    case ACT_TAB_SCROLL:
        app->tab_scroll_x += payload;
        if (app->tab_scroll_x < 0) app->tab_scroll_x = 0;
        g80_redraw(app->a);
        break;
    case ACT_READER_BACK:
        close_reader(app);
        break;
    case ACT_READER_PREV:
        move_story(app, -1);
        break;
    case ACT_READER_NEXT:
        move_story(app, 1);
        break;
    case ACT_OPT_SIZE: {
        int nxt = app->store->text_step + payload;
        if (nxt < 0) nxt = 0;
        if (nxt >= BS_NUM_READER_SIZES) nxt = BS_NUM_READER_SIZES - 1;
        if (nxt != app->store->text_step) {
            app->store->text_step = nxt;
            app->store->lib_dirty = 1;
            bs_store_save_library(app->store, 0);
            if (app->view == VIEW_READER) {
                double frac = reader_fraction(app);
                layout_reader(app);
                int vp_h = H - READER_BAR_H - 3;
                int max_sc = app->reader_total_h > vp_h ? (app->reader_total_h - vp_h) : 0;
                app->reader_scroll_y = (int)lround(max_sc * frac);
            }
            g80_redraw(app->a);
        }
        break;
    }
    case ACT_OPT_THEME:
        app->store->theme_mode = (bs_theme_mode)payload;
        app->light = resolve_light(app);
        sync_safety_theme(app);
        app->store->lib_dirty = 1;
        bs_store_save_library(app->store, 0);
        g80_redraw(app->a);
        break;
    case ACT_OPT_LAYOUT:
        app->store->layout_mode = (bs_layout_mode)payload;
        app->store->lib_dirty = 1;
        bs_store_save_library(app->store, 0);
        rebuild_feed_boxes(app);
        g80_redraw(app->a);
        break;
    case ACT_OPT_READ_MODE:
        app->store->read_mode = (bs_read_mode)payload;
        app->store->lib_dirty = 1;
        bs_store_save_library(app->store, 0);
        rebuild_feed_boxes(app);
        g80_redraw(app->a);
        break;
    case ACT_OPT_MARK_UNREAD:
        if (app->reader_story) {
            int cur = bs_store_is_read(app->store, app->reader_story->id);
            bs_store_mark_read(app->store, app->reader_story->id, !cur, 1);
            g80_redraw(app->a);
        }
        break;
    case ACT_OPT_CONTINUE:
        if (app->store->has_last_story) {
            int si = app->store->last_section;
            if (si >= 0 && si < app->store->nsections) {
                collect_visible_stories(app, si);
                for (int i = 0; i < app->nvis_stories; i++) {
                    if (app->vis_stories[i]->id &&
                        strcmp(app->vis_stories[i]->id, app->store->last_story_id) == 0) {
                        open_story(app, si, i);
                        return;
                    }
                }
            }
        }
        break;
    case ACT_OPT_JOG_INVERT:
        app->store->jog_invert = !app->store->jog_invert;
        app->store->lib_dirty = 1;
        bs_store_save_library(app->store, 0);
        g80_redraw(app->a);
        break;
    case ACT_OPT_QUIT:
        bs_store_save_library(app->store, 0);
        g80_back_unhandled(app->a);
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------------- Rendering */

static void draw_video_badge(cairo_t *cr, double x, double y)
{
    cairo_set_source_rgba(cr, 0.08, 0.07, 0.06, 0.85);
    cairo_rectangle(cr, x, y, 78, 22);
    cairo_fill(cr);
    bs_rgba white = {1.0, 1.0, 1.0, 1.0};
    draw_icon(cr, "play", x + 6, y + 4, 14, white);
    bs_draw_text(cr, "VIDEO", x + 24, y + 4, BS_FONT_SANS_BOLD, 11.0, white, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
}

static void draw_card(bs_app *app, cairo_t *cr, const bs_palette *p, const bs_feed_box *fb, double y)
{
    const bs_story *s = fb->story;
    int read_dim = (app->store->read_mode == BS_READ_DIM && bs_store_is_read(app->store, s->id));
    double alpha = read_dim ? 0.50 : 1.0;

    char ago[64] = "";
    bs_format_ago(s->published_ms, bs_epoch_ms(), ago, sizeof ago);
    char dateline[256] = "";
    if (s->channel_name && *s->channel_name && ago[0]) {
        snprintf(dateline, sizeof dateline, "%s  \xc2\xb7  %s", s->channel_name, ago);
    } else if (s->channel_name && *s->channel_name) {
        snprintf(dateline, sizeof dateline, "%s", s->channel_name);
    } else if (ago[0]) {
        snprintf(dateline, sizeof dateline, "%s", ago);
    }
    bs_rgba accent = bs_readable_accent(s->accent, app->light);
    double x = fb->x, w = fb->w, h = fb->h;

    if (fb->kind == BS_SLOT_HERO) {
        set_rgba(cr, p->surface);
        cairo_rectangle(cr, x, y, w, h);
        cairo_fill(cr);

        char img_p[600];
        const char *rel = (s->local_image && *s->local_image) ? s->local_image : s->local_thumb;
        int need_blocks = 0;
        if (bs_store_media_path(app->store, rel, img_p, sizeof img_p)) {
            cairo_surface_t *surf = bs_img_get_cropped(app->images, img_p, (int)w, (int)h, 1);
            if (surf) {
                cairo_save(cr);
                cairo_set_source_surface(cr, surf, x, y);
                cairo_paint_with_alpha(cr, alpha);
                cairo_restore(cr);
                need_blocks = bs_img_needs_hero_blocks(app->images, img_p, (int)w, (int)h);
            }
        }
        cairo_pattern_t *pat = cairo_pattern_create_linear(0, y + h * 0.25, 0, y + h);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, 0, 0, 0, 0.0);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, 0, 0, 0, 0.94);
        cairo_set_source(cr, pat);
        cairo_rectangle(cr, x, y + h * 0.25, w, h * 0.75);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);

        double pad = 22;
        double tw = w - pad * 2;
        bs_text_layout ex_lay, ti_lay;
        bs_layout_build(cr, s->excerpt ? s->excerpt : "", BS_FONT_SERIF, 14.5, tw, 1.15, 2, &ex_lay);
        bs_layout_build(cr, s->title ? s->title : "", BS_FONT_SERIF_BOLD, 24.0, tw, 1.06, 3, &ti_lay);
        double eh = ex_lay.total_h;
        double th = ti_lay.total_h;
        double ty = y + h - pad - (eh > 0 ? eh + 8 : 0) - th;
        double dy = ty - 22;

        if (need_blocks) {
            cairo_set_source_rgba(cr, 0.06, 0.05, 0.04, 0.82);
            cairo_rectangle(cr, x + pad - 6, dy - 4, tw + 12, (y + h - pad + 4) - (dy - 4));
            cairo_fill(cr);
        }
        bs_draw_text(cr, dateline, x + pad, dy, BS_FONT_SANS_BOLD, 13.0,
                     (bs_rgba){0.92, 0.90, 0.87, 1.0}, tw, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        bs_layout_draw(cr, &ti_lay, x + pad, ty, tw, BS_ALIGN_LEFT, (bs_rgba){0.96, 0.94, 0.90, 1.0});
        if (eh > 0) {
            bs_layout_draw(cr, &ex_lay, x + pad, ty + th + 8, tw, BS_ALIGN_LEFT,
                           (bs_rgba){0.80, 0.77, 0.73, 1.0});
        }
        bs_layout_free(&ex_lay);
        bs_layout_free(&ti_lay);
        if (s->has_video) draw_video_badge(cr, x + w - 96, y + 14);
        return;
    }

    set_rgba(cr, p->surface);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    set_rgba(cr, p->rule);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
    cairo_stroke(cr);

    double pad = 14;
    bs_rgba title_col = read_dim ? p->muted : p->ink;

    if (fb->kind == BS_SLOT_TILE) {
        int img_h = (int)lround(w * 9.0 / 16.0);
        if (img_h > (int)h - 102) img_h = (int)h - 102;
        char img_p[600];
        const char *rel = (s->local_thumb && *s->local_thumb) ? s->local_thumb : s->local_image;
        if (img_h > 0 && bs_store_media_path(app->store, rel, img_p, sizeof img_p)) {
            cairo_surface_t *surf = bs_img_get_cropped(app->images, img_p, (int)w, img_h, 1);
            if (surf) {
                cairo_save(cr);
                cairo_set_source_surface(cr, surf, x, y);
                cairo_paint_with_alpha(cr, alpha);
                cairo_restore(cr);
            }
        }
        if (s->has_video) draw_video_badge(cr, x + w - 88, y + 8);
        double ty = y + img_h + 10;
        bs_draw_text(cr, dateline, x + pad, ty, BS_FONT_SANS_BOLD, 11.5, accent,
                     w - pad * 2, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        bs_draw_text(cr, s->title ? s->title : "", x + pad, ty + 18, BS_FONT_SERIF_BOLD, 15.0,
                     title_col, w - pad * 2, 1.08, 3, BS_ALIGN_LEFT, NULL, NULL);
    } else if (fb->kind == BS_SLOT_COMPACT) {
        int thumb = (int)lround(w * 0.28);
        if (thumb > (int)(h - pad * 2)) thumb = (int)(h - pad * 2);
        char img_p[600];
        const char *rel = (s->local_thumb && *s->local_thumb) ? s->local_thumb : s->local_image;
        if (thumb > 0 && bs_store_media_path(app->store, rel, img_p, sizeof img_p)) {
            cairo_surface_t *surf = bs_img_get_cropped(app->images, img_p, thumb, thumb, 1);
            if (surf) {
                cairo_save(cr);
                cairo_set_source_surface(cr, surf, x + w - pad - thumb, y + (h - thumb) * 0.5);
                cairo_paint_with_alpha(cr, alpha);
                cairo_restore(cr);
            }
        }
        if (s->has_video && thumb > 0) draw_video_badge(cr, x + w - pad - thumb, y + (h - thumb) * 0.5);
        double tw = w - pad * 3 - thumb;
        bs_draw_text(cr, dateline, x + pad, y + pad, BS_FONT_SANS_BOLD, 11.5, accent,
                     tw, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        bs_draw_text(cr, s->title ? s->title : "", x + pad, y + pad + 19, BS_FONT_SERIF_BOLD, 15.0,
                     title_col, tw, 1.10, 4, BS_ALIGN_LEFT, NULL, NULL);
    } else { /* BS_SLOT_BRIEF */
        double tw = w - pad * 2;
        bs_draw_text(cr, dateline, x + pad, y + pad, BS_FONT_SANS_BOLD, 11.5, accent,
                     tw, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        double th = 0;
        bs_draw_text(cr, s->title ? s->title : "", x + pad, y + pad + 19, BS_FONT_SERIF_BOLD, 16.0,
                     title_col, tw, 1.10, 3, BS_ALIGN_LEFT, NULL, &th);
        if (s->excerpt && *s->excerpt && y + pad + 25 + th + 22 < y + h) {
            bs_draw_text(cr, s->excerpt, x + pad, y + pad + 25 + th, BS_FONT_SERIF, 13.0,
                         p->muted, tw, 1.15, 2, BS_ALIGN_LEFT, NULL, NULL);
        }
    }
}

static void draw_front(bs_app *app, cairo_t *cr, const bs_palette *p)
{
    set_rgba(cr, p->paper);
    cairo_rectangle(cr, 0, 0, W, HEADER_H + STRIP_H);
    cairo_fill(cr);

    double mw = 0;
    bs_draw_text(cr, "Broadsheet", GUTTER, 8, BS_FONT_SERIF_BOLD, 25.0, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, &mw, NULL);

    double rx = GUTTER + mw + 14;
    set_rgba(cr, p->accent);
    cairo_rectangle(cr, rx, 22, 24, 3);
    cairo_fill(cr);

    time_t now_s = time(NULL);
    struct tm lt;
    localtime_r(&now_s, &lt);
    char date_str[48], ago[48] = "", sub[128];
    strftime(date_str, sizeof date_str, "%a, %b %d", &lt);
    bs_format_ago(app->store->synced_at_ms, bs_epoch_ms(), ago, sizeof ago);
    if (ago[0]) snprintf(sub, sizeof sub, "%s  \xc2\xb7  Synced %s", date_str, ago);
    else snprintf(sub, sizeof sub, "%s", date_str);
    bs_draw_text(cr, sub, rx + 34, 15, BS_FONT_SANS, 13.5, p->muted, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);

    /* Right header buttons: Day/Night + Options */
    int tx = W - GUTTER - 130 - 10 - 110;
    set_rgba(cr, p->surface);
    cairo_rectangle(cr, tx, 5, 110, 34);
    cairo_fill(cr);
    bs_draw_text(cr, app->light ? "Night" : "Day", tx, 14, BS_FONT_SANS_BOLD, 14.0,
                 p->ink, 110, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
    add_hitbox(app, tx, 3, 110, 38, ACT_TOGGLE_THEME, 0);

    int ox = W - GUTTER - 130;
    set_rgba(cr, p->surface);
    cairo_rectangle(cr, ox, 5, 130, 34);
    cairo_fill(cr);
    draw_icon(cr, "menu", ox + 12, 12, 20, p->ink);
    bs_draw_text(cr, "Options", ox + 38, 14, BS_FONT_SANS_BOLD, 14.0, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
    add_hitbox(app, ox, 3, 130, 38, ACT_OPEN_MENU, 0);

    /* Category tab strip */
    int sy = HEADER_H;
    set_rgba(cr, p->rail);
    cairo_rectangle(cr, 0, sy, W, STRIP_H);
    cairo_fill(cr);

    int nsec = app->store->nsections;
    if (nsec > 0) {
        int *tab_w = calloc((size_t)nsec, sizeof(int));
        if (tab_w) {
            int total_w = 0;
            for (int i = 0; i < nsec; i++) {
                double tw = 0;
                bs_measure_text(cr, app->store->sections[i].title, BS_FONT_SANS_BOLD, 15.0,
                                -1, 1.1, 1, &tw, NULL);
                int w = (int)ceil(tw) + 32;
                if (w < 96) w = 96;
                tab_w[i] = w;
                total_w += w;
            }
            int need_arrows = total_w > (W - GUTTER * 2);
            int arrow_w = need_arrows ? 44 : 0;
            int strip_x0 = GUTTER + arrow_w;
            int strip_x1 = W - GUTTER - arrow_w;
            int max_sc = total_w > (strip_x1 - strip_x0) ? total_w - (strip_x1 - strip_x0) : 0;
            if (app->tab_scroll_x > max_sc) app->tab_scroll_x = max_sc;
            if (app->tab_scroll_x < 0) app->tab_scroll_x = 0;

            cairo_save(cr);
            cairo_rectangle(cr, strip_x0, sy, strip_x1 - strip_x0, STRIP_H);
            cairo_clip(cr);
            int cx = strip_x0 - app->tab_scroll_x;
            for (int i = 0; i < nsec; i++) {
                int tw = tab_w[i];
                int active = (i == app->section_idx);
                if (active) {
                    set_rgba(cr, p->surface_hi);
                    cairo_rectangle(cr, cx, sy + 2, tw, STRIP_H - 2);
                    cairo_fill(cr);
                    set_rgba(cr, p->accent);
                    cairo_rectangle(cr, cx, sy + STRIP_H - 3, tw, 3);
                    cairo_fill(cr);
                }
                bs_draw_text(cr, app->store->sections[i].title, cx, sy + 14,
                             active ? BS_FONT_SANS_BOLD : BS_FONT_SANS, 15.0,
                             active ? p->ink : p->muted, tw, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
                int vx0 = cx > strip_x0 ? cx : strip_x0;
                int vx1 = (cx + tw) < strip_x1 ? (cx + tw) : strip_x1;
                if (vx1 > vx0) add_hitbox(app, vx0, sy, vx1 - vx0, STRIP_H, ACT_TAB, i);
                cx += tw;
            }
            cairo_restore(cr);

            if (need_arrows) {
                set_rgba(cr, p->surface);
                cairo_rectangle(cr, GUTTER, sy + 4, 38, STRIP_H - 8);
                cairo_fill(cr);
                draw_icon(cr, "left", GUTTER + 9, sy + 13, 20, p->ink);
                add_hitbox(app, GUTTER, sy, 42, STRIP_H, ACT_TAB_SCROLL, -240);

                int rx_a = W - GUTTER - 38;
                set_rgba(cr, p->surface);
                cairo_rectangle(cr, rx_a, sy + 4, 38, STRIP_H - 8);
                cairo_fill(cr);
                draw_icon(cr, "right", rx_a + 9, sy + 13, 20, p->ink);
                add_hitbox(app, rx_a - 4, sy, 42, STRIP_H, ACT_TAB_SCROLL, 240);
            }
            free(tab_w);
        }
    }

    set_rgba(cr, p->rule);
    cairo_rectangle(cr, 0, TOP_H - 1, W, 1);
    cairo_fill(cr);

    if (app->store->nsections == 0 || app->nfeed_boxes == 0) {
        bs_draw_text(cr, "No stories synced on this card.\nRun tools/broadsheetcard/sync_news.py on your Mac.",
                     0, 260, BS_FONT_SERIF, 22.0, p->muted, W, 1.4, 0, BS_ALIGN_CENTER, NULL, NULL);
        return;
    }

    int scroll_y = (app->feed_scroll && app->section_idx < app->nsec_scroll)
                   ? app->feed_scroll[app->section_idx] : 0;

    cairo_save(cr);
    cairo_rectangle(cr, 0, TOP_H, W, H - TOP_H);
    cairo_clip(cr);
    for (int i = 0; i < app->nfeed_boxes; i++) {
        const bs_feed_box *fb = &app->feed_boxes[i];
        double cy = TOP_H + fb->y - scroll_y;
        if (cy + fb->h < TOP_H || cy > H) continue;
        draw_card(app, cr, p, fb, cy);
    }
    cairo_restore(cr);

    if (app->feed_max_scroll > 0) {
        int vp_h = H - TOP_H - 16;
        int thumb_h = (int)((double)vp_h * vp_h / (vp_h + app->feed_max_scroll));
        if (thumb_h < 36) thumb_h = 36;
        int thumb_y = TOP_H + 8 + (int)((vp_h - thumb_h) * (double)scroll_y / app->feed_max_scroll);
        set_rgba(cr, p->rule);
        cairo_rectangle(cr, W - 8, TOP_H + 8, 4, vp_h);
        cairo_fill(cr);
        set_rgba(cr, p->accent);
        cairo_rectangle(cr, W - 8, thumb_y, 4, thumb_h);
        cairo_fill(cr);
    }
}

static void draw_reader(bs_app *app, cairo_t *cr, const bs_palette *p)
{
    set_rgba(cr, p->rail);
    cairo_rectangle(cr, 0, 0, W, READER_BAR_H);
    cairo_fill(cr);

    /* Back button */
    set_rgba(cr, p->surface);
    cairo_rectangle(cr, 16, 6, 120, 40);
    cairo_fill(cr);
    draw_icon(cr, "back", 26, 15, 22, p->ink);
    bs_draw_text(cr, "Back", 56, 17, BS_FONT_SANS_BOLD, 15.0, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
    add_hitbox(app, 12, 2, 128, 48, ACT_READER_BACK, 0);

    /* Counter */
    const char *sec_title = (app->reader_sec_idx < app->store->nsections &&
                             app->store->sections[app->reader_sec_idx].title)
                            ? app->store->sections[app->reader_sec_idx].title : "";
    int pct = (int)lround(reader_fraction(app) * 100.0);
    char info[160];
    snprintf(info, sizeof info, "%s  \xc2\xb7  %d of %d  \xc2\xb7  %d%%",
             sec_title, app->reader_story_idx + 1,
             app->nvis_stories > 0 ? app->nvis_stories : 1, pct);
    bs_draw_text(cr, info, 156, 18, BS_FONT_SANS, 14.0, p->muted, W - 520, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);

    /* Prev / Next / Options */
    int px = W - 16 - 56 - 10 - 100 - 10 - 100;
    int has_prev = app->reader_story_idx > 0;
    int has_next = app->reader_story_idx + 1 < app->nvis_stories;

    set_rgba(cr, p->surface);
    cairo_rectangle(cr, px, 6, 100, 40);
    cairo_fill(cr);
    draw_icon(cr, "left", px + 10, 16, 20, has_prev ? p->ink : p->faint);
    bs_draw_text(cr, "Prev", px + 36, 17, BS_FONT_SANS_BOLD, 14.5,
                 has_prev ? p->ink : p->faint, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
    if (has_prev) add_hitbox(app, px, 2, 100, 48, ACT_READER_PREV, 0);

    int nx = px + 110;
    set_rgba(cr, p->surface);
    cairo_rectangle(cr, nx, 6, 100, 40);
    cairo_fill(cr);
    bs_draw_text(cr, "Next", nx + 18, 17, BS_FONT_SANS_BOLD, 14.5,
                 has_next ? p->ink : p->faint, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
    draw_icon(cr, "right", nx + 70, 16, 20, has_next ? p->ink : p->faint);
    if (has_next) add_hitbox(app, nx, 2, 100, 48, ACT_READER_NEXT, 0);

    int mx = W - 16 - 56;
    set_rgba(cr, p->surface);
    cairo_rectangle(cr, mx, 6, 56, 40);
    cairo_fill(cr);
    draw_icon(cr, "menu", mx + 17, 15, 22, p->ink);
    add_hitbox(app, mx - 4, 2, 64, 48, ACT_OPEN_MENU, 0);

    /* Progress bar */
    set_rgba(cr, p->rule);
    cairo_rectangle(cr, 0, READER_BAR_H, W, 3);
    cairo_fill(cr);
    int pw = (int)lround(W * reader_fraction(app));
    if (pw > 0) {
        set_rgba(cr, p->accent);
        cairo_rectangle(cr, 0, READER_BAR_H, pw, 3);
        cairo_fill(cr);
    }

    int vp_y = READER_BAR_H + 3;
    int vp_h = H - vp_y;
    int col_w = reader_col_width(app);
    double col_x = (W - col_w) * 0.5;

    cairo_save(cr);
    cairo_rectangle(cr, 0, vp_y, W, vp_h);
    cairo_clip(cr);

    for (int i = 0; i < app->nrblocks; i++) {
        const bs_rblock *rb = &app->rblocks[i];
        double by = vp_y + rb->y - app->reader_scroll_y;
        if (by + rb->h < vp_y || by > H) continue;
        switch (rb->kind) {
        case RB_DATELINE:
            if (rb->channel[0]) {
                bs_rgba acc = bs_readable_accent(rb->accent, app->light);
                bs_layout_draw(cr, &rb->ch_lay, col_x, by, -1, BS_ALIGN_LEFT, acc);
                bs_layout_draw(cr, &rb->lay, col_x + rb->ch_lay.total_w, by, -1, BS_ALIGN_LEFT, p->muted);
            } else {
                bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_LEFT, p->muted);
            }
            break;
        case RB_HEADLINE:
        case RB_HEADING:
            bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_LEFT, p->ink);
            break;
        case RB_BYLINE:
        case RB_CAPTION:
            bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_LEFT, p->faint);
            break;
        case RB_STANDFIRST:
            bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_LEFT, p->muted);
            break;
        case RB_PARAGRAPH:
            bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_LEFT, p->body);
            break;
        case RB_QUOTE:
            set_rgba(cr, p->accent);
            cairo_rectangle(cr, col_x + 4, by, 3, rb->h);
            cairo_fill(cr);
            bs_layout_draw(cr, &rb->lay, col_x + 22, by, col_w - 28, BS_ALIGN_LEFT, p->ink);
            break;
        case RB_IMAGE: {
            int iw = 0, ih = 0;
            cairo_surface_t *surf = bs_img_get_fit_width(app->images, rb->path, col_w, 400, &iw, &ih);
            if (surf) {
                cairo_set_source_surface(cr, surf, col_x, by);
                cairo_paint(cr);
            }
            break;
        }
        case RB_VIDEO: {
            set_rgba(cr, p->surface);
            cairo_rectangle(cr, col_x, by, rb->w, rb->h);
            cairo_fill(cr);
            if (rb->path[0]) {
                cairo_surface_t *surf = bs_img_get_cropped(app->images, rb->path, rb->w, rb->h, 0);
                if (surf) {
                    cairo_set_source_surface(cr, surf, col_x, by);
                    cairo_paint(cr);
                }
            }
            cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
            cairo_rectangle(cr, col_x, by, rb->w, rb->h);
            cairo_fill(cr);
            double bw_btn = 240, bh_btn = 64;
            double bx_btn = col_x + (rb->w - bw_btn) * 0.5;
            double by_btn = by + (rb->h - bh_btn) * 0.5;
            bs_rgba white = {1, 1, 1, 1};
            if (rb->video[0]) {
                set_rgba(cr, p->accent);
                cairo_rectangle(cr, bx_btn, by_btn, bw_btn, bh_btn);
                cairo_fill(cr);
                draw_icon(cr, "play", bx_btn + 22, by_btn + 18, 28, white);
                bs_draw_text(cr, "Play Video", bx_btn + 62, by_btn + 21, BS_FONT_SANS_BOLD, 19.0,
                             white, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
            } else {
                cairo_set_source_rgba(cr, 0.15, 0.14, 0.13, 0.90);
                cairo_rectangle(cr, bx_btn, by_btn, bw_btn, bh_btn);
                cairo_fill(cr);
                bs_draw_text(cr, "Video not synced", bx_btn, by_btn + 22, BS_FONT_SANS_BOLD, 16.0,
                             (bs_rgba){0.85, 0.82, 0.78, 1.0}, bw_btn, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
            }
            break;
        }
        case RB_DIVIDER:
            set_rgba(cr, p->rule);
            cairo_rectangle(cr, col_x + (col_w - 120) * 0.5, by, 120, 1);
            cairo_fill(cr);
            break;
        case RB_NOTE:
            bs_layout_draw(cr, &rb->lay, col_x, by, col_w, BS_ALIGN_CENTER, p->faint);
            break;
        case RB_NEXT_BTN:
            set_rgba(cr, p->surface);
            cairo_rectangle(cr, col_x, by, col_w, rb->h);
            cairo_fill(cr);
            set_rgba(cr, p->accent);
            cairo_rectangle(cr, col_x, by, 4, rb->h);
            cairo_fill(cr);
            bs_layout_draw(cr, &rb->lay, col_x + 20, by + 20, col_w - 36, BS_ALIGN_LEFT, p->ink);
            break;
        }
    }
    cairo_restore(cr);

    int max_sc = app->reader_total_h > vp_h ? (app->reader_total_h - vp_h) : 0;
    if (max_sc > 0) {
        int track_h = vp_h - 16;
        int thumb_h = (int)((double)track_h * vp_h / app->reader_total_h);
        if (thumb_h < 36) thumb_h = 36;
        int thumb_y = vp_y + 8 + (int)((track_h - thumb_h) * (double)app->reader_scroll_y / max_sc);
        set_rgba(cr, p->rule);
        cairo_rectangle(cr, W - 8, vp_y + 8, 4, track_h);
        cairo_fill(cr);
        set_rgba(cr, p->accent);
        cairo_rectangle(cr, W - 8, thumb_y, 4, thumb_h);
        cairo_fill(cr);
    }
}

static void draw_opt_bg(cairo_t *cr, const bs_palette *p, int x, int y, int w, int h, int selected)
{
    set_rgba(cr, selected ? p->surface_hi : p->surface);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    if (selected) {
        set_rgba(cr, p->accent);
        cairo_rectangle(cr, x, y, 4, h);
        cairo_fill(cr);
    }
}

static int draw_seg_row(bs_app *app, cairo_t *cr, const bs_palette *p, int x, int y, int w,
                        const char *label, const char *const *names, const int *vals, int n,
                        int current, bs_action act, int selected)
{
    int rh = 76;
    draw_opt_bg(cr, p, x, y, w, rh, selected);
    bs_draw_text(cr, label, x + 16, y + 10, BS_FONT_SANS_BOLD, 15.0, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
    int gap = 8;
    int sw = (w - 32 - gap * (n - 1)) / n;
    int sy = y + 34;
    bs_rgba white = {1, 1, 1, 1};
    for (int i = 0; i < n; i++) {
        int sx = x + 16 + i * (sw + gap);
        int active = (vals[i] == current);
        set_rgba(cr, active ? p->accent : p->surface_hi);
        cairo_rectangle(cr, sx, sy, sw, 32);
        cairo_fill(cr);
        bs_draw_text(cr, names[i], sx, sy + 8, active ? BS_FONT_SANS_BOLD : BS_FONT_SANS, 14.0,
                     active ? white : p->ink, sw, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
        add_opt_hitbox(app, sx, sy, sw, 32, act, vals[i]);
    }
    return rh;
}

static void draw_options(bs_app *app, cairo_t *cr, const bs_palette *p)
{
    app->nopt_hitboxes = 0;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.56);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);

    int px = 780, pw = 500;
    set_rgba(cr, p->rail);
    cairo_rectangle(cr, px, 0, pw, H);
    cairo_fill(cr);
    set_rgba(cr, p->rule);
    cairo_rectangle(cr, px, 0, 1, H);
    cairo_fill(cr);

    bs_draw_text(cr, "Options", px + 24, 16, BS_FONT_SERIF_BOLD, 25.0, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);

    set_rgba(cr, p->surface);
    cairo_rectangle(cr, W - 104, 14, 80, 34);
    cairo_fill(cr);
    bs_draw_text(cr, "Done", W - 104, 22, BS_FONT_SANS_BOLD, 14.5, p->ink, 80, 1.1, 1,
                 BS_ALIGN_CENTER, NULL, NULL);
    add_opt_hitbox(app, W - 104, 10, 84, 42, ACT_OPT_CLOSE, 0);

    int y = 62;
    int row_x = px + 24;
    int row_w = pw - 48;

    /* Row 0: Text size */
    int rh = 54;
    draw_opt_bg(cr, p, row_x, y, row_w, rh, app->opt_focus == 0);
    char sz_val[24];
    int step = app->store->text_step;
    if (step < 0) step = 0;
    if (step >= BS_NUM_READER_SIZES) step = BS_NUM_READER_SIZES - 1;
    snprintf(sz_val, sizeof sz_val, "%d pt", (int)lround(BS_READER_SIZES[step]));
    bs_draw_text(cr, "Text size", row_x + 16, y + 17, BS_FONT_SANS_BOLD, 15.5, p->ink, -1, 1.1, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
    set_rgba(cr, p->surface_hi);
    cairo_rectangle(cr, row_x + row_w - 190, y + 7, 48, 40);
    cairo_rectangle(cr, row_x + row_w - 60, y + 7, 48, 40);
    cairo_fill(cr);
    draw_icon(cr, "left", row_x + row_w - 176, y + 17, 20, p->ink);
    bs_draw_text(cr, sz_val, row_x + row_w - 140, y + 17, BS_FONT_SANS_BOLD, 15.0,
                 p->ink, 78, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
    draw_icon(cr, "right", row_x + row_w - 46, y + 17, 20, p->ink);
    add_opt_hitbox(app, row_x + row_w - 196, y + 4, 56, 46, ACT_OPT_SIZE, -1);
    add_opt_hitbox(app, row_x + row_w - 66, y + 4, 56, 46, ACT_OPT_SIZE, 1);
    y += rh + 8;

    /* Row 1: Theme */
    static const char *const th_names[3] = {"Auto", "Light", "Dark"};
    static const int th_vals[3] = {BS_THEME_AUTO, BS_THEME_LIGHT, BS_THEME_DARK};
    y += draw_seg_row(app, cr, p, row_x, y, row_w, "Theme", th_names, th_vals, 3,
                      app->store->theme_mode, ACT_OPT_THEME, app->opt_focus == 1) + 8;

    /* Row 2: Front page layout */
    static const char *const ly_names[2] = {"Dynamic", "Big tile"};
    static const int ly_vals[2] = {BS_LAYOUT_DYNAMIC, BS_LAYOUT_BIG};
    y += draw_seg_row(app, cr, p, row_x, y, row_w, "Front page layout", ly_names, ly_vals, 2,
                      app->store->layout_mode, ACT_OPT_LAYOUT, app->opt_focus == 2) + 8;

    /* Row 3: Read stories */
    static const char *const rm_names[3] = {"Keep", "Dim", "Hide"};
    static const int rm_vals[3] = {BS_READ_KEEP, BS_READ_DIM, BS_READ_HIDE};
    y += draw_seg_row(app, cr, p, row_x, y, row_w, "Read stories", rm_names, rm_vals, 3,
                      app->store->read_mode, ACT_OPT_READ_MODE, app->opt_focus == 3) + 8;

    /* Row 4: Mark unread / Continue reading */
    if (app->view == VIEW_READER && app->reader_story) {
        int is_rd = bs_store_is_read(app->store, app->reader_story->id);
        draw_opt_bg(cr, p, row_x, y, row_w, 48, app->opt_focus == 4);
        bs_draw_text(cr, is_rd ? "Mark as unread" : "Mark as read", row_x + 16, y + 14,
                     BS_FONT_SANS_BOLD, 15.5, p->ink, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        add_opt_hitbox(app, row_x, y, row_w, 48, ACT_OPT_MARK_UNREAD, 0);
        y += 56;
    } else if (app->store->has_last_story) {
        draw_opt_bg(cr, p, row_x, y, row_w, 48, app->opt_focus == 4);
        bs_draw_text(cr, "Continue reading last story", row_x + 16, y + 14,
                     BS_FONT_SANS_BOLD, 15.5, p->ink, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
        add_opt_hitbox(app, row_x, y, row_w, 48, ACT_OPT_CONTINUE, 0);
        y += 56;
    }

    /* Row 5: Jog dial scroll */
    draw_opt_bg(cr, p, row_x, y, row_w, 48, app->opt_focus == 5);
    bs_draw_text(cr, "Jog dial scroll", row_x + 16, y + 14, BS_FONT_SANS_BOLD, 15.5, p->ink,
                 -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
    bs_draw_text(cr, app->store->jog_invert ? "Inverted" : "Normal", row_x + row_w - 130, y + 15,
                 BS_FONT_SANS, 14.5, p->muted, 114, 1.1, 1, BS_ALIGN_RIGHT, NULL, NULL);
    add_opt_hitbox(app, row_x, y, row_w, 48, ACT_OPT_JOG_INVERT, 0);
    y += 56;

    /* Row 6: Quit to Apps grid */
    draw_opt_bg(cr, p, row_x, y, row_w, 50, app->opt_focus == 6);
    bs_draw_text(cr, "Quit Broadsheet", row_x + 16, y + 15, BS_FONT_SANS_BOLD, 15.5,
                 p->ink, -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);
    add_opt_hitbox(app, row_x, y, row_w, 50, ACT_OPT_QUIT, 0);

    /* Footer stats */
    char foot[160];
    snprintf(foot, sizeof foot, "Card: %d sections \xc2\xb7 %d stories \xc2\xb7 %d videos",
             app->store->stat_sections, app->store->stat_articles, app->store->stat_videos);
    bs_draw_text(cr, foot, row_x, H - 36, BS_FONT_SANS, 12.5, p->faint, row_w, 1.2, 1,
                 BS_ALIGN_LEFT, NULL, NULL);
}

static void draw_video_view(bs_app *app, cairo_t *cr, const bs_palette *p)
{
    cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
    cairo_rectangle(cr, 0, 0, W, H - VIDEO_BAR_H);
    cairo_fill(cr);

    bs_draw_text(cr, "Playing video...", 0, (H - VIDEO_BAR_H) * 0.5 - 12, BS_FONT_SANS, 22.0,
                 (bs_rgba){0.85, 0.85, 0.85, 1.0}, W, 1.2, 1, BS_ALIGN_CENTER, NULL, NULL);

    int by = H - VIDEO_BAR_H;
    cairo_set_source_rgb(cr, 0.07, 0.06, 0.05);
    cairo_rectangle(cr, 0, by, W, VIDEO_BAR_H);
    cairo_fill(cr);

    set_rgba(cr, p->accent);
    cairo_rectangle(cr, 0, by, W, 2);
    cairo_fill(cr);

    bs_rgba btn_col = {0.18, 0.16, 0.14, 1.0};
    bs_rgba off_white = {0.96, 0.94, 0.90, 1.0};
    bs_rgba white = {1.0, 1.0, 1.0, 1.0};

    set_rgba(cr, btn_col);
    cairo_rectangle(cr, 12, by + 6, 200, 52);
    cairo_fill(cr);
    draw_icon(cr, "back", 24, by + 20, 24, off_white);
    bs_draw_text(cr, "Back to Story", 58, by + 21, BS_FONT_SANS_BOLD, 16.5, off_white,
                 -1, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);

    bs_draw_text(cr, app->video_title[0] ? app->video_title : "Video", 232, by + 20,
                 BS_FONT_SERIF_BOLD, 18.0, off_white, W - 470, 1.1, 1, BS_ALIGN_LEFT, NULL, NULL);

    cairo_set_source_rgb(cr, 0.77, 0.15, 0.17);
    cairo_rectangle(cr, W - 212, by + 6, 200, 52);
    cairo_fill(cr);
    bs_draw_text(cr, "Close Video", W - 212, by + 21, BS_FONT_SANS_BOLD, 16.5, white,
                 200, 1.1, 1, BS_ALIGN_CENTER, NULL, NULL);
}

static void on_draw(g80_app *a, cairo_t *cr, void *ud)
{
    (void)a;
    bs_app *app = ud;
    const bs_palette *p = bs_get_palette(app->light);
    app->nhitboxes = 0;

    set_rgba(cr, p->paper);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);

    if (app->view == VIEW_FRONT) draw_front(app, cr, p);
    else if (app->view == VIEW_READER) draw_reader(app, cr, p);
    else if (app->view == VIEW_VIDEO) draw_video_view(app, cr, p);

    if (app->options_open) draw_options(app, cr, p);
    g80_safety_draw(&app->safety, cr);
}

/* ---------------------------------------------------------------- Input Callbacks */

static void options_jog(bs_app *app, int delta)
{
    int nxt = app->opt_focus + (delta > 0 ? 1 : -1);
    int has_r4 = (app->view == VIEW_READER && app->reader_story) || app->store->has_last_story;
    if (!has_r4 && nxt == 4) nxt += (delta > 0 ? 1 : -1);
    if (nxt < 0) nxt = 0;
    if (nxt > 6) nxt = 6;
    app->opt_focus = nxt;
    g80_redraw(app->a);
}

static void options_push_or_lr(bs_app *app, int dir)
{
    switch (app->opt_focus) {
    case 0:
        handle_action(app, ACT_OPT_SIZE, dir == 0 ? 1 : dir);
        break;
    case 1: {
        int v = (int)app->store->theme_mode + (dir == 0 ? 1 : dir);
        if (v > 2) v = 0;
        if (v < 0) v = 2;
        handle_action(app, ACT_OPT_THEME, v);
        break;
    }
    case 2:
        handle_action(app, ACT_OPT_LAYOUT, app->store->layout_mode == BS_LAYOUT_DYNAMIC ? BS_LAYOUT_BIG : BS_LAYOUT_DYNAMIC);
        break;
    case 3: {
        int v = (int)app->store->read_mode + (dir == 0 ? 1 : dir);
        if (v > 2) v = 0;
        if (v < 0) v = 2;
        handle_action(app, ACT_OPT_READ_MODE, v);
        break;
    }
    case 4:
        if (dir == 0) {
            if (app->view == VIEW_READER && app->reader_story) handle_action(app, ACT_OPT_MARK_UNREAD, 0);
            else if (app->store->has_last_story) handle_action(app, ACT_OPT_CONTINUE, 0);
        }
        break;
    case 5:
        handle_action(app, ACT_OPT_JOG_INVERT, 0);
        break;
    case 6:
        if (dir == 0) handle_action(app, ACT_OPT_QUIT, 0);
        break;
    }
}

static void on_jog(bs_app *app, int detents)
{
    if (!detents) return;
    if (app->store->jog_invert) detents = -detents;
    if (app->options_open) {
        options_jog(app, detents);
        return;
    }
    if (app->view == VIEW_FRONT) scroll_pixels(app, detents * JOG_FEED_STEP);
    else if (app->view == VIEW_READER) scroll_pixels(app, detents * JOG_READER_STEP);
}

static void on_parked(g80_app *a, int parked, void *ud)
{
    bs_app *app = ud;
    (void)a;
    g80_safety_on_parked(&app->safety, parked);
    if (g80_safety_is_blocking(&app->safety) && app->view == VIEW_VIDEO) {
        close_video(app);
    }
}

static void on_key(g80_app *a, g80_key key, g80_keystate state, int n, void *ud)
{
    bs_app *app = ud;
    if (g80_safety_on_key(&app->safety, key, state, n)) return;
    if (state != G80_PRESS && state != G80_LONG) return;

    if (key == G80_KEY_JOG) {
        on_jog(app, n);
        return;
    }
    if (key == G80_KEY_BACK && state == G80_PRESS) {
        if (app->view == VIEW_VIDEO) close_video(app);
        else if (app->options_open) { app->options_open = 0; g80_redraw(a); }
        else if (app->view == VIEW_READER) close_reader(app);
        else g80_back_unhandled(a);
        return;
    }
    if (key == G80_KEY_MENU) {
        if (app->view != VIEW_VIDEO) {
            app->options_open = !app->options_open;
            app->opt_focus = 0;
            g80_redraw(a);
        }
        return;
    }
    if (key == G80_KEY_UP) {
        if (app->options_open) options_jog(app, -1);
        else on_jog(app, -3);
        return;
    }
    if (key == G80_KEY_DOWN) {
        if (app->options_open) options_jog(app, 1);
        else on_jog(app, 3);
        return;
    }
    if (key == G80_KEY_LEFT) {
        if (app->options_open) options_push_or_lr(app, -1);
        else if (app->view == VIEW_FRONT) select_section(app, app->section_idx - 1);
        else if (app->view == VIEW_READER) move_story(app, -1);
        return;
    }
    if (key == G80_KEY_RIGHT) {
        if (app->options_open) options_push_or_lr(app, 1);
        else if (app->view == VIEW_FRONT) select_section(app, app->section_idx + 1);
        else if (app->view == VIEW_READER) move_story(app, 1);
        return;
    }
    if (key == G80_KEY_PUSH) {
        if (app->options_open) {
            options_push_or_lr(app, 0);
        } else if (app->view == VIEW_FRONT) {
            int sy = (app->feed_scroll && app->section_idx < app->nsec_scroll)
                     ? app->feed_scroll[app->section_idx] : 0;
            for (int i = 0; i < app->nfeed_boxes; i++) {
                if (app->feed_boxes[i].y + app->feed_boxes[i].h > sy + 40) {
                    open_story(app, app->section_idx, app->feed_boxes[i].story_idx);
                    break;
                }
            }
        } else if (app->view == VIEW_READER) {
            int vp_h = H - READER_BAR_H - 3;
            int ry0 = app->reader_scroll_y;
            int ry1 = ry0 + vp_h;
            for (int i = 0; i < app->nvid_rects; i++) {
                if (app->vid_rects[i].y1 > ry0 + 40 && app->vid_rects[i].y0 < ry1 - 40 &&
                    app->vid_rects[i].video[0]) {
                    play_video(app, app->vid_rects[i].video, app->vid_rects[i].title);
                    return;
                }
            }
            if (app->has_next_rect && app->next_rect_y0 < ry1 && app->next_rect_y1 > ry0) {
                move_story(app, 1);
            }
        }
        return;
    }
}

static void on_pointer(g80_app *a, g80_ptr kind, int x, int y, void *ud)
{
    (void)a;
    bs_app *app = ud;
    if (g80_safety_on_pointer(&app->safety, kind, x, y)) return;
    if (kind == G80_PTR_DOWN) {
        app->ptr_down = 1;
        app->dragging = 0;
        app->suppress_tap = 0;
        app->press_x = x;
        app->press_y = y;
        app->last_drag_y = y;
    } else if (kind == G80_PTR_MOVE && app->ptr_down) {
        if (!app->dragging && !app->options_open && abs(y - app->press_y) > DRAG_SLOP) {
            if ((app->view == VIEW_FRONT && app->press_y >= TOP_H) ||
                (app->view == VIEW_READER && app->press_y >= READER_BAR_H)) {
                app->dragging = 1;
                app->suppress_tap = 1;
            }
        }
        if (app->dragging) {
            int dy = app->last_drag_y - y;
            app->last_drag_y = y;
            if (dy != 0) scroll_pixels(app, dy);
        }
    } else if (kind == G80_PTR_UP) {
        if (app->dragging && app->view == VIEW_READER && app->reader_story) {
            bs_store_set_progress(app->store, app->reader_story->id, reader_fraction(app), 1);
        }
        app->ptr_down = 0;
        app->dragging = 0;
    }
}

static void on_tap(g80_app *a, int x, int y, void *ud)
{
    bs_app *app = ud;
    if (g80_safety_on_tap(&app->safety, x, y)) return;
    if (app->suppress_tap) {
        app->suppress_tap = 0;
        return;
    }
    if (app->view == VIEW_VIDEO) {
        if (y >= H - VIDEO_BAR_H && x >= 224 && x <= W - 224) return;
        close_video(app);
        return;
    }
    if (app->options_open) {
        if (x < 780) {
            app->options_open = 0;
            g80_redraw(a);
            return;
        }
        for (int i = 0; i < app->nopt_hitboxes; i++) {
            const bs_hitbox *hb = &app->opt_hitboxes[i];
            if (x >= hb->x && x <= hb->x + hb->w && y >= hb->y && y <= hb->y + hb->h) {
                handle_action(app, hb->act, hb->payload);
                return;
            }
        }
        return;
    }

    for (int i = 0; i < app->nhitboxes; i++) {
        const bs_hitbox *hb = &app->hitboxes[i];
        if (x >= hb->x && x <= hb->x + hb->w && y >= hb->y && y <= hb->y + hb->h) {
            handle_action(app, hb->act, hb->payload);
            return;
        }
    }

    if (app->view == VIEW_FRONT && y >= TOP_H) {
        int sy = (app->feed_scroll && app->section_idx < app->nsec_scroll)
                 ? app->feed_scroll[app->section_idx] : 0;
        int vy = y - TOP_H + sy;
        for (int i = 0; i < app->nfeed_boxes; i++) {
            const bs_feed_box *fb = &app->feed_boxes[i];
            if (x >= fb->x && x <= fb->x + fb->w && vy >= fb->y && vy <= fb->y + fb->h) {
                open_story(app, app->section_idx, fb->story_idx);
                return;
            }
        }
    } else if (app->view == VIEW_READER && y >= READER_BAR_H + 3) {
        int col_w = reader_col_width(app);
        int col_x = (W - col_w) / 2;
        if (x >= col_x && x <= col_x + col_w) {
            int ry = y - (READER_BAR_H + 3) + app->reader_scroll_y;
            for (int i = 0; i < app->nvid_rects; i++) {
                if (ry >= app->vid_rects[i].y0 && ry <= app->vid_rects[i].y1) {
                    if (app->vid_rects[i].video[0]) {
                        play_video(app, app->vid_rects[i].video, app->vid_rects[i].title);
                    }
                    return;
                }
            }
            if (app->has_next_rect && ry >= app->next_rect_y0 && ry <= app->next_rect_y1) {
                move_story(app, 1);
                return;
            }
        }
    }
}

static void on_fg(g80_app *a, void *ud)
{
    bs_app *app = ud;
    int nl = resolve_light(app);
    if (nl != app->light) {
        app->light = nl;
        sync_safety_theme(app);
    }
    g80_redraw(a);
}

static void on_bg(g80_app *a, void *ud)
{
    (void)a;
    bs_app *app = ud;
    if (app->view == VIEW_VIDEO) close_video(app);
    bs_store_save_library(app->store, 0);
}

static void on_quit(g80_app *a, void *ud)
{
    (void)a;
    bs_app *app = ud;
    bs_video_stop_now(app->video);
    bs_store_save_library(app->store, 0);
    free_reader_blocks(app);
    free(app->feed_boxes);
    free(app->feed_scroll);
    free(app->vis_stories);
    bs_video_free(app->video);
    bs_img_cache_free(app->images);
    bs_store_free(app->store);
    if (app->measure_cr) cairo_destroy(app->measure_cr);
    if (app->measure_surf) cairo_surface_destroy(app->measure_surf);
}

int main(int argc, char **argv)
{
    g80_app *a = g80_init(&argc, argv, "broadsheet");
    if (!a) return 1;

    bs_app app;
    memset(&app, 0, sizeof app);
    app.a = a;

    const char *app_dir = getenv("G80_APP_DIR");
    const char *data_env = getenv("G80_DATA_DIR");
    char lib_path[512] = "";
    g80_save_path(a, "library.json", lib_path, sizeof lib_path);

    bs_fonts_init(app_dir);
    app.measure_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 16, 16);
    app.measure_cr = cairo_create(app.measure_surf);
    app.images = bs_img_cache_new(48);
    app.video = bs_video_new();
    app.store = bs_store_open(app_dir, data_env, lib_path, NULL);
    if (!app.store || !app.images || !app.video) {
        g80_log("broadsheet: init failed");
        on_quit(a, &app);
        return 1;
    }
    app.light = resolve_light(&app);
    {
        g80_safety_style sst = broadsheet_safety_style(app.light);
        g80_safety_init(&app.safety, a, "broadsheet", &sst);
    }
    app.nsec_scroll = app.store->nsections > 0 ? app.store->nsections : 1;
    app.feed_scroll = calloc((size_t)app.nsec_scroll, sizeof(int));

    rebuild_feed_boxes(&app);
    update_title(&app);
    g80_timer_add(a, 60000, 60000, 0, on_theme_timer, &app);

    g80_log("broadsheet: ready data=%s sections=%d articles=%d",
            app.store->data_dir, app.store->nsections, app.store->stat_articles);

    g80_callbacks cb = {
        .on_draw = on_draw,
        .on_key = on_key,
        .on_pointer = on_pointer,
        .on_tap = on_tap,
        .on_fg = on_fg,
        .on_bg = on_bg,
        .on_quit = on_quit,
        .on_lang = NULL,
        .on_parked = on_parked,
    };
    return g80_run(a, &cb, &app);
}
