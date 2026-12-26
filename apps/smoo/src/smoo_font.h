/*
 * smoo_font.h — macOS font atlas shim for smoo.
 *
 * The editor draws text with a CoreText glyph atlas rasterised once per
 * zoom level: 95 glyphs (ASCII 32..126) of the system monospaced font laid
 * out in a grid. The C+ side uploads the RGBA atlas as an SDL texture and
 * tints it per syntax colour. Non-macOS builds fall back to SDL's built-in
 * debug font.
 */
#ifndef SMOO_FONT_H
#define SMOO_FONT_H

#define SMOO_FONT_FIRST 32
#define SMOO_FONT_LAST 126
#define SMOO_FONT_GLYPHS 95

typedef struct {
    int px;            /* requested pixel size */
    int line_h;        /* line height in pixels */
    int ascent;        /* top of line -> baseline */
    int cell_w;        /* monospaced advance */
    int atlas_w;
    int atlas_h;
    int gx[SMOO_FONT_GLYPHS];
    int gy[SMOO_FONT_GLYPHS];
    int gw[SMOO_FONT_GLYPHS];
    int gh[SMOO_FONT_GLYPHS];
    int gdx[SMOO_FONT_GLYPHS];  /* ink left edge relative to the pen */
    int gdy[SMOO_FONT_GLYPHS];  /* ink top edge relative to the line top */
} SmooFontMetrics;

/* Rasterise the atlas. Returns the number of bytes written (atlas_w*atlas_h*4)
 * or 0 on failure. `rgba` must have `cap` bytes. */
int smoo_font_build(int px, int bold, SmooFontMetrics *m, unsigned char *rgba, int cap);

/* Native macOS open/save panels. Return 1 with the chosen path in `out`,
 * 0 when the user cancelled or the platform has no native panels. */
int smoo_native_supported(void);
int smoo_native_pick_file(char *out, int cap, int dir_only, const char *start_dir);
int smoo_native_pick_save(char *out, int cap, const char *suggested_path, const char *start_dir);

#endif
