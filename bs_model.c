/* bs_model.c — Broadsheet pure model (dates, USNO sun, FeedLayout, palette, contrast). */
#include "bs_model.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

const double BS_READER_SIZES[BS_NUM_READER_SIZES] = {
    14.0, 15.5, 17.0, 18.5, 21.0, 24.0, 27.5, 31.0, 35.0, 40.0
};

static bs_rgba rgb_hex(uint32_t c)
{
    bs_rgba r;
    r.r = ((c >> 16) & 0xff) / 255.0;
    r.g = ((c >> 8) & 0xff) / 255.0;
    r.b = (c & 0xff) / 255.0;
    r.a = 1.0;
    return r;
}

static bs_palette g_palettes[2];
static int g_pal_init = 0;

static void init_palettes(void)
{
    if (g_pal_init) return;
    /* Light */
    g_palettes[1].paper = rgb_hex(0xF5F0E6);
    g_palettes[1].surface = rgb_hex(0xE9E2D4);
    g_palettes[1].surface_hi = rgb_hex(0xDCD3C1);
    g_palettes[1].ink = rgb_hex(0x1B1814);
    g_palettes[1].body = rgb_hex(0x2B2722);
    g_palettes[1].muted = rgb_hex(0x5B544A);
    g_palettes[1].faint = rgb_hex(0x80786C);
    g_palettes[1].rule = (bs_rgba){0.0, 0.0, 0.0, 0.16};
    g_palettes[1].rail = rgb_hex(0xEAE3D5);
    g_palettes[1].accent = rgb_hex(0xC4262C);
    g_palettes[1].scrim = (bs_rgba){0.0, 0.0, 0.0, 1.0};
    /* Dark */
    g_palettes[0].paper = rgb_hex(0x11100E);
    g_palettes[0].surface = rgb_hex(0x1D1B18);
    g_palettes[0].surface_hi = rgb_hex(0x2B2824);
    g_palettes[0].ink = rgb_hex(0xF4EFE6);
    g_palettes[0].body = rgb_hex(0xE4DED3);
    g_palettes[0].muted = rgb_hex(0xB1AA9E);
    g_palettes[0].faint = rgb_hex(0x7F786E);
    g_palettes[0].rule = (bs_rgba){1.0, 1.0, 1.0, 0.14};
    g_palettes[0].rail = rgb_hex(0x161512);
    g_palettes[0].accent = rgb_hex(0xE5484D);
    g_palettes[0].scrim = (bs_rgba){0.0, 0.0, 0.0, 1.0};
    g_pal_init = 1;
}

const bs_palette *bs_get_palette(int light)
{
    init_palettes();
    return &g_palettes[light ? 1 : 0];
}

int64_t bs_epoch_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)(tv.tv_usec / 1000);
}

/* ---------------------------------------------------------------- Dates */

static const char *const MONTHS_LOWER[12] = {
    "jan", "feb", "mar", "apr", "may", "jun",
    "jul", "aug", "sep", "oct", "nov", "dec"
};
static const char *const MONTH_NAMES[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

static int zone_offset(const char *z)
{
    if (!z) return 0;
    while (*z && isspace((unsigned char)*z)) z++;
    if (!*z) return 0;
    if (z[0] == '+' || z[0] == '-') {
        char digits[8];
        int nd = 0;
        for (int i = 1; z[i] && nd < 6; i++) {
            if (z[i] == ':') continue;
            if (!isdigit((unsigned char)z[i])) break;
            digits[nd++] = z[i];
        }
        digits[nd] = 0;
        if (nd < 2) return 0;
        int hh = (digits[0] - '0') * 10 + (digits[1] - '0');
        int mm = (nd >= 4) ? ((digits[2] - '0') * 10 + (digits[3] - '0')) : 0;
        int m = hh * 60 + mm;
        return z[0] == '-' ? -m : m;
    }
    static const struct { const char *name; int min; } zones[] = {
        {"EST", -300}, {"EDT", -240}, {"CST", -360}, {"CDT", -300},
        {"MST", -420}, {"MDT", -360}, {"PST", -480}, {"PDT", -420},
        {"BST", 60},   {"CET", 60},   {"CEST", 120},
    };
    char up[16];
    int n = 0;
    while (z[n] && !isspace((unsigned char)z[n]) && n < 15) {
        up[n] = (char)toupper((unsigned char)z[n]);
        n++;
    }
    up[n] = 0;
    for (size_t i = 0; i < sizeof(zones) / sizeof(zones[0]); i++) {
        if (strcmp(up, zones[i].name) == 0) return zones[i].min;
    }
    return 0;
}

static int64_t days_since_epoch(int y, int m, int d)
{
    if (m <= 2) y -= 1;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = (int64_t)y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int64_t utc_ms(int y, int mo, int d, int h, int mi, int sec, int offset_min)
{
    int64_t days = days_since_epoch(y, mo, d);
    return (days * 86400LL + (int64_t)h * 3600LL + (int64_t)mi * 60LL +
            (int64_t)sec - (int64_t)offset_min * 60LL) * 1000LL;
}

static int parse_ndigits(const char *s, int n, int *out)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) return -1;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return 0;
}

int64_t bs_parse_date_ms(const char *s)
{
    if (!s) return 0;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    if (len == 0) return 0;

    /* ISO 8601 */
    if (isdigit((unsigned char)s[0]) && len >= 10 && s[4] == '-' && s[7] == '-') {
        int y, mo, d, h = 0, mi = 0, sec = 0;
        if (parse_ndigits(s, 4, &y) < 0 || parse_ndigits(s + 5, 2, &mo) < 0 ||
            parse_ndigits(s + 8, 2, &d) < 0) return 0;
        if (mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
        size_t i = 10;
        if (len > 15 && (s[10] == 'T' || s[10] == ' ')) {
            if (s[13] != ':' || parse_ndigits(s + 11, 2, &h) < 0 ||
                parse_ndigits(s + 14, 2, &mi) < 0) return 0;
            i = 16;
            if (len > 18 && s[16] == ':') {
                if (parse_ndigits(s + 17, 2, &sec) < 0) return 0;
                i = 19;
            }
            while (i < len && (s[i] == '.' || isdigit((unsigned char)s[i]))) i++;
        }
        int off = (i < len) ? zone_offset(s + i) : 0;
        return utc_ms(y, mo, d, h, mi, sec, off);
    }

    /* RFC 822 */
    const char *comma = memchr(s, ',', len);
    const char *p = comma ? comma + 1 : s;
    size_t plen = (size_t)(s + len - p);
    char copy[128];
    if (plen >= sizeof copy) plen = sizeof copy - 1;
    memcpy(copy, p, plen);
    copy[plen] = 0;

    char *toks[8];
    int nt = 0;
    char *save = NULL;
    for (char *t = strtok_r(copy, " \t\r\n", &save); t && nt < 8; t = strtok_r(NULL, " \t\r\n", &save))
        toks[nt++] = t;
    if (nt < 4) return 0;

    char *end;
    long d = strtol(toks[0], &end, 10);
    if (*end || d < 1 || d > 31) return 0;

    char ml[16];
    size_t mln = strlen(toks[1]);
    if (mln >= sizeof ml) mln = sizeof ml - 1;
    for (size_t i = 0; i < mln; i++) ml[i] = (char)tolower((unsigned char)toks[1][i]);
    ml[mln] = 0;
    int mo = -1;
    for (int idx = 0; idx < 12; idx++) {
        if (strncmp(ml, MONTHS_LOWER[idx], 3) == 0) { mo = idx + 1; break; }
    }
    if (mo < 1) return 0;

    long y = strtol(toks[2], &end, 10);
    if (*end) return 0;
    if (y < 100) y += 2000;

    int h = 0, mi = 0, sec = 0;
    char *hms_save = NULL;
    char *sh = strtok_r(toks[3], ":", &hms_save);
    char *sm = strtok_r(NULL, ":", &hms_save);
    char *ss = strtok_r(NULL, ":", &hms_save);
    if (!sh) return 0;
    h = (int)strtol(sh, &end, 10);
    if (*end) return 0;
    if (sm) { mi = (int)strtol(sm, &end, 10); if (*end) return 0; }
    if (ss) { sec = (int)strtol(ss, &end, 10); if (*end) return 0; }

    int off = (nt > 4) ? zone_offset(toks[4]) : 0;
    return utc_ms((int)y, mo, (int)d, h, mi, sec, off);
}

void bs_format_ago(int64_t when_ms, int64_t now_ms, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (when_ms <= 0) { out[0] = 0; return; }
    int64_t diff = now_ms - when_ms;
    int64_t m = diff >= 0 ? (diff / 60000LL) : -((-diff + 59999LL) / 60000LL);
    if (m < 2) { snprintf(out, cap, "Just now"); return; }
    if (m < 60) { snprintf(out, cap, "%lldm ago", (long long)m); return; }
    int64_t h = m / 60;
    if (h < 24) { snprintf(out, cap, "%lldh ago", (long long)h); return; }
    int64_t d = h / 24;
    if (d == 1) { snprintf(out, cap, "Yesterday"); return; }
    if (d < 7) { snprintf(out, cap, "%lldd ago", (long long)d); return; }

    time_t t_now_sec = (time_t)(now_ms / 1000LL);
    time_t t_when_sec = (time_t)(when_ms / 1000LL);
    struct tm tm_now, tm_when;
    localtime_r(&t_now_sec, &tm_now);
    localtime_r(&t_when_sec, &tm_when);
    int mon = tm_when.tm_mon;
    if (mon < 0) mon = 0;
    if (mon > 11) mon = 11;
    if (tm_when.tm_year == tm_now.tm_year) {
        snprintf(out, cap, "%s %d", MONTH_NAMES[mon], tm_when.tm_mday);
    } else {
        snprintf(out, cap, "%s %d, %d", MONTH_NAMES[mon], tm_when.tm_mday, tm_when.tm_year + 1900);
    }
}

void bs_format_reading_time(int words, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    long mins = lround((double)words / 230.0);
    if (mins < 1) mins = 1;
    snprintf(out, cap, "%ld min read", mins);
}

/* ---------------------------------------------------------------- USNO Sun */

static const struct { const char *tz; double lat, lon; } SUN_PLACES[] = {
    {"America/New_York", 40.7, -74.0},     {"America/Detroit", 42.3, -83.0},
    {"America/Toronto", 43.7, -79.4},      {"America/Chicago", 41.9, -87.6},
    {"America/Winnipeg", 49.9, -97.1},     {"America/Denver", 39.7, -105.0},
    {"America/Edmonton", 53.5, -113.5},    {"America/Phoenix", 33.4, -112.1},
    {"America/Los_Angeles", 34.1, -118.2}, {"America/Vancouver", 49.3, -123.1},
    {"America/Anchorage", 61.2, -149.9},   {"Pacific/Honolulu", 21.3, -157.9},
    {"America/Halifax", 44.6, -63.6},      {"America/St_Johns", 47.6, -52.7},
    {"Europe/London", 51.5, -0.1},         {"Europe/Dublin", 53.3, -6.3},
    {"Europe/Paris", 48.9, 2.4},           {"Europe/Berlin", 52.5, 13.4},
    {"Europe/Oslo", 59.9, 10.8},           {"Europe/Moscow", 55.8, 37.6},
    {"Asia/Tokyo", 35.7, 139.7},           {"Asia/Seoul", 37.6, 127.0},
    {"Australia/Sydney", -33.9, 151.2},
};

static double pos_fmod(double x, double m)
{
    double r = fmod(x, m);
    if (r < 0.0) r += m;
    return r;
}

static void sun_place(const char *tz_name, double offset_hours, double *lat, double *lon)
{
    if (tz_name && *tz_name) {
        for (size_t i = 0; i < sizeof(SUN_PLACES) / sizeof(SUN_PLACES[0]); i++) {
            if (strcmp(tz_name, SUN_PLACES[i].tz) == 0) {
                *lat = SUN_PLACES[i].lat;
                *lon = SUN_PLACES[i].lon;
                return;
            }
        }
    }
    *lat = 40.0;
    *lon = offset_hours * 15.0;
}

static double sun_hour_utc(int day_of_year, double lat, double lon, int rising)
{
    double deg2rad = M_PI / 180.0;
    double rad2deg = 180.0 / M_PI;
    double lng_hour = lon / 15.0;
    double t = day_of_year + ((rising ? 6.0 : 18.0) - lng_hour) / 24.0;
    double m = 0.9856 * t - 3.289;
    double l = pos_fmod(m + 1.916 * sin(m * deg2rad) + 0.020 * sin(2.0 * m * deg2rad) + 282.634, 360.0);
    double ra = pos_fmod(atan(0.91764 * tan(l * deg2rad)) * rad2deg, 360.0);
    double l_quad = floor(l / 90.0) * 90.0;
    double ra_quad = floor(ra / 90.0) * 90.0;
    ra = (ra + (l_quad - ra_quad)) / 15.0;
    double sin_dec = 0.39782 * sin(l * deg2rad);
    double cos_dec = cos(asin(sin_dec));
    double cos_h = (cos(90.833 * deg2rad) - sin_dec * sin(lat * deg2rad)) /
                   (cos_dec * cos(lat * deg2rad));
    if (cos_h > 1.0 || cos_h < -1.0) return NAN;
    double h = rising ? (360.0 - acos(cos_h) * rad2deg) : (acos(cos_h) * rad2deg);
    h /= 15.0;
    return pos_fmod(h + ra - 0.06571 * t - 6.622 - lng_hour, 24.0);
}

static double near_noon(double hr, double utc_mid_ms, double local_noon_ms)
{
    if (isnan(hr)) return NAN;
    double cand = utc_mid_ms + hr * 3600000.0;
    while (cand - local_noon_ms > 43200000.0) cand -= 86400000.0;
    while (local_noon_ms - cand > 43200000.0) cand += 86400000.0;
    return cand;
}

static int resolve_utc_offset(int64_t now_ms, int has_offset, int utc_offset_sec)
{
    if (has_offset) return utc_offset_sec;
    time_t sec = (time_t)(now_ms / 1000LL);
    struct tm lt;
    localtime_r(&sec, &lt);
    return (int)lt.tm_gmtoff;
}

void bs_sun_times_ms(int64_t now_ms, const char *tz_name, int has_offset, int utc_offset_sec,
                     double *out_rise_ms, double *out_set_ms)
{
    int off_sec = resolve_utc_offset(now_ms, has_offset, utc_offset_sec);
    time_t local_sec = (time_t)(now_ms / 1000LL + off_sec);
    struct tm lt;
    gmtime_r(&local_sec, &lt);
    int doy = lt.tm_yday + 1; /* Python tm_yday is 1-based; C is 0-based */
    double lat = 40.0, lon = 0.0;
    sun_place(tz_name, off_sec / 3600.0, &lat, &lon);

    int64_t day_ms = days_since_epoch(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday) * 86400LL * 1000LL;
    double local_noon_ms = (double)(day_ms + 12LL * 3600LL * 1000LL - (int64_t)off_sec * 1000LL);
    double utc_mid_ms = (double)day_ms;

    double hr_rise = sun_hour_utc(doy, lat, lon, 1);
    double hr_set = sun_hour_utc(doy, lat, lon, 0);
    if (out_rise_ms) *out_rise_ms = near_noon(hr_rise, utc_mid_ms, local_noon_ms);
    if (out_set_ms) *out_set_ms = near_noon(hr_set, utc_mid_ms, local_noon_ms);
}

int bs_sun_is_dark(int64_t now_ms, const char *tz_name, int has_offset, int utc_offset_sec)
{
    int off_sec = resolve_utc_offset(now_ms, has_offset, utc_offset_sec);
    double rise = NAN, sset = NAN;
    bs_sun_times_ms(now_ms, tz_name, 1, off_sec, &rise, &sset);
    if (isnan(rise) || isnan(sset)) {
        time_t local_sec = (time_t)(now_ms / 1000LL + off_sec);
        struct tm lt;
        gmtime_r(&local_sec, &lt);
        double lat = 40.0, lon = 0.0;
        sun_place(tz_name, off_sec / 3600.0, &lat, &lon);
        int mon = lt.tm_mon + 1;
        int winter_north = (mon == 11 || mon == 12 || mon == 1 || mon == 2);
        return (lat >= 0.0) == winter_north;
    }
    return ((double)now_ms < rise || (double)now_ms >= sset) ? 1 : 0;
}

/* ---------------------------------------------------------------- FeedLayout */

int bs_layout_columns(int content_width)
{
    if (content_width >= 860) return 3;
    if (content_width >= 540) return 2;
    return 1;
}

static int has_img_at(const uint8_t *has_image, int n, int i)
{
    return has_image != NULL && i >= 0 && i < n && has_image[i] != 0;
}

static int is_port_at(const uint8_t *has_image, const uint8_t *portrait, int n, int i)
{
    return has_img_at(has_image, n, i) && portrait != NULL && i >= 0 && i < n && portrait[i] != 0;
}

static void push_slot(bs_slot *out, int cap, int *cnt,
                      int story, bs_slot_kind kind, int row, int col, int span,
                      int grid_cols, int stack_index, int stack_count)
{
    if (*cnt >= cap) return;
    out[*cnt] = (bs_slot){story, kind, row, col, span, grid_cols, stack_index, stack_count};
    (*cnt)++;
}

int bs_plan_layout(int cols, int dynamic, const uint8_t *has_image, const uint8_t *portrait,
                   int n, bs_slot *out, int cap)
{
    if (n <= 0 || !out || cap <= 0) return 0;
    int cnt = 0;
    int c = (cols <= 1) ? 1 : ((cols == 2) ? 2 : 3);
    int g = (c == 3) ? 3 : 2;

    if (!dynamic) {
        int row = 0, start = 0;
        if (n >= 3) {
            if (c == 3) {
                push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 3, 0, 1);
                push_slot(out, cap, &cnt, 1, BS_SLOT_BRIEF, 0, 2, 1, 3, 0, 2);
                push_slot(out, cap, &cnt, 2, BS_SLOT_BRIEF, 0, 2, 1, 3, 1, 2);
                row = 1;
            } else if (c == 2) {
                push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 2, 0, 1);
                push_slot(out, cap, &cnt, 1, BS_SLOT_BRIEF, 1, 0, 1, 2, 0, 1);
                push_slot(out, cap, &cnt, 2, BS_SLOT_BRIEF, 1, 1, 1, 2, 0, 1);
                row = 2;
            } else {
                push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 2, 0, 1);
                push_slot(out, cap, &cnt, 1, BS_SLOT_BRIEF, 1, 0, 2, 2, 0, 1);
                push_slot(out, cap, &cnt, 2, BS_SLOT_BRIEF, 2, 0, 2, 2, 0, 1);
                row = 3;
            }
            start = 3;
        }
        if (c == 1) {
            for (int i = start; i < n; i++) {
                push_slot(out, cap, &cnt, i, BS_SLOT_TILE, row, 0, 2, 2, 0, 1);
                row++;
            }
        } else {
            for (int i = start; i < n; i += c) {
                int rem = (n - i < c) ? (n - i) : c;
                for (int k = 0; k < rem; k++) {
                    push_slot(out, cap, &cnt, i + k, BS_SLOT_TILE, row, k, 1, g, 0, 1);
                }
                row++;
            }
        }
        return cnt;
    }

    /* Dynamic layout */
    if (n == 1) {
        push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, g, g, 0, 1);
        return cnt;
    }
    if (n == 2) {
        push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, g, g, 0, 1);
        bs_slot_kind k1 = has_img_at(has_image, n, 1) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF;
        push_slot(out, cap, &cnt, 1, k1, 1, 0, g, g, 0, 1);
        return cnt;
    }

    int row = 0, compact_run = 0;
    if (c == 3) {
        push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 3, 0, 1);
        push_slot(out, cap, &cnt, 1, has_img_at(has_image, n, 1) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                  0, 2, 1, 3, 0, 2);
        push_slot(out, cap, &cnt, 2, has_img_at(has_image, n, 2) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                  0, 2, 1, 3, 1, 2);
        row = 1;
    } else if (c == 2) {
        push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 2, 0, 1);
        push_slot(out, cap, &cnt, 1, has_img_at(has_image, n, 1) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                  1, 0, 1, 2, 0, 1);
        push_slot(out, cap, &cnt, 2, has_img_at(has_image, n, 2) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                  1, 1, 1, 2, 0, 1);
        row = 2;
    } else {
        push_slot(out, cap, &cnt, 0, BS_SLOT_HERO, 0, 0, 2, 2, 0, 1);
        if (has_img_at(has_image, n, 1) && has_img_at(has_image, n, 2)) {
            push_slot(out, cap, &cnt, 1, BS_SLOT_TILE, 1, 0, 1, 2, 0, 1);
            push_slot(out, cap, &cnt, 2, BS_SLOT_TILE, 1, 1, 1, 2, 0, 1);
            row = 2;
        } else {
            push_slot(out, cap, &cnt, 1, has_img_at(has_image, n, 1) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                      1, 0, 2, 2, 0, 1);
            push_slot(out, cap, &cnt, 2, has_img_at(has_image, n, 2) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                      2, 0, 2, 2, 0, 1);
            row = 3;
            compact_run = 2;
        }
    }

    if (c == 1) {
        int i = 3;
        while (i < n) {
            if (compact_run >= 3) {
                if (i + 1 < n && has_img_at(has_image, n, i) && has_img_at(has_image, n, i + 1)) {
                    push_slot(out, cap, &cnt, i, BS_SLOT_TILE, row, 0, 1, 2, 0, 1);
                    push_slot(out, cap, &cnt, i + 1, BS_SLOT_TILE, row, 1, 1, 2, 0, 1);
                    row++;
                    i += 2;
                    compact_run = 0;
                    continue;
                }
                if (has_img_at(has_image, n, i) && !is_port_at(has_image, portrait, n, i)) {
                    push_slot(out, cap, &cnt, i, BS_SLOT_TILE, row, 0, 2, 2, 0, 1);
                    row++;
                    i++;
                    compact_run = 0;
                    continue;
                }
            }
            push_slot(out, cap, &cnt, i, has_img_at(has_image, n, i) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF,
                      row, 0, 2, 2, 0, 1);
            row++;
            i++;
            compact_run++;
        }
        return cnt;
    }

    int body_row = 0;
    int i = 3;
    while (i < n) {
        int rem = (n - i < c) ? (n - i) : c;
        int showcase = (body_row % 3 == 0);
        if (showcase) {
            for (int k = 0; k < rem; k++) {
                if (!has_img_at(has_image, n, i + k) || is_port_at(has_image, portrait, n, i + k)) {
                    showcase = 0;
                    break;
                }
            }
        }
        for (int k = 0; k < rem; k++) {
            bs_slot_kind kind = showcase ? BS_SLOT_TILE :
                                (has_img_at(has_image, n, i + k) ? BS_SLOT_COMPACT : BS_SLOT_BRIEF);
            push_slot(out, cap, &cnt, i + k, kind, row, k, 1, g, 0, 1);
        }
        i += rem;
        row++;
        body_row++;
    }
    return cnt;
}

void bs_format_slot(const bs_slot *sl, char *out, size_t cap)
{
    static const char ch[] = {'H', 'T', 'B', 'C'};
    char kc = (sl->kind >= 0 && sl->kind <= 3) ? ch[sl->kind] : '?';
    if (sl->stack_count > 1) {
        snprintf(out, cap, "%d:%c@r%dc%d+%d/%d#%d/%d",
                 sl->story, kc, sl->row, sl->col, sl->span, sl->grid_cols,
                 sl->stack_index, sl->stack_count);
    } else {
        snprintf(out, cap, "%d:%c@r%dc%d+%d/%d",
                 sl->story, kc, sl->row, sl->col, sl->span, sl->grid_cols);
    }
}

/* ---------------------------------------------------------------- Palette & Contrast */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bs_rgba bs_parse_rgb(const char *hex_str)
{
    if (!hex_str) return (bs_rgba){0.5, 0.5, 0.5, 1.0};
    while (*hex_str && isspace((unsigned char)*hex_str)) hex_str++;
    if (*hex_str == '#') hex_str++;
    size_t n = strlen(hex_str);
    while (n > 0 && isspace((unsigned char)hex_str[n - 1])) n--;
    if (n == 8) { hex_str += 2; n = 6; }
    if (n != 6) return (bs_rgba){0.5, 0.5, 0.5, 1.0};
    int vals[6];
    for (int i = 0; i < 6; i++) {
        vals[i] = hex_val(hex_str[i]);
        if (vals[i] < 0) return (bs_rgba){0.5, 0.5, 0.5, 1.0};
    }
    return (bs_rgba){
        ((vals[0] << 4) | vals[1]) / 255.0,
        ((vals[2] << 4) | vals[3]) / 255.0,
        ((vals[4] << 4) | vals[5]) / 255.0,
        1.0
    };
}

static void rgb_to_hsv(double r, double g, double b, double *h, double *s, double *v)
{
    double maxc = r > g ? (r > b ? r : b) : (g > b ? g : b);
    double minc = r < g ? (r < b ? r : b) : (g < b ? g : b);
    *v = maxc;
    if (minc == maxc) { *h = 0.0; *s = 0.0; return; }
    double d = maxc - minc;
    *s = d / maxc;
    double rc = (maxc - r) / d;
    double gc = (maxc - g) / d;
    double bc = (maxc - b) / d;
    if (r == maxc) *h = bc - gc;
    else if (g == maxc) *h = 2.0 + rc - bc;
    else *h = 4.0 + gc - rc;
    *h = pos_fmod(*h / 6.0, 1.0);
}

static bs_rgba hsv_to_rgb(double h, double s, double v)
{
    if (s == 0.0) return (bs_rgba){v, v, v, 1.0};
    int i = (int)(h * 6.0);
    double f = (h * 6.0) - i;
    double p = v * (1.0 - s);
    double q = v * (1.0 - s * f);
    double t = v * (1.0 - s * (1.0 - f));
    i %= 6;
    if (i == 0) return (bs_rgba){v, t, p, 1.0};
    if (i == 1) return (bs_rgba){q, v, p, 1.0};
    if (i == 2) return (bs_rgba){p, v, t, 1.0};
    if (i == 3) return (bs_rgba){p, q, v, 1.0};
    if (i == 4) return (bs_rgba){t, p, v, 1.0};
    return (bs_rgba){v, p, q, 1.0};
}

bs_rgba bs_readable_accent(const char *hex_str, int light)
{
    if (!hex_str || !*hex_str) {
        return rgb_hex(light ? 0xC4262C : 0xE5484D);
    }
    bs_rgba c = bs_parse_rgb(hex_str);
    double h = 0, s = 0, v = 0;
    rgb_to_hsv(c.r, c.g, c.b, &h, &s, &v);
    if (light) {
        if (v > 0.62) v = 0.62;
        if (s < 0.35 && v > 0.45) v = 0.45;
    } else {
        if (v < 0.75) v = 0.75 + v * 0.25;
        if (s > 0.75) s = 0.75;
    }
    return hsv_to_rgb(h, s, v);
}

static double srgb_lin(double v)
{
    v /= 255.0;
    return (v <= 0.04045) ? (v / 12.92) : pow((v + 0.055) / 1.055, 2.4);
}

int bs_wcag_contrast_blocks_needed(const double *rgb_triples, int count)
{
    if (!rgb_triples || count <= 0) return 0;
    double text_lum = 0.2126 * srgb_lin(0xF4) + 0.7152 * srgb_lin(0xEF) + 0.0722 * srgb_lin(0xE6);
    int bad = 0;
    for (int i = 0; i < count; i++) {
        double lum = 0.2126 * srgb_lin(rgb_triples[i * 3 + 0]) +
                     0.7152 * srgb_lin(rgb_triples[i * 3 + 1]) +
                     0.0722 * srgb_lin(rgb_triples[i * 3 + 2]);
        if ((text_lum + 0.05) / (lum + 0.05) < 4.5) bad++;
    }
    return (bad * 12 > count) ? 1 : 0;
}

char *bs_safe_id(const char *s, char *out, size_t cap)
{
    if (!out || cap == 0) return out;
    if (!s || !*s) {
        snprintf(out, cap, "item");
        return out;
    }
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < cap;) {
        /* Advance by UTF-8 codepoint so multi-byte chars become one '_' like Python u_text() */
        size_t n = 1;
        if (*p >= 0xF0) n = 4;
        else if (*p >= 0xE0) n = 3;
        else if (*p >= 0xC0) n = 2;
        for (size_t i = 1; i < n; i++) {
            if ((p[i] & 0xC0) != 0x80) { n = 1; break; }
        }
        if (n == 1 && (isalnum(*p) || *p == '-' || *p == '_')) {
            out[o++] = (char)*p;
        } else {
            out[o++] = '_';
        }
        p += n;
    }
    out[o] = 0;
    if (o == 0) snprintf(out, cap, "item");
    return out;
}
