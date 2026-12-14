/* bs_text.h — FreeType + cairo-ft typography (Newsreader serif + HDR/HDB sans) and fast line layout. */
#ifndef BS_TEXT_H
#define BS_TEXT_H

#include <cairo/cairo.h>
#include <stddef.h>
#include "bs_model.h"

typedef enum {
    BS_FONT_SERIF = 0,
    BS_FONT_SERIF_BOLD,
    BS_FONT_SERIF_ITALIC,
    BS_FONT_SERIF_HEAD,
    BS_FONT_SANS,
    BS_FONT_SANS_BOLD,
    BS_FONT_COUNT
} bs_font;

typedef enum {
    BS_ALIGN_LEFT = 0,
    BS_ALIGN_CENTER = 1,
    BS_ALIGN_RIGHT = 2
} bs_align;

typedef struct {
    char *text;          /* Owned UTF-8 line string (includes '...' if truncated) */
    double width;
} bs_line;

typedef struct {
    bs_line *lines;
    int nlines;
    double total_w;
    double total_h;
    double ascent;
    double line_h;
    double font_px;
    bs_font font;
} bs_text_layout;

/* Initialize font faces from app_dir/data/fonts + G80_FONT_DIR. Safe to call multiple times. */
void bs_fonts_init(const char *app_dir);

/* Select font face and pixel size on Cairo context. */
void bs_font_use(cairo_t *cr, bs_font font, double px);

/* Layout UTF-8 text into wrapped lines (max_lines == 0 for unlimited). Caller frees with bs_layout_free(). */
void bs_layout_build(cairo_t *cr, const char *utf8, bs_font font, double px,
                     double width, double line_spacing, int max_lines, bs_text_layout *out);

void bs_layout_free(bs_text_layout *l);

/* Draw pre-built layout at top-left (x, y) within box_w (for alignment). */
void bs_layout_draw(cairo_t *cr, const bs_text_layout *l, double x, double y, double box_w,
                    bs_align align, bs_rgba color);

/* Convenience: lay out, draw at (x, y) top-left, free, and return rendered pixel size. */
void bs_draw_text(cairo_t *cr, const char *utf8, double x, double y, bs_font font, double px,
                  bs_rgba color, double width, double line_spacing, int max_lines,
                  bs_align align, double *out_w, double *out_h);

/* Measure text without drawing. */
void bs_measure_text(cairo_t *cr, const char *utf8, bs_font font, double px,
                     double width, double line_spacing, int max_lines,
                     double *out_w, double *out_h);

#endif
