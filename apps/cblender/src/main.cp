/* main.cp — cblender: 3D modelling and rendering application in Modern C+.
 *
 * Entry point: GUI editor (SDL3), headless CLI commands, the .cbs script
 * runner, the built-in selftest and the benchmark harness.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include "cplus/cplus.h"
#include "cb_scene_io.hp"
#include "cb_undo.hp"
#include "cb_render.hp"
#include "cb_gui.hp"

#define CB_VERSION "1.0.0"

static inline double cb_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void cb_print_help(void) {
    printf("cblender %s - 3D modelling and rendering in C+\n\n", CB_VERSION);
    printf("usage: cblender [command] [options]\n\n");
    printf("  cblender                                 open the interactive editor (studio scene)\n");
    printf("  cblender gui [--scene file.json] [--frames N] [--out-dir DIR]\n");
    printf("  cblender studio <out.json>               write the built-in studio scene\n");
    printf("  cblender info <scene.json>               print objects, meshes, materials, lights, bounds\n");
    printf("  cblender render <scene.json> <out.png> [--width W] [--height H] [--samples N]\n");
    printf("                                     [--raster] [--no-bvh]\n");
    printf("  cblender viewport <scene.json> <out.png> [--width W] [--height H]\n");
    printf("                                     [--mode shaded|wire|both] [--no-grid]\n");
    printf("  cblender export-obj <scene.json> <out.obj> [--object NAME]\n");
    printf("  cblender import-obj <in.obj> <out.json> [--name NAME]\n");
    printf("  cblender script <file.cbs>               run a headless modelling / rendering script\n");
    printf("  cblender bench [--iters N] [--width W] [--height H]   measure mesh, viewport, ray-trace, OBJ\n");
    printf("  cblender --selftest                      run the built-in test suite (no files needed)\n");
    printf("  cblender --version\n\n");
    printf("Scene JSON: {name, camera{pos,target,up,fov}, ambient, background{top,bottom},\n");
    printf("  materials[{name,albedo,specular,shininess,emission}],\n");
    printf("  lights[{type:directional|point, dir|pos, color, intensity}],\n");
    printf("  objects[{name, material, pos, rot, scale, smooth, visible, positions[], faces[][]}]}\n\n");
    printf("Script commands (.cbs): new cube|sphere|plane|cylinder|cone|torus, select, name,\n");
    printf("  move, rotate, scale, color, material, smooth, face, verts, extrude, bevel, chamfer,\n");
    printf("  movev, scalev, rotatev, deletef, camera, light, ambient, bg, grid, render, viewport,\n");
    printf("  export-obj, import-obj, save, load, info, undo, redo, echo\n\n");
    printf("GUI keys: see the sidebar / H overlay - Tab edit mode, E extrude, F bevel, V chamfer,\n");
    printf("  X delete, arrows move, P ray-traced PNG, O export OBJ, W view mode, G grid,\n");
    printf("  Cmd/Ctrl+Z undo, Cmd/Ctrl+Shift+Z redo, Cmd/Ctrl+S save scene.\n");
}

/* ------------------------------------------------------------------ scripts */

typedef struct Runner {
    Scene scene;
    UndoStack undo;
    int sel_obj;
    int edit_mode;
    int sel_faces[CB_MAX_SEL];
    int nsel_faces;
    int sel_verts[CB_MAX_SEL];
    int nsel_verts;
    int grid;
    char err[256];
} Runner;

static void r_fail(Runner *r, const char *msg) {
    snprintf(r->err, sizeof(r->err), "%s", msg);
}

static int r_active(Runner *r, Obj **out) {
    if (r->sel_obj < 0 || r->sel_obj >= r->scene.nobjs) {
        r_fail(r, "no active object (use: new / select)");
        return 0;
    }
    *out = &r->scene.objs[r->sel_obj];
    return 1;
}

static void r_clear_sel(Runner *r) {
    r->nsel_faces = 0;
    r->nsel_verts = 0;
}

static int r_sync_verts(Runner *r) {
    Obj *o = NULL;
    if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
    if (r->nsel_faces > 0) {
        int n = mesh_selection_verts(&o->mesh, r->sel_faces, r->nsel_faces, r->sel_verts, CB_MAX_SEL);
        r->nsel_verts = n < 0 ? 0 : n;
    }
    return 1;
}

static int r_sel_verts(Runner *r, int *out, int cap, const char *what) {
    Obj *o = NULL;
    if (!r_active(r, &o)) return -1;
    if (o == NULL) return -1;
    int n = 0;
    if (r->nsel_verts > 0) {
        for (int i = 0; i < r->nsel_verts && n < cap; i++) out[n++] = r->sel_verts[i];
    } else if (r->nsel_faces > 0) {
        n = mesh_selection_verts(&o->mesh, r->sel_faces, r->nsel_faces, out, cap);
        if (n < 0) n = 0;
    }
    if (n <= 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "%s: no faces or vertices selected", what);
        r_fail(r, msg);
        return -1;
    }
    return n;
}

static int r_need_nums(Runner *r, int ntok, char **tok, int from, int want, float *out) {
    if (ntok < from + want) {
        char msg[128];
        snprintf(msg, sizeof(msg), "%s: expected %d number(s)", tok[0], want);
        r_fail(r, msg);
        return 0;
    }
    for (int i = 0; i < want; i++) {
        if (!(isdigit((unsigned char)tok[from + i][0]) || tok[from + i][0] == '-' || tok[from + i][0] == '.' || tok[from + i][0] == '+')) {
            r_fail(r, "expected a number");
            return 0;
        }
        out[i] = (float)atof(tok[from + i]);
    }
    return 1;
}

static void r_print_info(Runner *r) {
    Scene *s = &r->scene;
    printf("scene %s: %d objects, %d materials, %d lights\n", s->name, s->nobjs, s->nmats, s->nlights);
    for (int i = 0; i < s->nobjs; i++) {
        Obj *o = &s->objs[i];
        printf("  [%d] %s verts=%d faces=%d closed=%d oriented=%d pos=(%.3f,%.3f,%.3f) rot=(%.1f,%.1f,%.1f) scale=(%.2f,%.2f,%.2f) material=%s volume=%.4f\n",
               i, o->name, o->mesh.nv, o->mesh.nf, mesh_is_manifold(&o->mesh), mesh_is_oriented(&o->mesh),
               (double)o->pos.x, (double)o->pos.y, (double)o->pos.z,
               (double)o->rot.x, (double)o->rot.y, (double)o->rot.z, (double)o->scale.x, (double)o->scale.y, (double)o->scale.z,
               s->mats[o->mat].name, (double)mesh_volume(&o->mesh));
    }
    Vec3 mn, mx;
    scene_bounds(s, &mn, &mx);
    printf("camera pos=(%.3f,%.3f,%.3f) target=(%.3f,%.3f,%.3f) fov=%.1f\n",
           (double)s->cam.pos.x, (double)s->cam.pos.y, (double)s->cam.pos.z,
           (double)s->cam.target.x, (double)s->cam.target.y, (double)s->cam.target.z, (double)s->cam.fov_deg);
    printf("bounds min=(%.3f,%.3f,%.3f) max=(%.3f,%.3f,%.3f)\n",
           (double)mn.x, (double)mn.y, (double)mn.z, (double)mx.x, (double)mx.y, (double)mx.z);
}

/* Returns 1 on success, 0 on error (r->err set). Prints one status line. */
static int script_exec(Runner *r, int ntok, char **tok) {
    const char *cmd = tok[0];
    float f[8];
    if (strcmp(cmd, "new") == 0) {
        if (ntok < 2) {
            r_fail(r, "new: missing shape (cube|sphere|plane|cylinder|cone|torus)");
            return 0;
        }
        Mesh m;
        int ok = 0;
        const char *shape = tok[1];
        const char *nm = "Object";
        if (strcmp(shape, "cube") == 0) {
            float size = ntok > 2 ? (float)atof(tok[2]) : 2.0f;
            if (size <= 0.0f) {
                r_fail(r, "new cube: size must be positive");
                return 0;
            }
            ok = mesh_cube(&m, size);
            nm = "Cube";
        } else if (strcmp(shape, "sphere") == 0) {
            float rad = ntok > 2 ? (float)atof(tok[2]) : 1.0f;
            int segs = ntok > 3 ? atoi(tok[3]) : 24;
            int rings = ntok > 4 ? atoi(tok[4]) : 12;
            if (rad <= 0.0f || segs < 3 || segs > 128 || rings < 2 || rings > 64) {
                r_fail(r, "new sphere: radius>0, 3<=segments<=128, 2<=rings<=64");
                return 0;
            }
            ok = mesh_sphere(&m, rad, segs, rings);
            nm = "Sphere";
        } else if (strcmp(shape, "plane") == 0) {
            float size = ntok > 2 ? (float)atof(tok[2]) : 4.0f;
            int segs = ntok > 3 ? atoi(tok[3]) : 1;
            if (size <= 0.0f || segs < 1 || segs > 64) {
                r_fail(r, "new plane: size>0, 1<=segments<=64");
                return 0;
            }
            ok = mesh_plane(&m, size, size, segs);
            nm = "Plane";
        } else if (strcmp(shape, "cylinder") == 0) {
            float rad = ntok > 2 ? (float)atof(tok[2]) : 1.0f;
            float h = ntok > 3 ? (float)atof(tok[3]) : 2.0f;
            int segs = ntok > 4 ? atoi(tok[4]) : 24;
            if (rad <= 0.0f || h <= 0.0f || segs < 3 || segs > 128) {
                r_fail(r, "new cylinder: radius>0, height>0, 3<=segments<=128");
                return 0;
            }
            ok = mesh_cylinder(&m, rad, h, segs);
            nm = "Cylinder";
        } else if (strcmp(shape, "cone") == 0) {
            float rad = ntok > 2 ? (float)atof(tok[2]) : 1.0f;
            float h = ntok > 3 ? (float)atof(tok[3]) : 2.0f;
            int segs = ntok > 4 ? atoi(tok[4]) : 24;
            if (rad <= 0.0f || h <= 0.0f || segs < 3 || segs > 128) {
                r_fail(r, "new cone: radius>0, height>0, 3<=segments<=128");
                return 0;
            }
            ok = mesh_cone(&m, rad, h, segs);
            nm = "Cone";
        } else if (strcmp(shape, "torus") == 0) {
            float mr = ntok > 2 ? (float)atof(tok[2]) : 1.0f;
            float nr = ntok > 3 ? (float)atof(tok[3]) : 0.35f;
            int sa = ntok > 4 ? atoi(tok[4]) : 24;
            int sb = ntok > 5 ? atoi(tok[5]) : 12;
            if (mr <= 0.0f || nr <= 0.0f || sa < 3 || sa > 128 || sb < 3 || sb > 64) {
                r_fail(r, "new torus: radii>0, 3<=segments<=128");
                return 0;
            }
            ok = mesh_torus(&m, mr, nr, sa, sb);
            nm = "Torus";
        } else {
            char msg[128];
            snprintf(msg, sizeof(msg), "new: unknown shape '%s'", shape);
            r_fail(r, msg);
            return 0;
        }
        if (!ok) {
            r_fail(r, "new: could not build primitive");
            return 0;
        }
        int idx = scene_add_object(&r->scene, nm, &m);
        if (idx < 0) {
            mesh_free(&m);
            r_fail(r, "new: scene is full (32 objects)");
            return 0;
        }
        r->sel_obj = idx;
        r->edit_mode = 0;
        r_clear_sel(r);
        if (!undo_push(&r->undo, &r->scene)) {
            r_fail(r, "new: undo stack allocation failed");
            return 0;
        }
        printf("new %s index=%d verts=%d faces=%d\n", r->scene.objs[idx].name, idx, r->scene.objs[idx].mesh.nv, r->scene.objs[idx].mesh.nf);
        return 1;
    }
    if (strcmp(cmd, "select") == 0) {
        if (ntok < 2) {
            r_fail(r, "select: missing object index or name");
            return 0;
        }
        int idx = -1;
        if (isdigit((unsigned char)tok[1][0]) || tok[1][0] == '-') idx = atoi(tok[1]);
        else idx = scene_find_object(&r->scene, tok[1]);
        if (idx < 0 || idx >= r->scene.nobjs) {
            r_fail(r, "select: no such object");
            return 0;
        }
        r->sel_obj = idx;
        r_clear_sel(r);
        printf("select index=%d name=%s\n", idx, r->scene.objs[idx].name);
        return 1;
    }
    if (strcmp(cmd, "info") == 0) {
        r_print_info(r);
        return 1;
    }
    if (strcmp(cmd, "name") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (ntok < 2) {
            r_fail(r, "name: missing new name");
            return 0;
        }
        snprintf(o->name, sizeof(o->name), "%s", tok[1]);
        undo_push(&r->undo, &r->scene);
        printf("name %s\n", tok[1]);
        return 1;
    }
    if (strcmp(cmd, "move") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        o->pos = v3_add(o->pos, v3(f[0], f[1], f[2]));
        undo_push(&r->undo, &r->scene);
        printf("move pos=(%.3f,%.3f,%.3f)\n", (double)o->pos.x, (double)o->pos.y, (double)o->pos.z);
        return 1;
    }
    if (strcmp(cmd, "rotate") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        o->rot = v3_add(o->rot, v3(f[0], f[1], f[2]));
        undo_push(&r->undo, &r->scene);
        printf("rotate rot=(%.1f,%.1f,%.1f)\n", (double)o->rot.x, (double)o->rot.y, (double)o->rot.z);
        return 1;
    }
    if (strcmp(cmd, "scale") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        if (f[0] == 0.0f || f[1] == 0.0f || f[2] == 0.0f) {
            r_fail(r, "scale: factors must be non-zero");
            return 0;
        }
        o->scale = v3_mul(o->scale, v3(f[0], f[1], f[2]));
        undo_push(&r->undo, &r->scene);
        printf("scale scale=(%.3f,%.3f,%.3f)\n", (double)o->scale.x, (double)o->scale.y, (double)o->scale.z);
        return 1;
    }
    if (strcmp(cmd, "color") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        float spec = 0.3f;
        float shin = 32.0f;
        if (ntok > 4) spec = (float)atof(tok[4]);
        if (ntok > 5) shin = (float)atof(tok[5]);
        char mname[CB_NAME_LEN];
        snprintf(mname, sizeof(mname), "%s_mat", o->name);
        int mi = scene_add_material(&r->scene, mname, f[0], f[1], f[2], spec, shin, 0.0f);
        if (mi < 0) {
            r_fail(r, "color: too many materials (32)");
            return 0;
        }
        o->mat = mi;
        undo_push(&r->undo, &r->scene);
        printf("color material=%s rgb=(%.2f,%.2f,%.2f)\n", mname, (double)f[0], (double)f[1], (double)f[2]);
        return 1;
    }
    if (strcmp(cmd, "material") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (ntok < 2) {
            r_fail(r, "material: missing name");
            return 0;
        }
        int mi = scene_find_material(&r->scene, tok[1]);
        if (mi < 0) {
            char msg[128];
            snprintf(msg, sizeof(msg), "material: unknown material '%s'", tok[1]);
            r_fail(r, msg);
            return 0;
        }
        o->mat = mi;
        undo_push(&r->undo, &r->scene);
        printf("material %s\n", tok[1]);
        return 1;
    }
    if (strcmp(cmd, "smooth") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (ntok < 2) {
            r_fail(r, "smooth: expected on|off");
            return 0;
        }
        o->mesh.smooth = strcmp(tok[1], "on") == 0 ? 1 : 0;
        undo_push(&r->undo, &r->scene);
        printf("smooth %s\n", o->mesh.smooth ? "on" : "off");
        return 1;
    }
    if (strcmp(cmd, "face") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (ntok < 2) {
            r_fail(r, "face: expected at least one face index");
            return 0;
        }
        int *list = (int *)malloc((size_t)(ntok - 1) * sizeof(int));
        if (list == NULL) {
            r_fail(r, "face: out of memory");
            return 0;
        }
        int n = 0;
        int bad = 0;
        for (int i = 1; i < ntok && n < CB_MAX_SEL; i++) {
            int fi = atoi(tok[i]);
            if (fi < 0 || fi >= o->mesh.nf) {
                bad = 1;
                break;
            }
            list[n++] = fi;
        }
        if (bad) {
            free(list);
            char msg[128];
            snprintf(msg, sizeof(msg), "face: index out of range (mesh has %d faces)", o->mesh.nf);
            r_fail(r, msg);
            return 0;
        }
        r->nsel_faces = n;
        for (int i = 0; i < n; i++) r->sel_faces[i] = list[i];
        free(list);
        r->edit_mode = 1;
        r_sync_verts(r);
        printf("face selected=%d of=%d verts=%d\n", r->nsel_faces, o->mesh.nf, r->nsel_verts);
        return 1;
    }
    if (strcmp(cmd, "verts") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (ntok < 2) {
            r_fail(r, "verts: expected at least one vertex index");
            return 0;
        }
        int w = 0;
        int bad = 0;
        for (int i = 1; i < ntok && w < CB_MAX_SEL; i++) {
            int vi = atoi(tok[i]);
            if (vi < 0 || vi >= o->mesh.nv) {
                bad = 1;
                break;
            }
            r->sel_verts[w++] = vi;
        }
        if (bad) {
            char msg[128];
            snprintf(msg, sizeof(msg), "verts: index out of range (mesh has %d vertices)", o->mesh.nv);
            r_fail(r, msg);
            return 0;
        }
        r->nsel_verts = w;
        r->nsel_faces = 0;
        r->edit_mode = 1;
        printf("verts selected=%d of=%d\n", r->nsel_verts, o->mesh.nv);
        return 1;
    }
    if (strcmp(cmd, "clear") == 0) {
        r_clear_sel(r);
        printf("clear\n");
        return 1;
    }
    if (strcmp(cmd, "extrude") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 1, f)) return 0;
        if (r->nsel_faces <= 0) {
            r_fail(r, "extrude: select faces first (face <i>...)");
            return 0;
        }
        int sides = 0;
        if (!mesh_extrude_faces(&o->mesh, r->sel_faces, r->nsel_faces, f[0], NULL, &sides, 0)) {
            r_fail(r, "extrude failed");
            return 0;
        }
        r_sync_verts(r);
        undo_push(&r->undo, &r->scene);
        printf("extrude selected=%d sides=%d verts=%d faces=%d volume=%.4f\n", r->nsel_faces, sides, o->mesh.nv, o->mesh.nf, (double)mesh_volume(&o->mesh));
        return 1;
    }
    if (strcmp(cmd, "bevel") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 2, f)) return 0;
        if (r->nsel_faces <= 0) {
            r_fail(r, "bevel: select faces first (face <i>...)");
            return 0;
        }
        if (f[0] <= 0.0f || f[0] >= 0.9f) {
            r_fail(r, "bevel: thickness must be in (0, 0.9)");
            return 0;
        }
        int rim = 0;
        if (!mesh_bevel_faces(&o->mesh, r->sel_faces, r->nsel_faces, f[0], f[1], NULL, &rim, 0)) {
            r_fail(r, "bevel failed");
            return 0;
        }
        r_sync_verts(r);
        undo_push(&r->undo, &r->scene);
        printf("bevel selected=%d rim=%d verts=%d faces=%d volume=%.4f\n", r->nsel_faces, rim, o->mesh.nv, o->mesh.nf, (double)mesh_volume(&o->mesh));
        return 1;
    }
    if (strcmp(cmd, "chamfer") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 1, f)) return 0;
        if (f[0] <= 0.0f || f[0] >= 1.0f) {
            r_fail(r, "chamfer: fraction must be in (0, 1)");
            return 0;
        }
        int verts[CB_MAX_SEL];
        int n = r_sel_verts(r, verts, CB_MAX_SEL, "chamfer");
        if (n < 0) return 0;
        if (n > 16) {
            r_fail(r, "chamfer: select a single face (up to 16 corners) or up to 16 vertices");
            return 0;
        }
        int done = 0;
        for (int i = n - 1; i >= 0; i--) {
            if (mesh_chamfer_vertex(&o->mesh, verts[i], f[0]) >= 0) done++;
        }
        if (done == 0) {
            r_fail(r, "chamfer failed");
            return 0;
        }
        mesh_weld(&o->mesh, 1e-4f);
        mesh_compact(&o->mesh);
        r->nsel_verts = 0;
        r->nsel_faces = 0;
        undo_push(&r->undo, &r->scene);
        printf("chamfer corners=%d verts=%d faces=%d volume=%.4f\n", done, o->mesh.nv, o->mesh.nf, (double)mesh_volume(&o->mesh));
        return 1;
    }
    if (strcmp(cmd, "movev") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        int verts[CB_MAX_SEL];
        int n = r_sel_verts(r, verts, CB_MAX_SEL, "movev");
        if (n < 0) return 0;
        if (!mesh_move_verts(&o->mesh, verts, n, v3(f[0], f[1], f[2]))) {
            r_fail(r, "movev failed");
            return 0;
        }
        undo_push(&r->undo, &r->scene);
        printf("movev verts=%d\n", n);
        return 1;
    }
    if (strcmp(cmd, "scalev") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        if (f[0] == 0.0f || f[1] == 0.0f || f[2] == 0.0f) {
            r_fail(r, "scalev: factors must be non-zero");
            return 0;
        }
        int verts[CB_MAX_SEL];
        int n = r_sel_verts(r, verts, CB_MAX_SEL, "scalev");
        if (n < 0) return 0;
        Vec3 pivot = v3(0.0f, 0.0f, 0.0f);
        for (int i = 0; i < n; i++) pivot = v3_add(pivot, o->mesh.pos[verts[i]]);
        pivot = v3_scale(pivot, 1.0f / (float)n);
        if (!mesh_scale_verts(&o->mesh, verts, n, pivot, v3(f[0], f[1], f[2]))) {
            r_fail(r, "scalev failed");
            return 0;
        }
        undo_push(&r->undo, &r->scene);
        printf("scalev verts=%d\n", n);
        return 1;
    }
    if (strcmp(cmd, "rotatev") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        int verts[CB_MAX_SEL];
        int n = r_sel_verts(r, verts, CB_MAX_SEL, "rotatev");
        if (n < 0) return 0;
        Vec3 pivot = v3(0.0f, 0.0f, 0.0f);
        for (int i = 0; i < n; i++) pivot = v3_add(pivot, o->mesh.pos[verts[i]]);
        pivot = v3_scale(pivot, 1.0f / (float)n);
        Mat4 rot = m4_mul(m4_mul(m4_rot_y(f[1]), m4_rot_x(f[0])), m4_rot_z(f[2]));
        if (!mesh_rotate_verts(&o->mesh, verts, n, pivot, rot)) {
            r_fail(r, "rotatev failed");
            return 0;
        }
        undo_push(&r->undo, &r->scene);
        printf("rotatev verts=%d\n", n);
        return 1;
    }
    if (strcmp(cmd, "deletef") == 0) {
        Obj *o = NULL;
        if (!r_active(r, &o)) return 0;
        if (o == NULL) return 0;
        if (r->nsel_faces <= 0) {
            r_fail(r, "deletef: select faces first");
            return 0;
        }
        if (!mesh_delete_faces(&o->mesh, r->sel_faces, r->nsel_faces, 1)) {
            r_fail(r, "deletef failed");
            return 0;
        }
        r_clear_sel(r);
        undo_push(&r->undo, &r->scene);
        printf("deletef verts=%d faces=%d\n", o->mesh.nv, o->mesh.nf);
        return 1;
    }
    if (strcmp(cmd, "camera") == 0) {
        if (!r_need_nums(r, ntok, tok, 1, 7, f)) return 0;
        if (f[6] < 5.0f || f[6] > 150.0f) {
            r_fail(r, "camera: fov must be between 5 and 150");
            return 0;
        }
        r->scene.cam.pos = v3(f[0], f[1], f[2]);
        r->scene.cam.target = v3(f[3], f[4], f[5]);
        r->scene.cam.fov_deg = f[6];
        undo_push(&r->undo, &r->scene);
        printf("camera ok\n");
        return 1;
    }
    if (strcmp(cmd, "light") == 0) {
        if (ntok < 2) {
            r_fail(r, "light: expected 'dir' or 'point'");
            return 0;
        }
        if (strcmp(tok[1], "dir") == 0) {
            if (!r_need_nums(r, ntok, tok, 2, 7, f)) return 0;
            if (scene_add_light_dir(&r->scene, v3(f[0], f[1], f[2]), f[3], f[4], f[5], f[6]) < 0) {
                r_fail(r, "light: too many lights (16)");
                return 0;
            }
            undo_push(&r->undo, &r->scene);
            printf("light directional index=%d\n", r->scene.nlights - 1);
            return 1;
        } else if (strcmp(tok[1], "point") == 0) {
            if (!r_need_nums(r, ntok, tok, 2, 7, f)) return 0;
            if (scene_add_light_point(&r->scene, v3(f[0], f[1], f[2]), f[3], f[4], f[5], f[6]) < 0) {
                r_fail(r, "light: too many lights (16)");
                return 0;
            }
            undo_push(&r->undo, &r->scene);
            printf("light point index=%d\n", r->scene.nlights - 1);
            return 1;
        }
        r_fail(r, "light: expected 'dir' or 'point'");
        return 0;
    }
    if (strcmp(cmd, "ambient") == 0) {
        if (!r_need_nums(r, ntok, tok, 1, 1, f)) return 0;
        r->scene.ambient = f[0];
        undo_push(&r->undo, &r->scene);
        printf("ambient %.3f\n", (double)f[0]);
        return 1;
    }
    if (strcmp(cmd, "bg") == 0) {
        if (!r_need_nums(r, ntok, tok, 1, 3, f)) return 0;
        r->scene.bg_top = cb_pack_rgb((int)f[0], (int)f[1], (int)f[2]);
        r->scene.bg_bottom = cb_pack_rgb((int)f[0], (int)f[1], (int)f[2]);
        undo_push(&r->undo, &r->scene);
        printf("bg ok\n");
        return 1;
    }
    if (strcmp(cmd, "grid") == 0) {
        if (ntok < 2) {
            r_fail(r, "grid: expected on|off");
            return 0;
        }
        r->grid = strcmp(tok[1], "on") == 0 ? 1 : 0;
        printf("grid %s\n", r->grid ? "on" : "off");
        return 1;
    }
    if (strcmp(cmd, "render") == 0) {
        if (ntok < 2) {
            r_fail(r, "render: missing output file");
            return 0;
        }
        int w = ntok > 2 ? atoi(tok[2]) : 640;
        int h = ntok > 3 ? atoi(tok[3]) : 480;
        int aa = ntok > 4 ? atoi(tok[4]) : 1;
        int raster = 0;
        const char *engine = "ray";
        for (int i = 2; i < ntok; i++) {
            if (strcmp(tok[i], "raster") == 0) {
                raster = 1;
                engine = "raster";
            } else if (strcmp(tok[i], "ray") == 0) {
                raster = 0;
                engine = "ray";
            }
        }
        if (w < 8 || w > 4096 || h < 8 || h > 4096 || aa < 1 || aa > 4) {
            r_fail(r, "render: bad size (8..4096) or samples (1..4)");
            return 0;
        }
        uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (px == NULL) {
            r_fail(r, "render: out of memory");
            return 0;
        }
        double t0 = cb_now_ms();
        if (raster) {
            CbView v;
            cb_view_default(&v);
            v.grid = r->grid;
            cb_viewport(&r->scene, &v, w, h, px);
        } else {
            cb_raytrace(&r->scene, w, h, aa, 1, px);
        }
        double ms = cb_now_ms() - t0;
        int ok = cb_write_png(tok[1], px, w, h);
        free(px);
        if (!ok) {
            r_fail(r, "render: cannot write PNG");
            return 0;
        }
        printf("render file=%s engine=%s size=%dx%d samples=%d ms=%.1f\n", tok[1], engine, w, h, aa, ms);
        return 1;
    }
    if (strcmp(cmd, "viewport") == 0) {
        if (ntok < 2) {
            r_fail(r, "viewport: missing output file");
            return 0;
        }
        int w = ntok > 2 ? atoi(tok[2]) : 960;
        int h = ntok > 3 ? atoi(tok[3]) : 720;
        const char *mode = ntok > 4 ? tok[4] : "shaded";
        if (w < 8 || w > 4096 || h < 8 || h > 4096) {
            r_fail(r, "viewport: bad size (8..4096)");
            return 0;
        }
        CbView v;
        cb_view_default(&v);
        v.grid = r->grid;
        v.sel_obj = -1;
        v.edit_mode = 0;
        if (strcmp(mode, "wire") == 0) v.mode = CB_VIEW_WIRE;
        else if (strcmp(mode, "both") == 0) v.mode = CB_VIEW_BOTH;
        else if (strcmp(mode, "shaded") != 0) {
            r_fail(r, "viewport: mode must be shaded|wire|both");
            return 0;
        }
        uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (px == NULL) {
            r_fail(r, "viewport: out of memory");
            return 0;
        }
        double t0 = cb_now_ms();
        cb_viewport(&r->scene, &v, w, h, px);
        double ms = cb_now_ms() - t0;
        int ok = cb_write_png(tok[1], px, w, h);
        free(px);
        if (!ok) {
            r_fail(r, "viewport: cannot write PNG");
            return 0;
        }
        printf("viewport file=%s size=%dx%d mode=%s ms=%.1f\n", tok[1], w, h, mode, ms);
        return 1;
    }
    if (strcmp(cmd, "export-obj") == 0) {
        if (ntok < 2) {
            r_fail(r, "export-obj: missing output file");
            return 0;
        }
        int only = -1;
        if (ntok > 3) {
            only = scene_find_object(&r->scene, tok[3]);
            if (only < 0) {
                r_fail(r, "export-obj: unknown object name");
                return 0;
            }
        }
        int n = 0;
        if (!cb_write_obj_file(&r->scene, tok[1], only, &n)) {
            r_fail(r, "export-obj: cannot write file");
            return 0;
        }
        printf("export-obj file=%s faces=%d\n", tok[1], n);
        return 1;
    }
    if (strcmp(cmd, "import-obj") == 0) {
        if (ntok < 2) {
            r_fail(r, "import-obj: missing input file");
            return 0;
        }
        size_t len = 0;
        char *text = cb_read_file(tok[1], &len);
        if (text == NULL) {
            r_fail(r, "import-obj: cannot read file");
            return 0;
        }
        Mesh m;
        ObjResult res;
        memset(&res, 0, sizeof(res));
        int ok = mesh_import_obj(&m, text, &res);
        free(text);
        if (!ok) {
            char msg[200];
            snprintf(msg, sizeof(msg), "import-obj: %s", res.error);
            r_fail(r, msg);
            return 0;
        }
        const char *nm = ntok > 2 ? tok[2] : (res.name[0] != '\0' ? res.name : "Imported");
        int idx = scene_add_object(&r->scene, nm, &m);
        if (idx < 0) {
            mesh_free(&m);
            r_fail(r, "import-obj: scene is full (32 objects)");
            return 0;
        }
        r->sel_obj = idx;
        r_clear_sel(r);
        undo_push(&r->undo, &r->scene);
        printf("import-obj object=%d name=%s verts=%d faces=%d\n", idx, r->scene.objs[idx].name, r->scene.objs[idx].mesh.nv, r->scene.objs[idx].mesh.nf);
        return 1;
    }
    if (strcmp(cmd, "save") == 0) {
        if (ntok < 2) {
            r_fail(r, "save: missing output file");
            return 0;
        }
        char *text = scene_to_json(&r->scene);
        if (text == NULL) {
            r_fail(r, "save: out of memory");
            return 0;
        }
        long n = cb_write_text_file(tok[1], text);
        free(text);
        if (n < 0) {
            r_fail(r, "save: cannot write file");
            return 0;
        }
        printf("save file=%s bytes=%ld\n", tok[1], n);
        return 1;
    }
    if (strcmp(cmd, "load") == 0) {
        if (ntok < 2) {
            r_fail(r, "load: missing input file");
            return 0;
        }
        Scene next;
        char err[256];
        if (!scene_load_file(&next, tok[1], err, sizeof(err))) {
            char msg[200];
            snprintf(msg, sizeof(msg), "load: %s", err);
            r_fail(r, msg);
            return 0;
        }
        scene_destroy(&r->scene);
        r->scene = next;
        r->sel_obj = r->scene.nobjs > 0 ? 0 : -1;
        r_clear_sel(r);
        undo_reset(&r->undo, &r->scene);
        printf("load objects=%d materials=%d lights=%d\n", r->scene.nobjs, r->scene.nmats, r->scene.nlights);
        return 1;
    }
    if (strcmp(cmd, "undo") == 0) {
        if (!undo_undo(&r->undo, &r->scene)) {
            r_fail(r, "undo: nothing to undo");
            return 0;
        }
        if (r->sel_obj >= r->scene.nobjs) r->sel_obj = r->scene.nobjs - 1;
        r_clear_sel(r);
        printf("undo depth=%d redo=%d objects=%d\n", undo_depth(&r->undo), undo_redo_depth(&r->undo), r->scene.nobjs);
        return 1;
    }
    if (strcmp(cmd, "redo") == 0) {
        if (!undo_redo(&r->undo, &r->scene)) {
            r_fail(r, "redo: nothing to redo");
            return 0;
        }
        if (r->sel_obj >= r->scene.nobjs) r->sel_obj = r->scene.nobjs - 1;
        r_clear_sel(r);
        printf("redo depth=%d redo=%d objects=%d\n", undo_depth(&r->undo), undo_redo_depth(&r->undo), r->scene.nobjs);
        return 1;
    }
    if (strcmp(cmd, "echo") == 0) {
        for (int i = 1; i < ntok; i++) printf("%s%s", i > 1 ? " " : "", tok[i]);
        printf("\n");
        return 1;
    }
    char msg[160];
    snprintf(msg, sizeof(msg), "unknown command '%s'", cmd);
    r_fail(r, msg);
    return 0;
}

static int run_script_file(const char *path) {
    char *text = cb_read_file(path, NULL);
    if (text == NULL) {
        fprintf(stderr, "cblender: cannot read script %s\n", path);
        return 1;
    }
    Runner *r = (Runner *)calloc(1, sizeof(Runner));
    if (r == NULL) {
        free(text);
        fprintf(stderr, "cblender: out of memory\n");
        return 1;
    }
    scene_init(&r->scene);
    if (!undo_init(&r->undo)) {
        free(text);
        free(r);
        fprintf(stderr, "cblender: out of memory\n");
        return 1;
    }
    undo_reset(&r->undo, &r->scene);
    r->sel_obj = -1;
    r->grid = 1;
    int rc = 0;
    int lineno = 0;
    int commands = 0;
    int stop = 0;
    char *p = text;
    while (*p != '\0' && !stop) {
        char *eol = p;
        while (*eol != '\0' && *eol != '\n') eol++;
        char line[1024];
        size_t len = (size_t)(eol - p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = (*eol == '\n') ? eol + 1 : eol;
        lineno++;
        char *hash = strchr(line, '#');
        if (hash != NULL) *hash = '\0';
        char *tok[24];
        int ntok = 0;
        char *s = line;
        while (*s != '\0') {
            while (*s == ' ' || *s == '\t' || *s == '\r') s++;
            if (*s == '\0') break;
            if (ntok < 24) tok[ntok] = s;
            ntok++;
            while (*s != '\0' && *s != ' ' && *s != '\t' && *s != '\r') s++;
            if (*s != '\0') {
                *s = '\0';
                s++;
            }
        }
        if (ntok == 0) continue;
        if (ntok > 24) {
            fprintf(stderr, "error: line %d: too many arguments\n", lineno);
            rc = 1;
            break;
        }
        r->err[0] = '\0';
        if (!script_exec(r, ntok, tok)) {
            fprintf(stderr, "error: line %d: %s\n", lineno, r->err);
            rc = 1;
            stop = 1;
            break;
        }
        commands++;
        fflush(stdout);
    }
    if (rc == 0) printf("script ok: %d commands\n", commands);
    undo_free(&r->undo);
    scene_destroy(&r->scene);
    free(r);
    free(text);
    return rc;
}

/* ----------------------------------------------------------------- selftest */

typedef struct Selftest {
    int total;
    int pass;
    int fails;
} Selftest;

static void st_check(Selftest *st, int cond, const char *name) {
    st->total++;
    if (cond) {
        st->pass++;
        printf("[%2d] ok    %s\n", st->total, name);
    } else {
        st->fails++;
        printf("[%2d] FAIL  %s\n", st->total, name);
    }
}

static int st_near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static uint64_t st_hash_px(const uint32_t *px, int n) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < n; i++) {
        h ^= (uint64_t)(px[i] & 0xFFFFFF);
        h *= 1099511628211ULL;
    }
    return h;
}

static int run_selftest(void) {
    Selftest st;
    st.total = 0;
    st.pass = 0;
    st.fails = 0;
    Mesh m;

    mesh_cube(&m, 2.0f);
    st_check(&st, m.nv == 8 && m.nf == 6 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && st_near(mesh_volume(&m), 8.0f, 1e-4f) && st_near(mesh_area(&m), 24.0f, 1e-3f), "cube primitive: 8 verts, 6 faces, closed, volume 8");
    mesh_free(&m);

    mesh_plane(&m, 4.0f, 4.0f, 2);
    int plane_up = 1;
    for (int fi = 0; fi < m.nf; fi++) {
        if (mesh_face_normal(&m, fi).y < 0.99f) plane_up = 0;
    }
    st_check(&st, m.nv == 9 && m.nf == 4 && plane_up && st_near(mesh_area(&m), 16.0f, 1e-3f), "plane primitive: 9 verts, 4 faces, +Y normals, area 16");
    mesh_free(&m);

    mesh_sphere(&m, 1.0f, 24, 12);
    int sphere_out = 1;
    for (int fi = 0; fi < m.nf; fi++) {
        if (v3_dot(mesh_face_normal(&m, fi), mesh_face_centroid(&m, fi)) <= 0.0f) sphere_out = 0;
    }
    float sv = mesh_volume(&m);
    st_check(&st, m.nv == 2 + 11 * 24 && m.nf == 24 + 24 * 10 + 24 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && sphere_out && fabsf(sv - 4.18879f) < 0.15f, "sphere primitive: 266 verts, 288 faces, outward normals, volume ~4.1888");
    mesh_free(&m);

    mesh_cylinder(&m, 1.0f, 2.0f, 24);
    int cyl_ok = m.nv == 50 && m.nf == 72 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && fabsf(mesh_volume(&m) - 6.28319f) < 0.1f;
    mesh_free(&m);
    mesh_cone(&m, 1.0f, 2.0f, 24);
    int cone_ok = m.nv == 26 && m.nf == 48 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && fabsf(mesh_volume(&m) - 2.09440f) < 0.06f;
    mesh_free(&m);
    mesh_torus(&m, 1.0f, 0.35f, 24, 12);
    int torus_ok = m.nv == 288 && m.nf == 288 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && fabsf(mesh_volume(&m) - 2.418f) < 0.16f;
    mesh_free(&m);
    st_check(&st, cyl_ok && cone_ok && torus_ok, "cylinder / cone / torus primitives: closed, volumes match analytic");

    mesh_cube(&m, 2.0f);
    Vec3 mn, mx;
    mesh_bounds(&m, &mn, &mx);
    int cube_out = 1;
    for (int fi = 0; fi < m.nf; fi++) {
        if (v3_dot(mesh_face_normal(&m, fi), mesh_face_centroid(&m, fi)) <= 0.0f) cube_out = 0;
    }
    st_check(&st, st_near(mn.x, -1.0f, 1e-5f) && st_near(mx.y, 1.0f, 1e-5f) && cube_out, "cube bounds and outward face normals");
    mesh_free(&m);

    Mat4 wm = m4_trs(v3(1.0f, 2.0f, 3.0f), v3(0.0f, 90.0f, 0.0f), v3(1.0f, 1.0f, 1.0f));
    Vec3 p1 = m4_point(wm, v3(1.0f, 0.0f, 0.0f));
    Mat4 wm2 = m4_trs(v3(1.0f, 2.0f, 3.0f), v3(0.0f, 0.0f, 0.0f), v3(2.0f, 2.0f, 2.0f));
    Vec3 p2 = m4_point(wm2, v3(1.0f, 0.0f, 0.0f));
    st_check(&st, st_near(p1.x, 1.0f, 1e-5f) && st_near(p1.y, 2.0f, 1e-5f) && st_near(p1.z, 2.0f, 1e-5f) && st_near(p2.x, 3.0f, 1e-5f), "TRS matrix: translate + Y rotation, scale");

    mesh_cube(&m, 2.0f);
    int faces0[1] = {0};
    int sides = 0;
    int ex_ok = mesh_extrude_faces(&m, faces0, 1, 1.0f, NULL, &sides, 0);
    st_check(&st, ex_ok && sides == 4 && m.nv == 12 && m.nf == 10 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && st_near(mesh_volume(&m), 12.0f, 1e-3f) && st_near(mx.x, 1.0f, 1e-5f), "extrude face: +4 verts, +4 side quads, volume 12");
    mesh_free(&m);

    mesh_cube(&m, 2.0f);
    int faces4[1] = {4};
    int rim = 0;
    int bv_ok = mesh_bevel_faces(&m, faces4, 1, 0.3f, 0.3f, NULL, &rim, 0);
    st_check(&st, bv_ok && rim == 4 && m.nv == 12 && m.nf == 10 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && st_near(mesh_volume(&m), 8.0f + 0.1f * (4.0f + 1.96f + 2.8f), 1e-2f), "bevel face: inset 0.3 + raise 0.3 on cube top, closed, volume ~8.876");
    mesh_free(&m);

    mesh_cube(&m, 2.0f);
    int cnew = mesh_chamfer_vertex(&m, 0, 0.25f);
    mesh_compact(&m);
    st_check(&st, cnew == 6 && m.nv == 10 && m.nf == 7 && mesh_is_manifold(&m) && mesh_is_oriented(&m) && st_near(mesh_volume(&m), 8.0f - 0.125f / 6.0f, 1e-3f), "chamfer vertex: corner cut at 0.25, closed, volume ~7.979");
    mesh_free(&m);

    mesh_cube(&m, 2.0f);
    int faces5[1] = {5};
    int del_ok = mesh_delete_faces(&m, faces5, 1, 1);
    int be = 0;
    int nm = 0;
    mesh_count_undirected_edges(&m, &be, &nm);
    st_check(&st, del_ok && m.nf == 5 && m.nv == 8 && be == 4 && nm == 0, "delete face: 5 faces left, 4 boundary edges, no non-manifold edges");
    mesh_free(&m);

    /* OBJ round-trip through a temp file */
    Scene s;
    scene_init(&s);
    mesh_cube(&m, 2.0f);
    int oi = scene_add_object(&s, "Box", &m);
    s.objs[oi].pos = v3(1.0f, 0.0f, 0.0f);
    const char *obj_tmp = "/tmp/cblender_selftest_roundtrip.obj";
    int written = 0;
    if (!cb_write_obj_file(&s, obj_tmp, -1, &written)) written = -1;
    char *obj_text = cb_read_file(obj_tmp, NULL);
    Mesh im;
    ObjResult ores;
    memset(&ores, 0, sizeof(ores));
    int imp_ok = obj_text != NULL && mesh_import_obj(&im, obj_text, &ores);
    Vec3 imn, imx;
    if (imp_ok) mesh_bounds(&im, &imn, &imx);
    else {
        imn = v3(0, 0, 0);
        imx = v3(0, 0, 0);
    }
    st_check(&st, written == 6 && imp_ok && ores.verts == 8 && ores.faces == 6 && im.nv == 8 && im.nf == 6 && st_near(mesh_volume(&im), 8.0f, 1e-3f) && st_near(imn.x, 0.0f, 1e-4f) && st_near(imx.x, 2.0f, 1e-4f), "OBJ export -> import round-trip keeps 8 verts, 6 faces, volume, world offset");
    if (imp_ok) mesh_free(&im);
    if (obj_text != NULL) free(obj_text);
    remove(obj_tmp);
    scene_destroy(&s);

    /* JSON round-trip of the studio scene */
    Scene studio;
    scene_studio(&studio);
    char *json = scene_to_json(&studio);
    Scene back;
    char perr[256];
    int jok = json != NULL && scene_load_json(&back, json, perr, sizeof(perr));
    int same = jok && back.nobjs == studio.nobjs && back.nmats == studio.nmats && back.nlights == studio.nlights;
    if (same) {
        for (int i = 0; i < studio.nobjs; i++) {
            if (back.objs[i].mesh.nv != studio.objs[i].mesh.nv || back.objs[i].mesh.nf != studio.objs[i].mesh.nf) same = 0;
            if (!st_near(mesh_volume(&back.objs[i].mesh), mesh_volume(&studio.objs[i].mesh), 1e-3f)) same = 0;
            if (!st_near(back.objs[i].pos.x, studio.objs[i].pos.x, 1e-4f)) same = 0;
        }
        if (!st_near(back.cam.pos.x, studio.cam.pos.x, 1e-4f) || !st_near(back.cam.fov_deg, studio.cam.fov_deg, 1e-4f)) same = 0;
    }
    st_check(&st, same, "scene JSON save -> load round-trip (studio: objects, meshes, volumes, camera)");
    if (jok) scene_destroy(&back);
    if (json != NULL) free(json);

    /* undo / redo */
    UndoStack u;
    undo_init(&u);
    undo_reset(&u, &studio);
    float orig_x = studio.objs[1].pos.x;
    studio.objs[1].pos.x += 2.0f;
    undo_push(&u, &studio);
    int u1 = undo_undo(&u, &studio) && st_near(studio.objs[1].pos.x, orig_x, 1e-5f);
    int u2 = undo_redo(&u, &studio) && st_near(studio.objs[1].pos.x, orig_x + 2.0f, 1e-5f);
    int u3 = !undo_redo(&u, &studio);
    st_check(&st, u1 && u2 && u3, "undo restores the previous scene, redo re-applies it, nothing left to redo");
    undo_free(&u);

    /* malformed JSON is rejected with a message */
    Scene bad;
    char berr[256];
    int bad1 = !scene_load_json(&bad, "{", berr, sizeof(berr)) && berr[0] != '\0';
    int bad2 = !scene_load_json(&bad, "{\"objects\":[{\"positions\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,9]]}]}", berr, sizeof(berr));
    int bad3 = !scene_load_json(&bad, "{\"objects\":[{\"positions\":[0,0,0,1,0,0],\"faces\":[[0,1,2]]}]}", berr, sizeof(berr));
    st_check(&st, bad1 && bad2 && bad3, "negative: malformed JSON, out-of-range face index and truncated positions are rejected");

    /* negative geometry and OBJ inputs */
    mesh_cube(&m, 2.0f);
    int badf[3] = {1, 2, 99};
    int badone[1] = {99};
    int n1 = mesh_add_face(&m, badf, 3) == -1;
    int ex_bad = mesh_extrude_faces(&m, badone, 1, 0.5f, NULL, NULL, 0) == 0;
    int ch_bad = mesh_chamfer_vertex(&m, 0, 0.0f) == -1;
    int ch_badv = mesh_chamfer_vertex(&m, 99, 0.2f) == -1;
    mesh_free(&m);
    ObjResult ores2;
    memset(&ores2, 0, sizeof(ores2));
    int obj_bad = mesh_import_obj(&m, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 7\n", &ores2) == 0 && ores2.error[0] != '\0';
    ObjResult ores3;
    memset(&ores3, 0, sizeof(ores3));
    int obj_bad2 = mesh_import_obj(&m, "v 0 0 0\n", &ores3) == 0;
    st_check(&st, n1 && ex_bad && ch_bad && ch_badv && obj_bad && obj_bad2, "negative: bad face index, bad extrude, zero chamfer, OBJ out-of-range index and vertex-only OBJ rejected");

    /* raster viewport */
    scene_init(&s);
    s.nmats = 0;
    scene_add_material(&s, "red", 0.9f, 0.1f, 0.1f, 0.3f, 32.0f, 0.0f);
    mesh_cube(&m, 2.0f);
    oi = scene_add_object(&s, "Box", &m);
    s.objs[oi].mat = 0;
    s.cam.pos = v3(0.0f, 0.0f, 5.0f);
    s.cam.target = v3(0.0f, 0.0f, 0.0f);
    scene_add_light_dir(&s, v3(0.3f, -0.5f, -1.0f), 1.0f, 1.0f, 1.0f, 1.0f);
    int rw = 64;
    int rh = 48;
    uint32_t *ra = (uint32_t *)malloc((size_t)rw * (size_t)rh * sizeof(uint32_t));
    uint32_t *rb = (uint32_t *)malloc((size_t)rw * (size_t)rh * sizeof(uint32_t));
    CbView v;
    cb_view_default(&v);
    v.grid = 0;
    v.sel_obj = -1;
    cb_viewport(&s, &v, rw, rh, ra);
    cb_viewport(&s, &v, rw, rh, rb);
    uint64_t ha = st_hash_px(ra, rw * rh);
    uint64_t hb = st_hash_px(rb, rw * rh);
    uint32_t center = ra[(size_t)(rh / 2) * (size_t)rw + (size_t)(rw / 2)];
    uint32_t corner = ra[0];
    v.mode = CB_VIEW_WIRE;
    cb_viewport(&s, &v, rw, rh, rb);
    uint64_t hw = st_hash_px(rb, rw * rh);
    int rr = (int)((center >> 16) & 255);
    int gg = (int)((center >> 8) & 255);
    int bb = (int)(center & 255);
    st_check(&st, ha == hb && hw != ha && rr > gg + 40 && rr > bb + 40 && corner != center, "raster viewport: deterministic, red cube centre, wireframe differs from shaded");

    /* ray tracer + PNG */
    uint32_t *rt = (uint32_t *)malloc((size_t)rw * (size_t)rh * sizeof(uint32_t));
    uint32_t *r2 = (uint32_t *)malloc((size_t)rw * (size_t)rh * sizeof(uint32_t));
    cb_raytrace(&s, rw, rh, 1, 1, rt);
    cb_raytrace(&s, rw, rh, 1, 0, r2);
    uint64_t hbvh = st_hash_px(rt, rw * rh);
    uint64_t hnaive = st_hash_px(r2, rw * rh);
    uint32_t rc = rt[(size_t)(rh / 2) * (size_t)rw + (size_t)(rw / 2)];
    uint32_t rcorner = rt[0];
    int rr2 = (int)((rc >> 16) & 255);
    int gg2 = (int)((rc >> 8) & 255);
    int bb2 = (int)(rc & 255);
    int rcr = (int)((rcorner >> 16) & 255);
    int rcb = (int)(rcorner & 255);
    const char *png_tmp = "/tmp/cblender_selftest.png";
    int pw = cb_write_png(png_tmp, rt, rw, rh);
    size_t png_len = 0;
    char *png_bytes = cb_read_file(png_tmp, &png_len);
    int sig_ok = png_bytes != NULL && png_len > 60 && (unsigned char)png_bytes[0] == 137 && png_bytes[1] == 80 && png_bytes[2] == 78 && png_bytes[3] == 71;
    if (png_bytes != NULL) free(png_bytes);
    remove(png_tmp);
    st_check(&st, hbvh == hnaive && rr2 > gg2 + 40 && rr2 > bb2 + 40 && rcb > rcr && pw && sig_ok, "ray tracer: BVH matches brute force, red cube pixel, sky corner, PNG signature");
    free(ra);
    free(rb);
    free(rt);
    free(r2);
    scene_destroy(&s);

    /* picking */
    scene_studio(&studio);
    Ray pick = ray_make(studio.cam.pos, v3_norm(v3_sub(studio.cam.target, studio.cam.pos)));
    float pt = 0.0f;
    int po = -1;
    int pf = -1;
    int hit = scene_pick(&studio, pick, &pt, &po, &pf);
    Ray miss = ray_make(studio.cam.pos, v3(0.0f, 1.0f, 0.0f));
    int miss_hit = scene_pick(&studio, miss, &pt, &po, &pf);
    st_check(&st, hit && po >= 0 && pf >= 0 && pt > 0.5f && !miss_hit, "scene pick: centre ray hits a face, upward miss ray hits nothing");
    scene_destroy(&studio);
    undo_free(&u);

    printf("SELFTEST %s %d/%d\n", st.fails == 0 ? "PASS" : "FAIL", st.pass, st.total);
    return st.fails == 0 ? 0 : 1;
}

/* -------------------------------------------------------------------- bench */

static int run_bench(int iters, int bw, int bh) {
    if (iters < 1) iters = 20;
    if (bw < 64) bw = 640;
    if (bh < 64) bh = 480;
    Scene s;
    scene_studio(&s);
    double t0 = 0.0;
    double t1 = 0.0;

    t0 = cb_now_ms();
    for (int i = 0; i < iters; i++) {
        Mesh a;
        mesh_cube(&a, 2.0f);
        mesh_free(&a);
        mesh_sphere(&a, 1.0f, 48, 24);
        mesh_free(&a);
        mesh_torus(&a, 1.0f, 0.35f, 48, 24);
        mesh_free(&a);
    }
    t1 = cb_now_ms();
    double prim_ms = (t1 - t0) / (double)iters;

    t0 = cb_now_ms();
    for (int i = 0; i < iters; i++) {
        Mesh a;
        mesh_cube(&a, 2.0f);
        int f[1] = {0};
        mesh_extrude_faces(&a, f, 1, 0.4f, NULL, NULL, 0);
        mesh_free(&a);
    }
    t1 = cb_now_ms();
    double extrude_ms = (t1 - t0) / (double)iters;

    t0 = cb_now_ms();
    for (int i = 0; i < iters; i++) {
        Mesh a;
        mesh_cube(&a, 2.0f);
        int f[1] = {4};
        mesh_bevel_faces(&a, f, 1, 0.2f, 0.1f, NULL, NULL, 0);
        mesh_free(&a);
    }
    t1 = cb_now_ms();
    double bevel_ms = (t1 - t0) / (double)iters;

    t0 = cb_now_ms();
    for (int i = 0; i < iters; i++) {
        Mesh a;
        mesh_cube(&a, 2.0f);
        mesh_chamfer_vertex(&a, 0, 0.25f);
        mesh_free(&a);
    }
    t1 = cb_now_ms();
    double chamfer_ms = (t1 - t0) / (double)iters;

    UndoStack u;
    undo_init(&u);
    undo_reset(&u, &s);
    int usize = iters < 4 ? 1 : iters / 4;
    t0 = cb_now_ms();
    for (int i = 0; i < usize; i++) {
        s.objs[1].pos.x += 0.01f;
        undo_push(&u, &s);
    }
    t1 = cb_now_ms();
    double undo_ms = (t1 - t0) / (double)usize;
    undo_free(&u);
    s.objs[1].pos.x -= 0.01f * 0.0f;

    /* OBJ export / import */
    const char *obj_tmp = "/tmp/cblender_bench.obj";
    t0 = cb_now_ms();
    cb_write_obj_file(&s, obj_tmp, -1, NULL);
    t1 = cb_now_ms();
    double obj_export_ms = t1 - t0;
    char *obj_text = cb_read_file(obj_tmp, NULL);
    double obj_import_ms = 0.0;
    int obj_faces = 0;
    if (obj_text != NULL) {
        t0 = cb_now_ms();
        Mesh a;
        ObjResult res;
        memset(&res, 0, sizeof(res));
        if (mesh_import_obj(&a, obj_text, &res)) {
            obj_faces = a.nf;
            mesh_free(&a);
        }
        t1 = cb_now_ms();
        obj_import_ms = t1 - t0;
        free(obj_text);
    }
    remove(obj_tmp);

    /* raster viewport */
    uint32_t *px = (uint32_t *)malloc((size_t)bw * (size_t)bh * sizeof(uint32_t));
    CbView v;
    cb_view_default(&v);
    int frames = 20;
    double raster_ms = 1e30;
    for (int rep = 0; rep < 3; rep++) {
        t0 = cb_now_ms();
        for (int i = 0; i < frames; i++) cb_viewport(&s, &v, bw, bh, px);
        t1 = cb_now_ms();
        double per = (t1 - t0) / (double)frames;
        if (per < raster_ms) raster_ms = per;
    }
    free(px);

    /* ray tracer: small BVH vs brute force */
    int rw = bw / 2 < 320 ? 320 : bw / 2;
    int rh = bh / 2 < 240 ? 240 : bh / 2;
    size_t rt_pixels = (size_t)bw * (size_t)bh;
    if ((size_t)rw * (size_t)rh > rt_pixels)
        rt_pixels = (size_t)rw * (size_t)rh;
    uint32_t *rt = (uint32_t *)malloc(rt_pixels * sizeof(uint32_t));
    if (rt == NULL) {
        scene_destroy(&s);
        return 1;
    }
    cb_raytrace(&s, rw, rh, 1, 1, rt);
    t0 = cb_now_ms();
    cb_raytrace(&s, rw, rh, 1, 1, rt);
    t1 = cb_now_ms();
    double ray_bvh_ms = t1 - t0;
    t0 = cb_now_ms();
    cb_raytrace(&s, rw, rh, 1, 0, rt);
    t1 = cb_now_ms();
    double ray_nobvh_ms = t1 - t0;
    t0 = cb_now_ms();
    cb_raytrace(&s, bw, bh, 2, 1, rt);
    t1 = cb_now_ms();
    double ray_aa2_ms = t1 - t0;
    free(rt);

    int ntri = rt_count_tris(&s);
    int nmeshtris = 0;
    for (int i = 0; i < s.nobjs; i++) nmeshtris += s.objs[i].mesh.nf;

    printf("scene_objects=%d scene_faces=%d scene_triangles=%d\n", s.nobjs, nmeshtris, ntri);
    printf("prim_gen_ms=%.4f\n", prim_ms);
    printf("extrude_ms=%.4f\n", extrude_ms);
    printf("bevel_ms=%.4f\n", bevel_ms);
    printf("chamfer_ms=%.4f\n", chamfer_ms);
    printf("undo_push_ms=%.4f\n", undo_ms);
    printf("obj_export_ms=%.4f\n", obj_export_ms);
    printf("obj_import_ms=%.4f\n", obj_import_ms);
    printf("obj_import_faces=%d\n", obj_faces);
    printf("raster_width=%d raster_height=%d raster_ms=%.3f raster_fps=%.1f\n", bw, bh, raster_ms, 1000.0 / (raster_ms > 1e-6 ? raster_ms : 1e-6));
    printf("ray_width=%d ray_height=%d ray_bvh_ms=%.1f ray_nobvh_ms=%.1f ray_speedup=%.2f\n", rw, rh, ray_bvh_ms, ray_nobvh_ms, ray_nobvh_ms / (ray_bvh_ms > 1e-6 ? ray_bvh_ms : 1e-6));
    printf("ray_aa2_width=%d ray_aa2_height=%d ray_aa2_ms=%.1f rays_per_sec=%.0f\n", bw, bh, ray_aa2_ms, (double)bw * (double)bh * 4.0 / (ray_aa2_ms / 1000.0));
    scene_destroy(&s);
    return 0;
}

/* ---------------------------------------------------------------------- CLI */

static int load_scene_or_die(Scene *s, const char *path) {
    char err[256];
    if (!scene_load_file(s, path, err, sizeof(err))) {
        fprintf(stderr, "cblender: %s: %s\n", path, err);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        Scene s;
        scene_studio(&s);
        int rc = cb_run_gui(&s, 0, ".");
        scene_destroy(&s);
        return rc;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        cb_print_help();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "version") == 0) {
        printf("cblender %s (Modern C+, C+ %s)\n", CB_VERSION, "0.3.3-alpha");
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
        return run_selftest();
    }
    if (strcmp(cmd, "gui") == 0 || strcmp(cmd, "--scene") == 0) {
        CPLUS_NULLABLE const char *scene_path = NULL;
        const char *outdir = ".";
        int frames = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
                scene_path = argv[++i];
            } else if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
                outdir = argv[++i];
            } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
                frames = atoi(argv[++i]);
            } else if (argv[i][0] != '-') {
                scene_path = argv[i];
            } else {
                fprintf(stderr, "cblender: unknown option %s\n", argv[i]);
                return 2;
            }
        }
        Scene s;
        if (scene_path != NULL) {
            if (!load_scene_or_die(&s, scene_path)) return 1;
        } else {
            scene_studio(&s);
        }
        int rc = cb_run_gui(&s, frames, outdir);
        scene_destroy(&s);
        return rc;
    }
    if (strcmp(cmd, "studio") == 0) {
        if (argc < 3) {
            fprintf(stderr, "usage: cblender studio <out.json>\n");
            return 2;
        }
        Scene s;
        scene_studio(&s);
        char *text = scene_to_json(&s);
        scene_destroy(&s);
        if (text == NULL) {
            fprintf(stderr, "cblender: out of memory\n");
            return 1;
        }
        long n = cb_write_text_file(argv[2], text);
        free(text);
        if (n < 0) {
            fprintf(stderr, "cblender: cannot write %s\n", argv[2]);
            return 1;
        }
        printf("wrote studio scene to %s (%ld bytes)\n", argv[2], n);
        return 0;
    }
    if (strcmp(cmd, "info") == 0) {
        if (argc < 3) {
            fprintf(stderr, "usage: cblender info <scene.json>\n");
            return 2;
        }
        Scene s;
        if (!load_scene_or_die(&s, argv[2])) return 1;
        Runner *r = (Runner *)calloc(1, sizeof(Runner));
        if (r == NULL) {
            scene_destroy(&s);
            fprintf(stderr, "cblender: out of memory\n");
            return 1;
        }
        r->scene = s;
        r_print_info(r);
        free(r);
        return 0;
    }
    if (strcmp(cmd, "render") == 0 || strcmp(cmd, "viewport") == 0) {
        int is_render = strcmp(cmd, "render") == 0;
        CPLUS_NULLABLE const char *scene_path = NULL;
        CPLUS_NULLABLE const char *out_path = NULL;
        int w = is_render ? 800 : 960;
        int h = is_render ? 600 : 720;
        int samples = 1;
        int use_bvh = 1;
        int raster = 0;
        int grid = 1;
        int mode = CB_VIEW_SHADED;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
                w = atoi(argv[++i]);
            } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
                h = atoi(argv[++i]);
            } else if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc) {
                samples = atoi(argv[++i]);
            } else if (strcmp(argv[i], "--no-bvh") == 0) {
                use_bvh = 0;
            } else if (strcmp(argv[i], "--raster") == 0) {
                raster = 1;
            } else if (strcmp(argv[i], "--no-grid") == 0) {
                grid = 0;
            } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
                const char *mv = argv[++i];
                if (strcmp(mv, "wire") == 0) mode = CB_VIEW_WIRE;
                else if (strcmp(mv, "both") == 0) mode = CB_VIEW_BOTH;
                else if (strcmp(mv, "shaded") == 0) mode = CB_VIEW_SHADED;
                else {
                    fprintf(stderr, "cblender: --mode must be shaded|wire|both\n");
                    return 2;
                }
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "cblender: unknown option %s\n", argv[i]);
                return 2;
            } else if (scene_path == NULL) {
                scene_path = argv[i];
            } else if (out_path == NULL) {
                out_path = argv[i];
            } else {
                fprintf(stderr, "cblender: unexpected argument %s\n", argv[i]);
                return 2;
            }
        }
        if (scene_path == NULL || out_path == NULL) {
            fprintf(stderr, "usage: cblender %s <scene.json> <out.png> [options]\n", cmd);
            return 2;
        }
        if (w < 8 || w > 4096 || h < 8 || h > 4096) {
            fprintf(stderr, "cblender: size must be within 8..4096\n");
            return 2;
        }
        Scene s;
        if (!load_scene_or_die(&s, scene_path)) return 1;
        uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (px == NULL) {
            scene_destroy(&s);
            fprintf(stderr, "cblender: out of memory\n");
            return 1;
        }
        double t0 = cb_now_ms();
        if (is_render && !raster) {
            cb_raytrace(&s, w, h, samples, use_bvh, px);
        } else {
            CbView v;
            cb_view_default(&v);
            v.grid = grid;
            v.mode = mode;
            v.sel_obj = -1;
            cb_viewport(&s, &v, w, h, px);
        }
        double ms = cb_now_ms() - t0;
        int ok = cb_write_png(out_path, px, w, h);
        free(px);
        scene_destroy(&s);
        if (!ok) {
            fprintf(stderr, "cblender: cannot write %s\n", out_path != NULL ? out_path : "");
            return 1;
        }
        if (is_render && !raster) {
            printf("render %s %dx%d engine=%s samples=%d ms=%.1f\n", out_path, w, h, use_bvh ? "raytrace+bvh" : "raytrace", samples, ms);
        } else if (is_render) {
            printf("render %s %dx%d engine=raster ms=%.1f\n", out_path, w, h, ms);
        } else {
            printf("viewport %s %dx%d engine=raster mode=%s ms=%.1f\n", out_path, w, h, mode == CB_VIEW_WIRE ? "wire" : (mode == CB_VIEW_BOTH ? "both" : "shaded"), ms);
        }
        return 0;
    }
    if (strcmp(cmd, "export-obj") == 0) {
        CPLUS_NULLABLE const char *scene_path = NULL;
        CPLUS_NULLABLE const char *out_path = NULL;
        CPLUS_NULLABLE const char *obj_name = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--object") == 0 && i + 1 < argc) {
                obj_name = argv[++i];
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "cblender: unknown option %s\n", argv[i]);
                return 2;
            } else if (scene_path == NULL) {
                scene_path = argv[i];
            } else if (out_path == NULL) {
                out_path = argv[i];
            } else {
                fprintf(stderr, "cblender: unexpected argument %s\n", argv[i]);
                return 2;
            }
        }
        if (scene_path == NULL || out_path == NULL) {
            fprintf(stderr, "usage: cblender export-obj <scene.json> <out.obj> [--object NAME]\n");
            return 2;
        }
        Scene s;
        if (!load_scene_or_die(&s, scene_path)) return 1;
        int only = -1;
        if (obj_name != NULL) {
            only = scene_find_object(&s, obj_name);
            if (only < 0) {
                fprintf(stderr, "cblender: no object named %s\n", obj_name);
                scene_destroy(&s);
                return 1;
            }
        }
        int n = 0;
        int wok = cb_write_obj_file(&s, out_path, only, &n);
        scene_destroy(&s);
        if (!wok) {
            fprintf(stderr, "cblender: cannot write %s\n", out_path != NULL ? out_path : "");
            return 1;
        }
        printf("wrote %s (%d faces)\n", out_path, n);
        return 0;
    }
    if (strcmp(cmd, "import-obj") == 0) {
        CPLUS_NULLABLE const char *in_path = NULL;
        CPLUS_NULLABLE const char *out_path = NULL;
        CPLUS_NULLABLE const char *nm = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
                nm = argv[++i];
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "cblender: unknown option %s\n", argv[i]);
                return 2;
            } else if (in_path == NULL) {
                in_path = argv[i];
            } else if (out_path == NULL) {
                out_path = argv[i];
            } else {
                fprintf(stderr, "cblender: unexpected argument %s\n", argv[i]);
                return 2;
            }
        }
        if (in_path == NULL || out_path == NULL) {
            fprintf(stderr, "usage: cblender import-obj <in.obj> <out.json> [--name NAME]\n");
            return 2;
        }
        char *text = cb_read_file(in_path, NULL);
        if (text == NULL) {
            fprintf(stderr, "cblender: cannot read %s\n", in_path != NULL ? in_path : "");
            return 1;
        }
        Mesh m;
        ObjResult res;
        memset(&res, 0, sizeof(res));
        int ok = mesh_import_obj(&m, text, &res);
        free(text);
        if (!ok) {
            fprintf(stderr, "cblender: %s: %s\n", in_path != NULL ? in_path : "", res.error != NULL ? res.error : "");
            return 1;
        }
        Scene s;
        scene_init(&s);
        snprintf(s.name, sizeof(s.name), "imported");
        const char *name = nm != NULL ? nm : (res.name[0] != '\0' ? res.name : "Imported");
        int idx = scene_add_object(&s, name, &m);
        if (idx < 0) {
            mesh_free(&m);
            scene_destroy(&s);
            fprintf(stderr, "cblender: cannot add object\n");
            return 1;
        }
        s.cam.pos = v3(4.5f, 3.5f, 5.5f);
        s.cam.target = v3(0.0f, 0.0f, 0.0f);
        scene_add_light_dir(&s, v3(-0.4f, -1.0f, -0.3f), 1.0f, 0.97f, 0.92f, 1.1f);
        scene_add_light_point(&s, v3(4.0f, 3.0f, 4.0f), 0.5f, 0.6f, 1.0f, 12.0f);
        char *json = scene_to_json(&s);
        int faces = s.objs[idx].mesh.nf;
        int verts = s.objs[idx].mesh.nv;
        scene_destroy(&s);
        if (json == NULL) {
            fprintf(stderr, "cblender: out of memory\n");
            return 1;
        }
        long wn = cb_write_text_file(out_path, json);
        free(json);
        if (wn < 0) {
            fprintf(stderr, "cblender: cannot write %s\n", out_path != NULL ? out_path : "");
            return 1;
        }
        printf("imported %s: %d verts, %d faces -> %s\n", name, verts, faces, out_path);
        return 0;
    }
    if (strcmp(cmd, "script") == 0) {
        if (argc < 3) {
            fprintf(stderr, "usage: cblender script <file.cbs>\n");
            return 2;
        }
        return run_script_file(argv[2]);
    }
    if (strcmp(cmd, "bench") == 0) {
        int iters = 20;
        int bw = 960;
        int bh = 640;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) iters = atoi(argv[++i]);
            else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) bw = atoi(argv[++i]);
            else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) bh = atoi(argv[++i]);
        }
        return run_bench(iters, bw, bh);
    }
    fprintf(stderr, "cblender: unknown command '%s' (try --help)\n", cmd);
    return 2;
}
