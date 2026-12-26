/*
 * cody_font.h — macOS font atlas shim for cody.
 *
 * The editor draws text with a CoreText glyph atlas rasterised once per
 * zoom level: 95 glyphs (ASCII 32..126) of the system monospaced font laid
 * out in a grid. The C+ side uploads the RGBA atlas as an SDL texture and
 * tints it per syntax colour. Non-macOS builds fall back to SDL's built-in
 * debug font.
 */
#ifndef CODY_FONT_H
#define CODY_FONT_H

#define CODY_FONT_FIRST 32
#define CODY_FONT_LAST 126
#define CODY_FONT_GLYPHS 95

typedef struct {
    int px;            /* requested pixel size */
    int line_h;        /* line height in pixels */
    int ascent;        /* top of line -> baseline */
    int cell_w;        /* monospaced advance */
    int atlas_w;
    int atlas_h;
    int gx[CODY_FONT_GLYPHS];
    int gy[CODY_FONT_GLYPHS];
    int gw[CODY_FONT_GLYPHS];
    int gh[CODY_FONT_GLYPHS];
    int gdx[CODY_FONT_GLYPHS];  /* ink left edge relative to the pen */
    int gdy[CODY_FONT_GLYPHS];  /* ink top edge relative to the line top */
} CodyFontMetrics;

/* Rasterise the atlas. Returns the number of bytes written (atlas_w*atlas_h*4)
 * or 0 on failure. `rgba` must have `cap` bytes. */
int cody_font_build(int px, int bold, CodyFontMetrics *m, unsigned char *rgba, int cap);

/* Native macOS open/save panels. Return 1 with the chosen path in `out`,
 * 0 when the user cancelled or the platform has no native panels. */
int cody_native_supported(void);
int cody_native_pick_file(char *out, int cap, int dir_only, const char *start_dir);
int cody_native_pick_save(char *out, int cap, const char *suggested_path, const char *start_dir);

#endif
