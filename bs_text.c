/* bs_text.c — FreeType + cairo-ft font loader and fast UTF-8 text wrapper/renderer. */
#include "bs_text.h"
#include "g80app.h"

#include <cairo/cairo-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FT_Library g_ft;
static int g_ft_ready = 0;
static cairo_font_face_t *g_faces[BS_FONT_COUNT];
static int g_inited = 0;

static cairo_font_face_t *load_ft_face(const char *path)
{
    if (!path || !*path || g_ft_ready != 1) return NULL;
    FT_Face ftf = NULL;
    if (FT_New_Face(g_ft, path, 0, &ftf) != 0) return NULL;
    cairo_font_face_t *cf = cairo_ft_font_face_create_for_ft_face(ftf, 0);
    if (cairo_font_face_status(cf) != CAIRO_STATUS_SUCCESS) {
        cairo_font_face_destroy(cf);
        FT_Done_Face(ftf);
        return NULL;
    }
    return cf;
}

static cairo_font_face_t *try_font_paths(const char *dir1, const char *dir2, const char *file)
{
    char p[600];
    if (dir1 && *dir1) {
        snprintf(p, sizeof p, "%s/%s", dir1, file);
        cairo_font_face_t *f = load_ft_face(p);
        if (f) return f;
    }
    if (dir2 && *dir2) {
        snprintf(p, sizeof p, "%s/%s", dir2, file);
        cairo_font_face_t *f = load_ft_face(p);
        if (f) return f;
    }
    return NULL;
}

void bs_fonts_init(const char *app_dir)
{
    if (g_inited) return;
    g_inited = 1;
    if (g_ft_ready == 0) g_ft_ready = (FT_Init_FreeType(&g_ft) == 0) ? 1 : -1;

    const char *bs_fonts = getenv("G80_BROADSHEET_FONTS");
    char app_fonts[600] = "";
    if (app_dir && *app_dir) snprintf(app_fonts, sizeof app_fonts, "%s/data/fonts", app_dir);

    const char *sys_fonts = getenv("G80_FONT_DIR");
    if (!sys_fonts || !*sys_fonts) sys_fonts = "/usr/share/fonts";

    char p_hdr[600], p_hdb[600];
    snprintf(p_hdr, sizeof p_hdr, "%s/HDR.ttf", sys_fonts);
    snprintf(p_hdb, sizeof p_hdb, "%s/HDB.ttf", sys_fonts);

    g_faces[BS_FONT_SANS] = load_ft_face(p_hdr);
    g_faces[BS_FONT_SANS_BOLD] = load_ft_face(p_hdb);

    g_faces[BS_FONT_SERIF] = try_font_paths(bs_fonts, app_fonts, "newsreader-text.ttf");
    g_faces[BS_FONT_SERIF_BOLD] = try_font_paths(bs_fonts, app_fonts, "newsreader-text-bold.ttf");
    g_faces[BS_FONT_SERIF_ITALIC] = try_font_paths(bs_fonts, app_fonts, "newsreader-text-italic.ttf");
    g_faces[BS_FONT_SERIF_HEAD] = try_font_paths(bs_fonts, app_fonts, "newsreader-head.ttf");

    /* Graceful fallbacks */
    if (!g_faces[BS_FONT_SANS])
        g_faces[BS_FONT_SANS] = cairo_toy_font_face_create("sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    if (!g_faces[BS_FONT_SANS_BOLD])
        g_faces[BS_FONT_SANS_BOLD] = cairo_toy_font_face_create("sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);

    if (!g_faces[BS_FONT_SERIF]) {
        g_faces[BS_FONT_SERIF] = load_ft_face(p_hdr);
        if (!g_faces[BS_FONT_SERIF])
            g_faces[BS_FONT_SERIF] = cairo_toy_font_face_create("serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    }
    if (!g_faces[BS_FONT_SERIF_BOLD]) {
        g_faces[BS_FONT_SERIF_BOLD] = load_ft_face(p_hdb);
        if (!g_faces[BS_FONT_SERIF_BOLD])
            g_faces[BS_FONT_SERIF_BOLD] = cairo_toy_font_face_create("serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    }
    if (!g_faces[BS_FONT_SERIF_ITALIC]) {
        g_faces[BS_FONT_SERIF_ITALIC] = cairo_font_face_reference(g_faces[BS_FONT_SERIF]);
    }
    if (!g_faces[BS_FONT_SERIF_HEAD]) {
        g_faces[BS_FONT_SERIF_HEAD] = cairo_font_face_reference(g_faces[BS_FONT_SERIF_BOLD]);
    }
}

void bs_font_use(cairo_t *cr, bs_font font, double px)
{
    if (!g_inited) bs_fonts_init(NULL);
    int idx = (font >= 0 && font < BS_FONT_COUNT) ? (int)font : 0;
    cairo_set_font_face(cr, g_faces[idx]);
    cairo_set_font_size(cr, px > 0.5 ? px : 1.0);
}

static size_t u8_char_len(const char *s)
{
    unsigned char c = (unsigned char)*s;
    size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    for (size_t i = 1; i < n; i++) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) return 1;
    }
    return n;
}

static double span_width(cairo_t *cr, const char *s, size_t len, char *scratch)
{
    if (len == 0) return 0.0;
    memcpy(scratch, s, len);
    scratch[len] = 0;
    cairo_text_extents_t te;
    cairo_text_extents(cr, scratch, &te);
    return te.x_advance;
}

typedef struct {
    size_t off;
    size_t len;
    double w;
} raw_span;

static int push_raw(raw_span **arr, int *n, int *cap, size_t off, size_t len, double w)
{
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 16;
        raw_span *na = realloc(*arr, (size_t)nc * sizeof *na);
        if (!na) return -1;
        *arr = na;
        *cap = nc;
    }
    (*arr)[*n] = (raw_span){off, len, w};
    (*n)++;
    return 0;
}

static char *dup_slice_ellipsis(cairo_t *cr, const char *s, size_t len, double max_w, int add_ellip, double *out_w)
{
    char *buf = malloc(len + 8);
    if (!buf) { *out_w = 0; return NULL; }
    memcpy(buf, s, len);
    buf[len] = 0;
    if (add_ellip) {
        while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '.' || buf[len - 1] == ',' ||
               buf[len - 1] == ';' || buf[len - 1] == ':' || buf[len - 1] == '!' || buf[len - 1] == '?')) {
            len--;
        }
        for (;;) {
            memcpy(buf + len, "\xe2\x80\xa6", 4);
            cairo_text_extents_t te;
            cairo_text_extents(cr, buf, &te);
            if (max_w <= 0 || te.x_advance <= max_w || len == 0) {
                *out_w = te.x_advance;
                return buf;
            }
            do { len--; } while (len > 0 && (((unsigned char)buf[len] & 0xC0) == 0x80));
            while (len > 0 && buf[len - 1] == ' ') len--;
        }
    } else {
        cairo_text_extents_t te;
        cairo_text_extents(cr, buf, &te);
        *out_w = te.x_advance;
        return buf;
    }
}

void bs_layout_build(cairo_t *cr, const char *utf8, bs_font font, double px,
                     double width, double line_spacing, int max_lines, bs_text_layout *out)
{
    memset(out, 0, sizeof *out);
    out->font = font;
    out->font_px = px;
    if (line_spacing <= 0.5) line_spacing = 1.18;
    out->line_h = px * line_spacing;
    if (!utf8 || !*utf8 || !cr) return;

    cairo_save(cr);
    bs_font_use(cr, font, px);
    cairo_font_extents_t fe;
    cairo_font_extents(cr, &fe);
    out->ascent = fe.ascent;

    size_t n = strlen(utf8);
    char *scratch = malloc(n + 8);
    if (!scratch) { cairo_restore(cr); return; }

    raw_span *raw = NULL;
    int nraw = 0, rcap = 0;

    if (width <= 0) {
        /* Single/newline-separated lines without width wrapping */
        size_t i = 0;
        while (i <= n) {
            size_t pe = i;
            while (pe < n && utf8[pe] != '\n') pe++;
            double w = span_width(cr, utf8 + i, pe - i, scratch);
            push_raw(&raw, &nraw, &rcap, i, pe - i, w);
            i = pe + 1;
            if (pe == n) break;
        }
    } else if (max_lines == 1) {
        /* Single line: take first line up to '\n' and ellipsize if wider than width */
        size_t pe = 0;
        while (pe < n && utf8[pe] != '\n') pe++;
        double w = span_width(cr, utf8, pe, scratch);
        push_raw(&raw, &nraw, &rcap, 0, pe, w);
        if (w > width) {
            /* Force ellipsization by pushing a dummy second span that gets dropped */
            push_raw(&raw, &nraw, &rcap, pe, 0, 0);
        }
    } else {
        size_t i = 0;
        while (i <= n) {
            size_t pe = i;
            while (pe < n && utf8[pe] != '\n') pe++;
            size_t ls = i;
            while (ls < pe && utf8[ls] == ' ') ls++;
            size_t le = ls;
            if (ls == pe) {
                push_raw(&raw, &nraw, &rcap, ls, 0, 0.0);
            }
            while (le < pe || ls < pe) {
                size_t ws = le;
                while (ws < pe && utf8[ws] == ' ') ws++;
                if (ws >= pe) {
                    double w = span_width(cr, utf8 + ls, le - ls, scratch);
                    push_raw(&raw, &nraw, &rcap, ls, le - ls, w);
                    break;
                }
                size_t we = ws;
                while (we < pe && utf8[we] != ' ') we++;
                double ww = span_width(cr, utf8 + ls, we - ls, scratch);
                if (ww <= width) {
                    le = we;
                    continue;
                }
                if (le > ls) {
                    double w = span_width(cr, utf8 + ls, le - ls, scratch);
                    push_raw(&raw, &nraw, &rcap, ls, le - ls, w);
                    ls = le = ws;
                    continue;
                }
                /* Single word wider than width: split by UTF-8 codepoint */
                size_t c = ls, last = ls;
                double last_w = 0.0;
                while (c < we) {
                    size_t nx = c + u8_char_len(utf8 + c);
                    if (nx > we) nx = we;
                    double cw = span_width(cr, utf8 + ls, nx - ls, scratch);
                    if (cw > width && last > ls) break;
                    last = c = nx;
                    last_w = cw;
                }
                push_raw(&raw, &nraw, &rcap, ls, last - ls, last_w);
                ls = le = last;
                if (ls >= pe) break;
            }
            if (pe == n) break;
            i = pe + 1;
        }
    }

    int truncated = (max_lines > 0 && nraw > max_lines);
    int keep = (max_lines > 0 && nraw > max_lines) ? max_lines : nraw;
    if (keep > 0) {
        out->lines = calloc((size_t)keep, sizeof(bs_line));
        if (out->lines) {
            out->nlines = keep;
            double maxw = 0.0;
            for (int k = 0; k < keep; k++) {
                int ellip = (truncated && k == keep - 1);
                double lw = 0.0;
                out->lines[k].text = dup_slice_ellipsis(cr, utf8 + raw[k].off, raw[k].len,
                                                          width, ellip, &lw);
                out->lines[k].width = lw;
                if (lw > maxw) maxw = lw;
            }
            out->total_w = maxw;
            out->total_h = (keep == 1)
                ? (fe.ascent + fe.descent > out->line_h ? fe.ascent + fe.descent : out->line_h)
                : ((double)(keep - 1) * out->line_h + fe.ascent + fe.descent);
        }
    }

    free(raw);
    free(scratch);
    cairo_restore(cr);
}

void bs_layout_free(bs_text_layout *l)
{
    if (!l) return;
    for (int i = 0; i < l->nlines; i++) free(l->lines[i].text);
    free(l->lines);
    memset(l, 0, sizeof *l);
}

void bs_layout_draw(cairo_t *cr, const bs_text_layout *l, double x, double y, double box_w,
                    bs_align align, bs_rgba color)
{
    if (!cr || !l || l->nlines <= 0) return;
    cairo_save(cr);
    bs_font_use(cr, l->font, l->font_px);
    cairo_set_source_rgba(cr, color.r, color.g, color.b, color.a);
    for (int i = 0; i < l->nlines; i++) {
        if (!l->lines[i].text || !*l->lines[i].text) continue;
        double lx = x;
        if (box_w > 0) {
            if (align == BS_ALIGN_CENTER) lx = x + (box_w - l->lines[i].width) * 0.5;
            else if (align == BS_ALIGN_RIGHT) lx = x + box_w - l->lines[i].width;
        }
        double ly = y + l->ascent + (double)i * l->line_h;
        cairo_move_to(cr, lx, ly);
        cairo_show_text(cr, l->lines[i].text);
    }
    cairo_restore(cr);
}

void bs_draw_text(cairo_t *cr, const char *utf8, double x, double y, bs_font font, double px,
                  bs_rgba color, double width, double line_spacing, int max_lines,
                  bs_align align, double *out_w, double *out_h)
{
    bs_text_layout l;
    bs_layout_build(cr, utf8, font, px, width, line_spacing, max_lines, &l);
    bs_layout_draw(cr, &l, x, y, width, align, color);
    if (out_w) *out_w = l.total_w;
    if (out_h) *out_h = l.total_h;
    bs_layout_free(&l);
}

void bs_measure_text(cairo_t *cr, const char *utf8, bs_font font, double px,
                     double width, double line_spacing, int max_lines,
                     double *out_w, double *out_h)
{
    bs_text_layout l;
    bs_layout_build(cr, utf8, font, px, width, line_spacing, max_lines, &l);
    if (out_w) *out_w = l.total_w;
    if (out_h) *out_h = l.total_h;
    bs_layout_free(&l);
}
