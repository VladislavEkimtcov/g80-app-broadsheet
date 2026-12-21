/* test_broadsheet.c — Host unit, spec-case, JPEG, and real-bundle tests (ASan/UBSan). */
#include "bs_model.h"
#include "bs_json.h"
#include "bs_store.h"
#include "bs_jpeg.h"
#include "bs_text.h"
#include "bs_video.h"
#include "g80app.h"

#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

#define CHECK_STR(got, exp) do { \
    g_checks++; \
    const char *_g = (got), *_e = (exp); \
    if (strcmp(_g, _e) != 0) { \
        fprintf(stderr, "FAIL %s:%d: got '%s', expect '%s'\n", __FILE__, __LINE__, _g, _e); \
        exit(1); \
    } \
} while (0)

static void test_dates(void)
{
    /* Match spec/cases/dates.json */
    int64_t t_iso = bs_parse_date_ms("2026-11-22T14:03:00Z");
    CHECK(t_iso == 1795356180000LL);
    int64_t t_off = bs_parse_date_ms("2026-11-22T14:03:00.123-05:00");
    CHECK(t_off == bs_parse_date_ms("2026-11-22T19:03:00Z"));
    int64_t t_rfc = bs_parse_date_ms("Sun, 22 Nov 2026 14:03:00 GMT");
    CHECK(t_rfc == t_iso);
    CHECK(bs_parse_date_ms("garbage") == 0);
    CHECK(bs_parse_date_ms("") == 0);
    CHECK(bs_parse_date_ms(NULL) == 0);

    char buf[64];
    int64_t now = bs_parse_date_ms("2026-11-23T12:00:00Z");
    bs_format_ago(bs_parse_date_ms("2026-11-23T11:59:30Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "Just now");
    bs_format_ago(bs_parse_date_ms("2026-11-23T11:48:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "12m ago");
    bs_format_ago(bs_parse_date_ms("2026-11-23T09:00:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "3h ago");
    bs_format_ago(bs_parse_date_ms("2026-11-22T06:00:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "Yesterday");
    bs_format_ago(bs_parse_date_ms("2026-11-20T12:00:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "3d ago");
    bs_format_ago(bs_parse_date_ms("2026-09-05T12:00:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "Sep 5");
    bs_format_ago(bs_parse_date_ms("2025-07-18T12:00:00Z"), now, buf, sizeof buf);
    CHECK_STR(buf, "Jul 18, 2025");

    bs_format_reading_time(1000, buf, sizeof buf);
    CHECK_STR(buf, "4 min read");
    bs_format_reading_time(0, buf, sizeof buf);
    CHECK_STR(buf, "1 min read");
}

static void test_sun(void)
{
    /* Match spec/cases/sun.json (EST = -18000s on 2026-11-23 in America/New_York) */
    int est = -5 * 3600;
    struct { const char *iso; int dark; } cases[4] = {
        {"2026-11-23T06:30:00-05:00", 1},
        {"2026-11-23T07:15:00-05:00", 0},
        {"2026-11-23T16:20:00-05:00", 0},
        {"2026-11-23T16:45:00-05:00", 1},
    };
    for (int i = 0; i < 4; i++) {
        int64_t ms = bs_parse_date_ms(cases[i].iso);
        CHECK(bs_sun_is_dark(ms, "America/New_York", 1, est) == cases[i].dark);
    }
}

static void test_layout(void)
{
    CHECK(bs_layout_columns(370) == 1);
    CHECK(bs_layout_columns(539) == 1);
    CHECK(bs_layout_columns(540) == 2);
    CHECK(bs_layout_columns(643) == 2);
    CHECK(bs_layout_columns(859) == 2);
    CHECK(bs_layout_columns(860) == 3);
    CHECK(bs_layout_columns(1074) == 3);

    /* Case 1: 3-col big */
    {
        uint8_t img[7] = {1,1,1,1,1,1,1}, port[7] = {0};
        bs_slot sl[16];
        int n = bs_plan_layout(3, 0, img, port, 7, sl, 16);
        CHECK(n == 7);
        const char *exp[7] = {
            "0:H@r0c0+2/3", "1:B@r0c2+1/3#0/2", "2:B@r0c2+1/3#1/2",
            "3:T@r1c0+1/3", "4:T@r1c1+1/3", "5:T@r1c2+1/3", "6:T@r2c0+1/3"
        };
        for (int i = 0; i < n; i++) {
            char buf[32]; bs_format_slot(&sl[i], buf, sizeof buf);
            CHECK_STR(buf, exp[i]);
        }
    }

    /* Case 2: 3-col dynamic with mixed images */
    {
        uint8_t img[15] = {1,1,0,1,1,1,1,1,0,1,1,1,1,1,1};
        uint8_t port[15] = {0};
        bs_slot sl[16];
        int n = bs_plan_layout(3, 1, img, port, 15, sl, 16);
        CHECK(n == 15);
        const char *exp[15] = {
            "0:H@r0c0+2/3", "1:C@r0c2+1/3#0/2", "2:B@r0c2+1/3#1/2",
            "3:T@r1c0+1/3", "4:T@r1c1+1/3", "5:T@r1c2+1/3",
            "6:C@r2c0+1/3", "7:C@r2c1+1/3", "8:B@r2c2+1/3",
            "9:C@r3c0+1/3", "10:C@r3c1+1/3", "11:C@r3c2+1/3",
            "12:T@r4c0+1/3", "13:T@r4c1+1/3", "14:T@r4c2+1/3"
        };
        for (int i = 0; i < n; i++) {
            char buf[32]; bs_format_slot(&sl[i], buf, sizeof buf);
            CHECK_STR(buf, exp[i]);
        }
    }

    /* Case 3: 3-col dynamic demotes showcase row when a photo is portrait */
    {
        uint8_t img[6] = {1,1,1,1,1,1};
        uint8_t port[6] = {0,0,0,0,1,0};
        bs_slot sl[8];
        int n = bs_plan_layout(3, 1, img, port, 6, sl, 8);
        CHECK(n == 6);
        const char *exp[6] = {
            "0:H@r0c0+2/3", "1:C@r0c2+1/3#0/2", "2:C@r0c2+1/3#1/2",
            "3:C@r1c0+1/3", "4:C@r1c1+1/3", "5:C@r1c2+1/3"
        };
        for (int i = 0; i < n; i++) {
            char buf[32]; bs_format_slot(&sl[i], buf, sizeof buf);
            CHECK_STR(buf, exp[i]);
        }
    }

    /* Case 4: 1-col dynamic */
    {
        uint8_t img[12] = {1,1,1,1,0,1,1,1,1,1,1,1};
        uint8_t port[12] = {0};
        bs_slot sl[16];
        int n = bs_plan_layout(1, 1, img, port, 12, sl, 16);
        CHECK(n == 12);
        const char *exp[12] = {
            "0:H@r0c0+2/2", "1:T@r1c0+1/2", "2:T@r1c1+1/2",
            "3:C@r2c0+2/2", "4:B@r3c0+2/2", "5:C@r4c0+2/2",
            "6:T@r5c0+1/2", "7:T@r5c1+1/2", "8:C@r6c0+2/2",
            "9:C@r7c0+2/2", "10:C@r8c0+2/2", "11:T@r9c0+2/2"
        };
        for (int i = 0; i < n; i++) {
            char buf[32]; bs_format_slot(&sl[i], buf, sizeof buf);
            CHECK_STR(buf, exp[i]);
        }
    }
}

static void test_palette_wcag(void)
{
    bs_rgba c = bs_parse_rgb("#FF8000");
    CHECK(fabs(c.r - 1.0) < 0.01 && fabs(c.g - 128.0 / 255.0) < 0.01 && fabs(c.b - 0.0) < 0.01);

    bs_rgba acc_l = bs_readable_accent("#FFFF00", 1);
    bs_rgba acc_d = bs_readable_accent("#111111", 0);
    CHECK(acc_l.r <= 0.63 && acc_l.g <= 0.63);
    CHECK(acc_d.r >= 0.70 || acc_d.g >= 0.70 || acc_d.b >= 0.70);

    double bright[36];
    double dark[36];
    for (int i = 0; i < 12; i++) {
        bright[i * 3 + 0] = 240; bright[i * 3 + 1] = 240; bright[i * 3 + 2] = 240;
        dark[i * 3 + 0] = 10; dark[i * 3 + 1] = 10; dark[i * 3 + 2] = 10;
    }
    CHECK(bs_wcag_contrast_blocks_needed(bright, 12) == 1);
    CHECK(bs_wcag_contrast_blocks_needed(dark, 12) == 0);

    char sid[32];
    CHECK_STR(bs_safe_id("a/b:c_1-2", sid, sizeof sid), "a_b_c_1-2");
    CHECK_STR(bs_safe_id("", sid, sizeof sid), "item");
}

static void test_json(void)
{
    const char *doc = "{\"ok\":true,\"skip\":[1,{\"x\":[true,null,-3.5e2]},\"hi\"],"
                      "\"uni\":\"\\u00b7 \\uD83D\\uDE00\",\"n\":42}";
    bs_jr jr;
    bs_jr_init(&jr, doc, strlen(doc));
    CHECK(bs_jr_obj_begin(&jr) == 0);
    char k[32];
    int ok = 0; double n = 0; char uni[32] = "";
    int r;
    while ((r = bs_jr_obj_next(&jr, k, sizeof k)) > 0) {
        if (strcmp(k, "ok") == 0) CHECK(bs_jr_bool(&jr, &ok) == 0);
        else if (strcmp(k, "n") == 0) CHECK(bs_jr_num(&jr, &n) == 0);
        else if (strcmp(k, "uni") == 0) CHECK(bs_jr_str(&jr, uni, sizeof uni) == 0);
        else CHECK(bs_jr_skip(&jr) == 0);
    }
    CHECK(r == 0 && ok == 1 && (int)n == 42);
    CHECK_STR(uni, "\xc2\xb7 \xf0\x9f\x98\x80");

    /* Leading / trailing commas rejected */
    const char *bad1 = "{\"a\":1,}";
    bs_jr_init(&jr, bad1, strlen(bad1));
    CHECK(bs_jr_obj_begin(&jr) == 0);
    CHECK(bs_jr_obj_next(&jr, k, sizeof k) == 1);
    CHECK(bs_jr_num(&jr, &n) == 0);
    CHECK(bs_jr_obj_next(&jr, k, sizeof k) == -1);

    const char *bad2 = "[1,]";
    bs_jr_init(&jr, bad2, strlen(bad2));
    CHECK(bs_jr_arr_begin(&jr) == 0);
    CHECK(bs_jr_arr_next(&jr) == 1);
    CHECK(bs_jr_num(&jr, &n) == 0);
    CHECK(bs_jr_arr_next(&jr) == -1);

    /* Large (> 1.2 MB) JSON document test */
    size_t big_cap = 1500000;
    char *big = malloc(big_cap);
    CHECK(big != NULL);
    size_t pos = 0;
    pos += (size_t)snprintf(big + pos, big_cap - pos, "{\"arr\":[");
    int count = 0;
    while (pos + 64 < big_cap) {
        pos += (size_t)snprintf(big + pos, big_cap - pos, "%s{\"id\":%d,\"s\":\"hello\"}",
                                count ? "," : "", count);
        count++;
    }
    pos += (size_t)snprintf(big + pos, big_cap - pos, "]}");
    CHECK(pos > 1048576);
    bs_jr_init(&jr, big, pos);
    CHECK(bs_jr_obj_begin(&jr) == 0);
    CHECK(bs_jr_obj_next(&jr, k, sizeof k) == 1);
    CHECK(bs_jr_arr_begin(&jr) == 0);
    int seen = 0;
    while (bs_jr_arr_next(&jr) > 0) {
        CHECK(bs_jr_skip(&jr) == 0);
        seen++;
    }
    CHECK(seen == count);
    CHECK(bs_jr_obj_next(&jr, k, sizeof k) == 0);
    free(big);
}

static void test_video_cmd(void)
{
    char *argv[48];
    char buf[1024];
    int argc = bs_video_build_cmd("mix", "/navi/v.mp4", 12345, 1280, 563, 1, argv, 48, buf, sizeof buf);
    CHECK(argc > 10);
    int has_mix = 0, has_wid = 0, has_alsa = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "MixVideoDecoderH264") == 0) has_mix = 1;
        if (strcmp(argv[i], "WID=12345") == 0) has_wid = 1;
        if (strcmp(argv[i], "alsasink") == 0) has_alsa = 1;
    }
    CHECK(has_mix && has_wid && has_alsa);

    argc = bs_video_build_cmd("x", "/navi/v.mp4", 0, 1280, 563, 0, argv, 48, buf, sizeof buf);
    CHECK(argc > 8);
    int has_ff = 0, has_x = 0; has_alsa = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "ffdec_h264") == 0) has_ff = 1;
        if (strcmp(argv[i], "ximagesink") == 0) has_x = 1;
        if (strcmp(argv[i], "alsasink") == 0) has_alsa = 1;
    }
    CHECK(has_ff && has_x && !has_alsa);
}

/* Fill the stack below the caller with junk, so a callee's uninitialised stack buffer is not zero by luck. */
static void __attribute__((noinline)) dirty_stack(void)
{
    volatile char junk[16384];
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (char)(0x40 + (i % 31));
}

/* library.json keeps the story ids: sb_quote once passed an uninitialised buffer to g80j_quote, which appends
 * at the buffer's first NUL, so the ids came out as stack junk (CI, 2026-12-21; luckily zero on the Mac). */
static void test_library_save(void)
{
    char libp[600];
    snprintf(libp, sizeof libp, "/tmp/bs_lib_test_%d.json", (int)getpid());
    unlink(libp);
    bs_store *st = bs_store_open(NULL, NULL, libp, "/nonexistent-broadsheet-data");
    CHECK(st != NULL);
    bs_store_mark_read(st, "s1", 1, 0);
    bs_store_set_progress(st, "s1", 0.25, 0);
    st->has_last_story = 1;
    st->last_section = 0;
    snprintf(st->last_story_id, sizeof st->last_story_id, "s1");
    dirty_stack();
    CHECK(bs_store_save_library(st, 1) == 0);
    bs_store_free(st);

    char buf[4096] = "";
    FILE *f = fopen(libp, "rb");
    CHECK(f != NULL);
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    CHECK(strstr(buf, "\"read\": [\"s1\"]") != NULL);
    CHECK(strstr(buf, "\"s1\": 0.2500") != NULL);
    CHECK(strstr(buf, "\"id\": \"s1\"") != NULL);

    st = bs_store_open(NULL, NULL, libp, "/nonexistent-broadsheet-data");   /* and it reads back */
    CHECK(st != NULL && bs_store_is_read(st, "s1") && bs_store_get_progress(st, "s1") == 0.25);
    bs_store_free(st);
    unlink(libp);
}

static void test_real_bundle_if_present(void)
{
    const char *real_dir = getenv("BS_REAL_BUNDLE");
    if (!real_dir || !*real_dir) return;
    struct stat sb;
    if (stat(real_dir, &sb) != 0 || !S_ISDIR(sb.st_mode)) return;

    char libp[600];
    snprintf(libp, sizeof libp, "/tmp/bs_real_lib_%d.json", (int)getpid());
    unlink(libp);

    bs_store *st = bs_store_open(NULL, NULL, libp, real_dir);
    CHECK(st != NULL && st->data_found == 1);
    CHECK(st->nsections > 0);
    CHECK(st->sections[0].nstories > 0);

    const bs_article *art = bs_store_get_article(st, st->sections[0].stories[0].id);
    CHECK(art != NULL);

    /* Decode up to 100 real JPEGs from the bundle and test image cache + WCAG */
    bs_img_cache *cache = bs_img_cache_new(16);
    CHECK(cache != NULL);
    char img_dir[600];
    snprintf(img_dir, sizeof img_dir, "%s/images", real_dir);
    DIR *d = opendir(img_dir);
    int decoded = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && decoded < 100) {
            size_t nl = strlen(de->d_name);
            if (nl < 5 || strcmp(de->d_name + nl - 4, ".jpg") != 0) continue;
            char p[700];
            snprintf(p, sizeof p, "%s/%s", img_dir, de->d_name);
            uint32_t *px = NULL;
            int w = 0, h = 0;
            CHECK(bs_decode_image_file(p, &px, &w, &h) == 0);
            CHECK(px != NULL && w > 0 && h > 0);
            free(px);
            if (decoded < 10) {
                cairo_surface_t *s = bs_img_get_cropped(cache, p, 320, 180, 1);
                CHECK(s != NULL);
                (void)bs_img_needs_hero_blocks(cache, p, 320, 180);
            }
            decoded++;
        }
        closedir(d);
    }
    CHECK(decoded > 0);
    printf("  real bundle: %d sections, %d articles, %d JPEGs decoded OK\n",
           st->nsections, st->stat_articles, decoded);
    bs_img_cache_free(cache);
    bs_store_free(st);
    unlink(libp);
}

int main(void)
{
    test_dates();
    test_sun();
    test_layout();
    test_palette_wcag();
    test_json();
    test_video_cmd();
    test_library_save();
    test_real_bundle_if_present();
    printf("test_broadsheet: %d checks passed\n", g_checks);
    return 0;
}
