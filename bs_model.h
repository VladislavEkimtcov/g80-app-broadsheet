/* bs_model.h — Broadsheet pure model: dates, USNO sunrise/sunset, FeedLayout, palette, WCAG contrast. */
#ifndef BS_MODEL_H
#define BS_MODEL_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    double r, g, b, a;
} bs_rgba;

typedef enum {
    BS_SLOT_HERO = 0,
    BS_SLOT_TILE = 1,
    BS_SLOT_BRIEF = 2,
    BS_SLOT_COMPACT = 3
} bs_slot_kind;

typedef struct {
    int story;
    bs_slot_kind kind;
    int row;
    int col;
    int span;
    int grid_cols;
    int stack_index;
    int stack_count;
} bs_slot;

typedef struct {
    bs_rgba paper;
    bs_rgba surface;
    bs_rgba surface_hi;
    bs_rgba ink;
    bs_rgba body;
    bs_rgba muted;
    bs_rgba faint;
    bs_rgba rule;
    bs_rgba rail;
    bs_rgba accent;
    bs_rgba scrim;
} bs_palette;

#define BS_NUM_READER_SIZES 10
#define BS_DEFAULT_SIZE_STEP 4
extern const double BS_READER_SIZES[BS_NUM_READER_SIZES];

/* Return palette for light (non-zero) or dark (0) mode. */
const bs_palette *bs_get_palette(int light);

/* Parse RFC 822 or ISO 8601 date string to epoch milliseconds; 0 on failure. */
int64_t bs_parse_date_ms(const char *s);

/* Format relative age ('Just now', '12m ago', '3h ago', 'Yesterday', '3d ago', 'Sep 5', 'Jul 18, 2025'). */
void bs_format_ago(int64_t when_ms, int64_t now_ms, char *out, size_t cap);

/* Format reading time ('4 min read', never under 1 min). */
void bs_format_reading_time(int words, char *out, size_t cap);

/* Return USNO sunrise and sunset epoch ms for the local calendar day of now_ms.
 * If has_offset is 0, uses local timezone offset via localtime_r. */
void bs_sun_times_ms(int64_t now_ms, const char *tz_name, int has_offset, int utc_offset_sec,
                     double *out_rise_ms, double *out_set_ms);

/* Return 1 if dark at now_ms (before sunrise or >= sunset), 0 if light. */
int bs_sun_is_dark(int64_t now_ms, const char *tz_name, int has_offset, int utc_offset_sec);

/* Responsive column count for content width. */
int bs_layout_columns(int content_width);

/* Plan FeedLayout slots for n stories; returns number of slots written (up to cap). */
int bs_plan_layout(int cols, int dynamic, const uint8_t *has_image, const uint8_t *portrait,
                   int n, bs_slot *out, int cap);

/* Format slot as '<story>:<H|T|B|C>@r<row>c<col>+<span/gridCols>[#stack/stackCount]'. */
void bs_format_slot(const bs_slot *sl, char *out, size_t cap);

/* Parse '#RRGGBB' or '#AARRGGBB' string into bs_rgba (alpha=1.0). */
bs_rgba bs_parse_rgb(const char *hex_str);

/* Adjust publisher accent hex string for readability on light or dark paper. */
bs_rgba bs_readable_accent(const char *hex_str, int light);

/* Return 1 if >1/12 of sampled pixels (after scrim, 0..255 float RGB triples [r,g,b]) have WCAG contrast < 4.5. */
int bs_wcag_contrast_blocks_needed(const double *rgb_triples, int count);

/* Sanitize id string into [a-zA-Z0-9_-], matching safe_id in model.py; returns out. */
char *bs_safe_id(const char *s, char *out, size_t cap);

/* Current wall-clock epoch milliseconds. */
int64_t bs_epoch_ms(void);

#endif
