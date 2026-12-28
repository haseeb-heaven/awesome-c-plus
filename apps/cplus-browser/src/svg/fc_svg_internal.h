/* fc_svg_internal.h — internal SVG document model shared by the parser and
 * the renderer.  Not a public contract (see fc_svg.hp). */
#ifndef FC_SVG_INTERNAL_H
#define FC_SVG_INTERNAL_H

#include <stdint.h>
#include "../include/fc_svg.hp"

typedef struct fc_svg_matrix {
    float a, b, c, d, e, f;
} fc_svg_matrix;

enum { FC_SVG_PAINT_NONE = 0, FC_SVG_PAINT_SOLID = 1, FC_SVG_PAINT_GRADIENT = 2 };

typedef struct fc_svg_paint {
    int kind;
    fc_color color;
    int grad; /* gradient index in doc->grads */
} fc_svg_paint;

typedef struct fc_svg_style {
    fc_svg_paint fill;
    float fill_opacity;
    fc_svg_paint stroke;
    float stroke_width;
    float stroke_opacity;
    float opacity;
    int fill_set;
    int stroke_set;
} fc_svg_style;

enum {
    FC_SVG_CMD_MOVE = 0,
    FC_SVG_CMD_LINE,
    FC_SVG_CMD_HLINE,
    FC_SVG_CMD_VLINE,
    FC_SVG_CMD_CUBIC,
    FC_SVG_CMD_SCUBIC,
    FC_SVG_CMD_QUAD,
    FC_SVG_CMD_SQUAD,
    FC_SVG_CMD_ARC,
    FC_SVG_CMD_CLOSE
};

typedef struct fc_svg_cmd {
    int kind;
    float a, b, c, d, e, f, g;
    int flag1, flag2;
} fc_svg_cmd;

typedef struct fc_svg_gradient_stop {
    float offset;
    fc_color color;
} fc_svg_gradient_stop;

typedef struct fc_svg_gradient {
    char id[64];
    int radial;
    int user_space;
    float x1, y1, x2, y2;
    float cx, cy, r;
    fc_svg_gradient_stop *stops;
    int stop_count;
    int stop_cap;
} fc_svg_gradient;

enum {
    FC_SVG_EL_RECT = 0,
    FC_SVG_EL_CIRCLE,
    FC_SVG_EL_ELLIPSE,
    FC_SVG_EL_LINE,
    FC_SVG_EL_POLYLINE,
    FC_SVG_EL_POLYGON,
    FC_SVG_EL_PATH,
    FC_SVG_EL_TEXT,
    FC_SVG_EL_GROUP
};

typedef struct fc_svg_el {
    int kind;
    float x, y, w, h;
    float rx, ry;
    fc_svg_style style;
    fc_svg_matrix transform;
    char *text;
    float font_size;
    int font_weight;
    float *points; /* x,y pairs */
    int point_count;
    fc_svg_cmd *cmds;
    int cmd_count;
    struct fc_svg_el *children;
    int child_count;
    int child_cap;
} fc_svg_el;

struct fc_svg_doc {
    float width;
    float height;
    int has_viewbox;
    float vb_x, vb_y, vb_w, vb_h;
    fc_svg_el *children;
    int child_count;
    int child_cap;
    fc_svg_gradient *grads;
    int grad_count;
    int grad_cap;
};

/* parser helpers */
fc_svg_matrix fc_svg_identity(void);
fc_svg_matrix fc_svg_matrix_mul(fc_svg_matrix m1, fc_svg_matrix m2);
int fc_svg_parse_transform(const char *s, fc_svg_matrix *out);
int fc_svg_parse_points(const char *s, float **out_pts, int *out_count);
typedef fc_svg_cmd *fc_svg_cmd_p;
int fc_svg_parse_path_d(const char *d, fc_svg_cmd_p *out_cmds, int *out_count);
void fc_svg_el_drop(fc_svg_el *el);
void fc_svg_el_clone(const fc_svg_el *src, fc_svg_el *dst);
int fc_svg_el_add_child(fc_svg_el *parent, const fc_svg_el *child);

/* renderer entry: render one element (and its subtree) with the accumulated
 * device transform matrix. */
void fc_svg_render_element(fc_canvas *canvas, const fc_svg_doc *doc, const fc_svg_el *el,
                           fc_svg_matrix parent);

#endif /* FC_SVG_INTERNAL_H */
