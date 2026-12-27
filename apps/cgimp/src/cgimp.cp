/* cgimp - raster image editor in C+.
 *   - headless CLI: info, filter, resize, crop, rotate, flip, convert, new
 *   - interactive SDL3 GUI editor (cgimp gui [FILE])
 *   - --help / --version / --selftest
 */
#include "cgimp_doc.hp"
#include "cgimp_gui.hp"

static const char *CGIMP_HELP =
"cgimp - raster image editor (C+)\n"
"\n"
"Usage:\n"
"  cgimp gui [FILE] [--script SCRIPT] [--shot OUT.png] [--window WxH]\n"
"      Open the interactive SDL3 editor. Optional FILE is loaded on start.\n"
"      --script runs a scripted session (see README); --shot writes a PNG of\n"
"      the last rendered frame; --window sets the initial window size.\n"
"  cgimp info FILE [--json]\n"
"      Print format, dimensions, file size and channel statistics.\n"
"  cgimp filter <name> IN OUT [options]\n"
"      Headless filters: blur (--sigma S), sharpen (--amount A),\n"
"      levels (--black B --white W --gamma G), threshold (--level L),\n"
"      grayscale, invert, brightness (--delta D), contrast (--amount A).\n"
"  cgimp resize IN OUT (--width W | --height H | --scale S)\n"
"                    [--filter nearest|bilinear]\n"
"      Resize or scale an image. One of width/height keeps the aspect ratio.\n"
"  cgimp crop IN OUT --x X --y Y --width W --height H\n"
"      Cut a rectangular region out of the image.\n"
"  cgimp rotate IN OUT --angle DEG [--bg COLOR]\n"
"      Rotate clockwise by any angle (canvas grows to fit). --bg is the fill\n"
"      colour for uncovered corners (default transparent; JPEG flattens to white).\n"
"  cgimp flip IN OUT (--horizontal | --vertical)\n"
"      Mirror the image.\n"
"  cgimp convert IN OUT [--quality Q]\n"
"      Re-encode between PNG / JPEG / BMP (chosen by OUT's extension).\n"
"  cgimp new WxH OUT [--color COLOR] [--gradient FROM:TO [--vertical]]\n"
"      Create a blank canvas filled with a colour or a linear gradient.\n"
"  cgimp --selftest\n"
"      Run the built-in correctness checks (filters, geometry, history, IO).\n"
"  cgimp --version\n"
"      Print version information.\n"
"\n"
"Colours accept #rgb, #rrggbb, #rrggbbaa or names (red, white, transparent, ...).\n"
"Input formats: PNG, JPEG, BMP (stb_image). Output: PNG (alpha), JPEG/BMP (over white).\n";

static void cg_print_version(void) {
    printf("cgimp %s\n", CGIMP_VERSION);
    printf("toolchain: C+ 0.4.0-alpha (default safe mode), stb_image/stb_image_write (C ABI), GUI SDL3\n");
}

/* ---------------- option lookup helpers ---------------- */

static int cg_opt_str(int argc, char **argv, int start, const char *name, CPLUS_NULLABLE const char **out) {
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], name) == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cgimp: option %s needs a value\n", name);
                return -1;
            }
            *out = argv[i + 1];
            return 1;
        }
    }
    return 0;
}

static int cg_opt_flag(int argc, char **argv, int start, const char *name) {
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], name) == 0)
            return 1;
    }
    return 0;
}

/* Returns 1 when a recognised option was found (value parsed into *out),
 * 0 when absent, -1 when the value is malformed. */
static int cg_opt_int(int argc, char **argv, int start, const char *name, int *out) {
    CPLUS_NULLABLE const char *v = nullptr;
    int found = cg_opt_str(argc, argv, start, name, &v);
    if (found <= 0)
        return found;
    if (cg_parse_int(v, out) != 0) {
        fprintf(stderr, "cgimp: option %s expects an integer, got '%s'\n", name, v);
        return -1;
    }
    return 1;
}

static int cg_opt_double(int argc, char **argv, int start, const char *name, double *out) {
    CPLUS_NULLABLE const char *v = nullptr;
    int found = cg_opt_str(argc, argv, start, name, &v);
    if (found <= 0)
        return found;
    if (cg_parse_double(v, out) != 0) {
        fprintf(stderr, "cgimp: option %s expects a number, got '%s'\n", name, v);
        return -1;
    }
    return 1;
}

/* Rejects any token that starts with '-' other than the known options.  A
 * trailing '=' in the allowed list marks a value-taking option, whose value
 * token is skipped even when it starts with '-'. */
static int cg_unknown_option(int argc, char **argv, int start, const char *const *allowed, int nallowed) {
    for (int i = start; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == 0)
            continue;
        int ok = 0, takes = 0;
        for (int k = 0; k < nallowed; k++) {
            const char *al = allowed[k];
            size_t len = strlen(al);
            int is_val = len > 0 && al[len - 1] == '=';
            if (is_val) {
                if (strncmp(a, al, len - 1) == 0 && (a[len - 1] == 0 || a[len - 1] == '=')) {
                    ok = 1;
                    takes = 1;
                    break;
                }
            } else if (strcmp(a, al) == 0) {
                ok = 1;
                break;
            }
        }
        if (!ok) {
            fprintf(stderr, "cgimp: unknown option '%s' (try cgimp --help)\n", a);
            return -1;
        }
        if (takes)
            i++;
    }
    return 0;
}

static int cg_check_output_path(const char *path) {
    if (cg_format_from_path(path) == CG_FORMAT_UNKNOWN) {
        fprintf(stderr, "cgimp: unsupported output extension for '%s' (use .png, .jpg or .bmp)\n", path);
        return -1;
    }
    return 0;
}

static int cg_load_or_report(const char *path, CgImage *img) {
    char err[256];
    err[0] = 0;
    if (cg_load(path, img, err, sizeof(err)) != 0) {
        fprintf(stderr, "cgimp: %s\n", err);
        return -1;
    }
    return 0;
}

static int cg_save_or_report(const char *path, const CgImage *img, int quality) {
    char err[256];
    err[0] = 0;
    if (cg_save(path, img, quality, err, sizeof(err)) != 0) {
        fprintf(stderr, "cgimp: %s\n", err);
        return -1;
    }
    long bytes = cg_file_size(path);
    printf("cgimp: wrote %s (%dx%d, %ld bytes)\n", path, img->w, img->h, bytes);
    return 0;
}

static void cg_print_stats_json(const char *path, const CgImage *img) {
    CgStats s = cg_image_stats(img);
    int fmt = cg_sniff_format(path);
    long bytes = cg_file_size(path);
    printf("{\"file\":\"%s\",\"format\":\"%s\",\"width\":%d,\"height\":%d,\"bytes\":%ld,",
           path, cg_format_name(fmt), img->w, img->h, bytes);
    printf("\"mean\":{\"r\":%.2f,\"g\":%.2f,\"b\":%.2f,\"a\":%.2f,\"luma\":%.2f},",
           s.mean_r, s.mean_g, s.mean_b, s.mean_a, s.mean_luma);
    printf("\"min\":{\"r\":%d,\"g\":%d,\"b\":%d,\"a\":%d},",
           s.min_r, s.min_g, s.min_b, s.min_a);
    printf("\"max\":{\"r\":%d,\"g\":%d,\"b\":%d,\"a\":%d},",
           s.max_r, s.max_g, s.max_b, s.max_a);
    printf("\"opaque\":%d,\"transparent\":%d}\n", s.opaque_px, s.transparent_px);
}

static int cg_cmd_info(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "cgimp: info needs an input file\n");
        return 2;
    }
    const char *path = argv[2];
    int want_json = cg_opt_flag(argc, argv, 3, "--json");
    CgImage img;
    if (cg_load_or_report(path, &img) != 0)
        return 1;
    if (want_json != 0) {
        cg_print_stats_json(path, &img);
        cg_img_free(&img);
        return 0;
    }
    CgStats s = cg_image_stats(&img);
    int fmt = cg_sniff_format(path);
    long bytes = cg_file_size(path);
    long total = (long)img.w * (long)img.h;
    printf("file:        %s\n", path);
    printf("format:      %s\n", cg_format_name(fmt));
    printf("dimensions:  %d x %d\n", img.w, img.h);
    printf("file size:   %ld bytes\n", bytes);
    printf("decoded:     RGBA8 (%ld pixels, %ld bytes)\n", total, total * 4);
    printf("mean:        R %.1f  G %.1f  B %.1f  A %.1f  luma %.1f\n",
           s.mean_r, s.mean_g, s.mean_b, s.mean_a, s.mean_luma);
    printf("range:       R %d..%d  G %d..%d  B %d..%d  A %d..%d\n",
           s.min_r, s.max_r, s.min_g, s.max_g, s.min_b, s.max_b, s.min_a, s.max_a);
    printf("alpha:       %d opaque, %d transparent (%.1f%% transparent)\n",
           s.opaque_px, s.transparent_px, 100.0 * (double)s.transparent_px / (double)total);
    cg_img_free(&img);
    return 0;
}

static int cg_cmd_filter(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "cgimp: usage: cgimp filter <name> IN OUT [options]\n");
        return 2;
    }
    const char *name = argv[2];
    const char *in_path = argv[3];
    const char *out_path = argv[4];
    static const char *const allowed[] = {"--sigma=", "--amount=", "--black=", "--white=", "--gamma=", "--level=", "--delta=", "--help"};
    if (strcmp(name, "--help") == 0 || strcmp(in_path, "--help") == 0) {
        printf("filters: blur --sigma S | sharpen --amount A | levels --black B --white W --gamma G |\n");
        printf("         threshold --level L | grayscale | invert | brightness --delta D | contrast --amount A\n");
        return 0;
    }
    if (cg_unknown_option(argc, argv, 5, allowed, 8) != 0)
        return 2;
    if (cg_check_output_path(out_path) != 0)
        return 2;

    double sigma = 2.0, amount = 1.0, black = 0.0, white = 255.0, gamma = 1.0, level = 128.0, delta = 0.1;
    int rc;
    rc = cg_opt_double(argc, argv, 5, "--sigma", &sigma);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--amount", &amount);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--black", &black);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--white", &white);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--gamma", &gamma);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--level", &level);
    if (rc < 0) return 2;
    rc = cg_opt_double(argc, argv, 5, "--delta", &delta);
    if (rc < 0) return 2;

    CgImage img;
    if (cg_load_or_report(in_path, &img) != 0)
        return 1;

    if (strcmp(name, "blur") == 0) {
        if (sigma <= 0.0 || sigma > 100.0) {
            fprintf(stderr, "cgimp: blur --sigma must be in (0, 100], got %g\n", sigma);
            cg_img_free(&img);
            return 2;
        }
        cg_filter_blur(&img, sigma);
    } else if (strcmp(name, "sharpen") == 0) {
        if (amount <= 0.0 || amount > 20.0) {
            fprintf(stderr, "cgimp: sharpen --amount must be in (0, 20], got %g\n", amount);
            cg_img_free(&img);
            return 2;
        }
        cg_filter_sharpen(&img, amount);
    } else if (strcmp(name, "levels") == 0) {
        if (white <= black || gamma <= 0.0 || gamma > 100.0) {
            fprintf(stderr, "cgimp: levels needs white > black and gamma in (0, 100]\n");
            cg_img_free(&img);
            return 2;
        }
        cg_filter_levels(&img, black, white, gamma);
    } else if (strcmp(name, "threshold") == 0) {
        if (level < 0.0 || level > 255.0) {
            fprintf(stderr, "cgimp: threshold --level must be in [0, 255]\n");
            cg_img_free(&img);
            return 2;
        }
        cg_filter_threshold(&img, level);
    } else if (strcmp(name, "grayscale") == 0) {
        cg_filter_grayscale(&img);
    } else if (strcmp(name, "invert") == 0) {
        cg_filter_invert(&img);
    } else if (strcmp(name, "brightness") == 0) {
        if (delta < -1.0 || delta > 1.0) {
            fprintf(stderr, "cgimp: brightness --delta must be in [-1, 1]\n");
            cg_img_free(&img);
            return 2;
        }
        cg_filter_brightness(&img, delta);
    } else if (strcmp(name, "contrast") == 0) {
        double amt = amount;
        rc = cg_opt_double(argc, argv, 5, "--amount", &amt);
        if (amt < -1.0 || amt > 1.0) {
            fprintf(stderr, "cgimp: contrast --amount must be in [-1, 1]\n");
            cg_img_free(&img);
            return 2;
        }
        cg_filter_contrast(&img, amt);
    } else {
        fprintf(stderr, "cgimp: unknown filter '%s' (blur, sharpen, levels, threshold, grayscale, invert, brightness, contrast)\n", name);
        cg_img_free(&img);
        return 2;
    }
    int wrc = cg_save_or_report(out_path, &img, 90);
    cg_img_free(&img);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_resize(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp resize IN OUT (--width W | --height H | --scale S) [--filter nearest|bilinear]\n");
        return 2;
    }
    const char *in_path = argv[2];
    const char *out_path = argv[3];
    static const char *const allowed[] = {"--width=", "--height=", "--scale=", "--filter="};
    if (cg_unknown_option(argc, argv, 4, allowed, 4) != 0)
        return 2;
    if (cg_check_output_path(out_path) != 0)
        return 2;
    int w = 0, h = 0, has_w = 0, has_h = 0, has_s = 0;
    double scale = 1.0;
    int rc;
    rc = cg_opt_int(argc, argv, 4, "--width", &w);
    if (rc < 0) return 2;
    has_w = rc == 1;
    rc = cg_opt_int(argc, argv, 4, "--height", &h);
    if (rc < 0) return 2;
    has_h = rc == 1;
    rc = cg_opt_double(argc, argv, 4, "--scale", &scale);
    if (rc < 0) return 2;
    has_s = rc == 1;
    int mode = CG_FILTER_BILINEAR;
    CPLUS_NULLABLE const char *fmode = nullptr;
    if (cg_opt_str(argc, argv, 4, "--filter", &fmode) == 1) {
        if (strcmp(fmode, "nearest") == 0)
            mode = CG_FILTER_NEAREST;
        else if (strcmp(fmode, "bilinear") == 0)
            mode = CG_FILTER_BILINEAR;
        else {
            fprintf(stderr, "cgimp: unknown resize filter '%s' (nearest, bilinear)\n", fmode);
            return 2;
        }
    }
    if ((has_w + has_h + has_s) == 0) {
        fprintf(stderr, "cgimp: resize needs --width, --height or --scale\n");
        return 2;
    }
    if (has_s && (has_w || has_h)) {
        fprintf(stderr, "cgimp: --scale cannot be combined with --width/--height\n");
        return 2;
    }
    if ((has_w && w <= 0) || (has_h && h <= 0) || (has_s && scale <= 0.0)) {
        fprintf(stderr, "cgimp: resize dimensions/scale must be positive\n");
        return 2;
    }
    CgImage img;
    if (cg_load_or_report(in_path, &img) != 0)
        return 1;
    CgImage out;
    int nw, nh;
    if (has_s) {
        out = cg_scale(&img, scale, scale, mode);
    } else {
        if (has_w && has_h) {
            nw = w;
            nh = h;
        } else if (has_w) {
            nw = w;
            nh = (int)floor((double)img.h * (double)w / (double)img.w + 0.5);
        } else {
            nh = h;
            nw = (int)floor((double)img.w * (double)h / (double)img.h + 0.5);
        }
        if (nw < 1) nw = 1;
        if (nh < 1) nh = 1;
        if (nw > 32768 || nh > 32768) {
            fprintf(stderr, "cgimp: resize target %dx%d is too large\n", nw, nh);
            cg_img_free(&img);
            return 2;
        }
        out = cg_resize(&img, nw, nh, mode);
    }
    cg_img_free(&img);
    if (!cg_img_valid(&out)) {
        fprintf(stderr, "cgimp: resize failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(out_path, &out, 90);
    cg_img_free(&out);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_crop(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp crop IN OUT --x X --y Y --width W --height H\n");
        return 2;
    }
    static const char *const allowed[] = {"--x=", "--y=", "--width=", "--height="};
    if (cg_unknown_option(argc, argv, 4, allowed, 4) != 0)
        return 2;
    if (cg_check_output_path(argv[3]) != 0)
        return 2;
    int x = 0, y = 0, w = 0, h = 0;
    int rc;
    if (cg_opt_int(argc, argv, 4, "--x", &x) < 0) return 2;
    if (cg_opt_int(argc, argv, 4, "--y", &y) < 0) return 2;
    rc = cg_opt_int(argc, argv, 4, "--width", &w);
    if (rc != 1) {
        fprintf(stderr, "cgimp: crop needs --width\n");
        return 2;
    }
    rc = cg_opt_int(argc, argv, 4, "--height", &h);
    if (rc != 1) {
        fprintf(stderr, "cgimp: crop needs --height\n");
        return 2;
    }
    if (w <= 0 || h <= 0 || x < 0 || y < 0) {
        fprintf(stderr, "cgimp: crop rectangle must be positive and inside the image\n");
        return 2;
    }
    CgImage img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out;
    if (cg_crop(&img, x, y, w, h, &out) != 0) {
        fprintf(stderr, "cgimp: crop %dx%d+%d+%d is outside the %dx%d image\n", w, h, x, y, img.w, img.h);
        cg_img_free(&img);
        return 2;
    }
    cg_img_free(&img);
    int wrc = cg_save_or_report(argv[3], &out, 90);
    cg_img_free(&out);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_rotate(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp rotate IN OUT --angle DEG [--bg COLOR]\n");
        return 2;
    }
    static const char *const allowed[] = {"--angle=", "--bg="};
    if (cg_unknown_option(argc, argv, 4, allowed, 2) != 0)
        return 2;
    if (cg_check_output_path(argv[3]) != 0)
        return 2;
    double angle = 0.0;
    if (cg_opt_double(argc, argv, 4, "--angle", &angle) != 1) {
        fprintf(stderr, "cgimp: rotate needs --angle DEG\n");
        return 2;
    }
    CgRgba bg = cg_rgba(0, 0, 0, 0);
    CPLUS_NULLABLE const char *bgs = nullptr;
    if (cg_opt_str(argc, argv, 4, "--bg", &bgs) == 1) {
        if (cg_parse_color(bgs, &bg) != 0) {
            fprintf(stderr, "cgimp: invalid colour '%s'\n", bgs);
            return 2;
        }
    }
    CgImage img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out = cg_rotate(&img, angle, bg);
    cg_img_free(&img);
    if (!cg_img_valid(&out)) {
        fprintf(stderr, "cgimp: rotate failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(argv[3], &out, 90);
    cg_img_free(&out);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_flip(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp flip IN OUT (--horizontal | --vertical)\n");
        return 2;
    }
    static const char *const allowed[] = {"--horizontal", "--vertical"};
    if (cg_unknown_option(argc, argv, 4, allowed, 2) != 0)
        return 2;
    if (cg_check_output_path(argv[3]) != 0)
        return 2;
    int horiz = cg_opt_flag(argc, argv, 4, "--horizontal");
    int vert = cg_opt_flag(argc, argv, 4, "--vertical");
    if (horiz == vert) {
        fprintf(stderr, "cgimp: flip needs exactly one of --horizontal or --vertical\n");
        return 2;
    }
    CgImage img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out = cg_flip(&img, horiz);
    cg_img_free(&img);
    if (!cg_img_valid(&out)) {
        fprintf(stderr, "cgimp: flip failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(argv[3], &out, 90);
    cg_img_free(&out);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_convert(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp convert IN OUT [--quality Q]\n");
        return 2;
    }
    static const char *const allowed[] = {"--quality="};
    if (cg_unknown_option(argc, argv, 4, allowed, 1) != 0)
        return 2;
    int quality = 90;
    int rc = cg_opt_int(argc, argv, 4, "--quality", &quality);
    if (rc < 0) return 2;
    if (quality < 1 || quality > 100) {
        fprintf(stderr, "cgimp: --quality must be in 1..100\n");
        return 2;
    }
    if (cg_check_output_path(argv[3]) != 0)
        return 2;
    CgImage img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    int wrc = cg_save_or_report(argv[3], &img, quality);
    cg_img_free(&img);
    return wrc == 0 ? 0 : 1;
}

static int cg_cmd_new(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "cgimp: usage: cgimp new WxH OUT [--color COLOR] [--gradient FROM:TO [--vertical]]\n");
        return 2;
    }
    const char *spec = argv[2];
    const char *out_path = argv[3];
    static const char *const allowed[] = {"--color=", "--gradient=", "--vertical"};
    if (cg_unknown_option(argc, argv, 4, allowed, 3) != 0)
        return 2;
    if (cg_check_output_path(out_path) != 0)
        return 2;
    CPLUS_NULLABLE const char *xpos = strchr(spec, 'x');
    if (xpos == nullptr)
        xpos = strchr(spec, 'X');
    if (xpos == nullptr) {
        fprintf(stderr, "cgimp: new expects WxH (e.g. 800x600)\n");
        return 2;
    }
    char wbuf[32];
    size_t wl = (size_t)(xpos - spec);
    if (wl == 0 || wl >= sizeof(wbuf)) {
        fprintf(stderr, "cgimp: new expects WxH (e.g. 800x600)\n");
        return 2;
    }
    memcpy(wbuf, spec, wl);
    wbuf[wl] = 0;
    int w = 0, h = 0;
    if (cg_parse_int(wbuf, &w) != 0 || cg_parse_int(xpos + 1, &h) != 0 || w <= 0 || h <= 0) {
        fprintf(stderr, "cgimp: new expects positive WxH (e.g. 800x600)\n");
        return 2;
    }
    if (w > 8192 || h > 8192) {
        fprintf(stderr, "cgimp: new limits canvases to 8192x8192\n");
        return 2;
    }
    CgRgba color = cg_rgba(255, 255, 255, 255);
    CPLUS_NULLABLE const char *cs = nullptr;
    if (cg_opt_str(argc, argv, 4, "--color", &cs) == 1) {
        if (cg_parse_color(cs, &color) != 0) {
            fprintf(stderr, "cgimp: invalid colour '%s'\n", cs);
            return 2;
        }
    }
    CPLUS_NULLABLE const char *gs = nullptr;
    CgRgba from = color, to = color;
    int has_gradient = 0;
    if (cg_opt_str(argc, argv, 4, "--gradient", &gs) == 1) {
        const char *colon = strchr(gs, ':');
        if (colon == nullptr) {
            fprintf(stderr, "cgimp: --gradient expects FROM:TO (e.g. ff0000:0000ff)\n");
            return 2;
        }
        char abuf[64];
        size_t al = (size_t)(colon - gs);
        if (al == 0 || al >= sizeof(abuf)) {
            fprintf(stderr, "cgimp: --gradient expects FROM:TO\n");
            return 2;
        }
        memcpy(abuf, gs, al);
        abuf[al] = 0;
        if (cg_parse_color(abuf, &from) != 0 || cg_parse_color(colon + 1, &to) != 0) {
            fprintf(stderr, "cgimp: invalid gradient colour in '%s'\n", gs);
            return 2;
        }
        has_gradient = 1;
    }
    int vertical = cg_opt_flag(argc, argv, 4, "--vertical");
    CgImage img = cg_img_new(w, h);
    if (!cg_img_valid(&img)) {
        fprintf(stderr, "cgimp: out of memory creating %dx%d canvas\n", w, h);
        return 1;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            CgRgba c = color;
            if (has_gradient) {
                double t = vertical ? ((double)y + 0.5) / (double)h : ((double)x + 0.5) / (double)w;
                c.r = cg_clamp_u8((double)from.r + ((double)to.r - (double)from.r) * t);
                c.g = cg_clamp_u8((double)from.g + ((double)to.g - (double)from.g) * t);
                c.b = cg_clamp_u8((double)from.b + ((double)to.b - (double)from.b) * t);
                c.a = cg_clamp_u8((double)from.a + ((double)to.a - (double)from.a) * t);
            }
            cg_set_px(&img, x, y, c);
        }
    }
    int wrc = cg_save_or_report(out_path, &img, 90);
    cg_img_free(&img);
    return wrc == 0 ? 0 : 1;
}

/* ---------------- --selftest ---------------- */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void cg_chk(int cond, const char *name, const char *detail) {
    if (cond) {
        g_st_pass++;
        printf("  [ok]   %s\n", name);
    } else {
        g_st_fail++;
        printf("  [FAIL] %s%s%s\n", name, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
    }
}

static int cg_near_i(int a, int b, int tol) {
    int d = a - b;
    if (d < 0) d = -d;
    return d <= tol;
}

static void cg_selftest_suite(void) {
    char tmpdir[256];
    snprintf(tmpdir, sizeof(tmpdir), "/tmp/cgimp_selftest_%ld", (long)getpid());

    /* colours */
    CgRgba c;
    cg_chk(cg_parse_color("#ff8000", &c) == 0 && c.r == 255 && c.g == 128 && c.b == 0 && c.a == 255, "colour: parse #rrggbb", "wrong channels");
    cg_chk(cg_parse_color("#0f8", &c) == 0 && c.r == 0 && c.g == 255 && c.b == 136 && c.a == 255, "colour: parse #rgb short form", "wrong channels");
    cg_chk(cg_parse_color("red", &c) == 0 && c.r == 255 && c.g == 0 && c.b == 0, "colour: named colour", "wrong channels");
    cg_chk(cg_parse_color("#12345", &c) != 0 && cg_parse_color("zzz", &c) != 0, "colour: reject malformed", "accepted bad input");
    cg_chk(cg_parse_color("#11223344", &c) == 0 && c.a == 0x44, "colour: parse alpha", "alpha wrong");
    int iv = 0;
    double dv;
    cg_chk(cg_parse_int("42", &iv) == 0 && iv == 42 && cg_parse_int("4x", &iv) != 0, "numbers: integer parse/reject", "bad");
    cg_chk(cg_parse_double("2.5", &dv) == 0 && cg_parse_double("", &dv) != 0, "numbers: double parse/reject", "bad");

    /* base image ops */
    CgImage im = cg_img_new_fill(8, 8, cg_rgba(10, 20, 30, 255));
    cg_chk(cg_img_valid(&im) && im.w == 8 && im.h == 8 && cg_get_px(&im, 3, 4).g == 20, "image: create and fill", "pixel wrong");
    cg_set_px(&im, 1, 1, cg_rgba(200, 0, 0, 255));
    cg_chk(cg_get_px(&im, 1, 1).r == 200 && cg_get_px(&im, 7, 7).r == 10, "image: set pixel", "pixel wrong");
    cg_chk(cg_get_px(&im, -1, 0).a == 0 && cg_get_px(&im, 8, 8).a == 0, "image: out-of-range read is empty", "not empty");

    CgRgba over = cg_over_rgba(cg_rgba(0, 0, 0, 255), cg_rgba(255, 255, 255, 255), 0.5);
    cg_chk(cg_near_i(over.r, 128, 1) && over.a == 255, "blend: 50% white over black is mid grey", "wrong result");
    CgRgba over2 = cg_over_rgba(cg_rgba(0, 0, 0, 0), cg_rgba(200, 100, 50, 255), 1.0);
    cg_chk(over2.r == 200 && over2.g == 100 && over2.b == 50 && over2.a == 255, "blend: opaque over transparent", "wrong result");
    CgRgba over3 = cg_over_rgba(cg_rgba(255, 0, 0, 255), cg_rgba(0, 0, 255, 0), 1.0);
    cg_chk(over3.r == 255 && over3.a == 255, "blend: transparent source keeps destination", "wrong result");

    /* filters */
    CgImage flat = cg_img_new_fill(16, 16, cg_rgba(90, 90, 90, 255));
    cg_filter_blur(&flat, 2.0);
    cg_chk(cg_get_px(&flat, 8, 8).r == 90 && cg_get_px(&flat, 0, 0).r == 90, "blur: constant image stays constant", "edge or centre changed");
    cg_img_free(&flat);

    CgImage impulse = cg_img_new_fill(9, 9, cg_rgba(0, 0, 0, 255));
    cg_set_px(&impulse, 4, 4, cg_rgba(255, 255, 255, 255));
    CgImage blurred0 = cg_img_blur(&impulse, 1.0);
    CgRgba bc = cg_get_px(&blurred0, 4, 4);
    CgRgba bn = cg_get_px(&blurred0, 5, 4);
    cg_chk(bc.r > 20 && bc.r < 120 && bn.r > 0 && bn.r < bc.r, "blur: impulse spreads symmetrically", "kernel wrong");
    cg_chk(cg_get_px(&blurred0, 0, 0).r == 0, "blur: far corner stays black", "leak");
    cg_img_free(&blurred0);
    cg_img_free(&impulse);

    CgImage sharp = cg_img_new_fill(8, 8, cg_rgba(100, 100, 100, 255));
    cg_set_px(&sharp, 4, 4, cg_rgba(200, 200, 200, 255));
    CgImage sharp_before = cg_img_copy(&sharp);
    cg_filter_sharpen(&sharp, 1.0);
    cg_chk(cg_get_px(&sharp, 4, 4).r > 200, "sharpen: bright centre increases", "no boost");
    cg_chk(cg_get_px(&sharp, 0, 0).r == 100, "sharpen: flat area unchanged", "changed flat area");
    cg_img_free(&sharp);
    cg_img_free(&sharp_before);

    CgImage lv = cg_img_new_fill(4, 1, cg_rgba(128, 0, 255, 255));
    cg_set_px(&lv, 1, 0, cg_rgba(64, 128, 192, 255));
    cg_filter_levels(&lv, 0, 255, 1.0);
    cg_chk(cg_get_px(&lv, 0, 0).r == 128 && cg_get_px(&lv, 1, 0).g == 128, "levels: identity (gamma 1)", "changed pixels");
    cg_filter_levels(&lv, 64, 192, 1.0);
    cg_chk(cg_get_px(&lv, 1, 0).g == 128 && cg_get_px(&lv, 0, 0).r == 128 && cg_get_px(&lv, 0, 0).b == 255, "levels: black/white stretch", "wrong mapping");
    cg_filter_levels(&lv, 0, 255, 2.0);
    cg_chk(cg_near_i(cg_get_px(&lv, 1, 0).g, 180, 1), "levels: gamma 2 brightens midtones (128 -> 180)", "wrong gamma");
    cg_img_free(&lv);

    CgImage th = cg_img_new_fill(4, 1, cg_rgba(200, 200, 200, 255));
    cg_set_px(&th, 1, 0, cg_rgba(100, 100, 100, 255));
    cg_set_px(&th, 2, 0, cg_rgba(128, 128, 128, 255));
    cg_filter_threshold(&th, 127.0);
    cg_chk(cg_get_px(&th, 0, 0).r == 255 && cg_get_px(&th, 1, 0).r == 0 && cg_get_px(&th, 2, 0).r == 255,
           "threshold: luma >= level becomes white, below becomes black", "wrong side of threshold");
    cg_img_free(&th);

    CgImage gs = cg_img_new_fill(2, 1, cg_rgba(255, 0, 0, 255));
    cg_set_px(&gs, 1, 0, cg_rgba(0, 255, 0, 255));
    cg_filter_grayscale(&gs);
    cg_chk(cg_near_i(cg_get_px(&gs, 0, 0).r, 76, 1) && cg_near_i(cg_get_px(&gs, 1, 0).r, 150, 1),
           "grayscale: BT.601 luma of pure red/green", "wrong luma");
    cg_filter_invert(&gs);
    cg_chk(cg_near_i(cg_get_px(&gs, 0, 0).r, 179, 1), "invert: 76 -> 179", "wrong invert");
    cg_img_free(&gs);

    CgImage br = cg_img_new_fill(1, 1, cg_rgba(100, 100, 100, 255));
    cg_filter_brightness(&br, 0.5);
    cg_chk(cg_get_px(&br, 0, 0).r == 228, "brightness: +0.5 adds 127.5", "wrong result");
    cg_filter_contrast(&br, 0.0);
    cg_chk(cg_get_px(&br, 0, 0).r == 228, "contrast: zero amount is identity", "changed");
    cg_img_free(&br);

    /* geometry */
    CgImage small = cg_img_new_fill(2, 2, cg_rgba(0, 0, 0, 255));
    cg_set_px(&small, 0, 0, cg_rgba(255, 0, 0, 255));
    cg_set_px(&small, 1, 0, cg_rgba(0, 255, 0, 255));
    cg_set_px(&small, 0, 1, cg_rgba(0, 0, 255, 255));
    cg_set_px(&small, 1, 1, cg_rgba(255, 255, 255, 255));
    CgImage up = cg_resize(&small, 4, 4, CG_FILTER_NEAREST);
    cg_chk(cg_img_valid(&up) && up.w == 4 && up.h == 4 && cg_get_px(&up, 0, 0).r == 255 && cg_get_px(&up, 1, 1).r == 255 &&
           cg_get_px(&up, 2, 0).g == 255 && cg_get_px(&up, 0, 2).b == 255,
           "resize: nearest 2x duplicates pixels", "mapping wrong");
    cg_img_free(&up);
    CgImage down = cg_resize(&small, 1, 1, CG_FILTER_BILINEAR);
    CgRgba dc = cg_get_px(&down, 0, 0);
    cg_chk(cg_img_valid(&down) && cg_near_i(dc.r, 128, 2) && cg_near_i(dc.g, 128, 2) && cg_near_i(dc.b, 128, 2),
           "resize: bilinear 2x2 -> 1x1 averages corners", "wrong average");
    cg_img_free(&down);
    CgImage sc = cg_scale(&small, 1.5, 2.0, CG_FILTER_BILINEAR);
    cg_chk(cg_img_valid(&sc) && sc.w == 3 && sc.h == 4, "scale: fractional factors round to nearest pixel", "wrong dims");
    cg_img_free(&sc);

    CgImage cc;
    cg_chk(cg_crop(&small, 1, 0, 1, 2, &cc) == 0 && cc.w == 1 && cc.h == 2 && cg_get_px(&cc, 0, 0).g == 255 && cg_get_px(&cc, 0, 1).a == 255,
           "crop: extracts the right column", "wrong pixels");
    cg_img_free(&cc);
    cg_chk(cg_crop(&small, 1, 1, 2, 2, &cc) != 0, "crop: out-of-bounds rectangle rejected", "accepted");

    CgImage r90 = cg_rotate(&small, 90.0, cg_rgba(0, 0, 0, 0));
    cg_chk(r90.w == 2 && r90.h == 2 && cg_get_px(&r90, 1, 0).r == 255 && cg_get_px(&r90, 1, 0).g == 0 &&
           cg_get_px(&r90, 0, 0).b == 255 && cg_get_px(&r90, 1, 1).g == 255 &&
           cg_get_px(&r90, 0, 1).r == 255 && cg_get_px(&r90, 0, 1).g == 255,
           "rotate: 90 degrees clockwise is exact", "pixel mapping wrong");
    cg_img_free(&r90);
    CgImage r180 = cg_rotate(&small, 180.0, cg_rgba(0, 0, 0, 0));
    cg_chk(cg_get_px(&r180, 1, 1).r == 255 && cg_get_px(&r180, 1, 1).g == 0 && cg_get_px(&r180, 0, 0).r == 255 &&
           cg_get_px(&r180, 0, 0).g == 255,
           "rotate: 180 degrees swaps corners", "pixel mapping wrong");
    cg_img_free(&r180);
    CgImage r270 = cg_rotate(&small, 270.0, cg_rgba(0, 0, 0, 0));
    cg_chk(cg_get_px(&r270, 0, 1).r == 255 && cg_get_px(&r270, 0, 1).g == 0 && cg_get_px(&r270, 0, 0).g == 255 &&
           cg_get_px(&r270, 1, 1).b == 255 && cg_get_px(&r270, 1, 0).a == 255 && cg_get_px(&r270, 1, 0).r == 255 &&
           cg_get_px(&r270, 1, 0).g == 255,
           "rotate: 270 degrees is three clockwise quarter turns", "pixel mapping wrong");
    cg_img_free(&r270);
    CgImage big = cg_img_new_fill(21, 11, cg_rgba(10, 20, 30, 255));
    cg_set_px(&big, 10, 5, cg_rgba(255, 255, 255, 255));
    CgImage r45 = cg_rotate(&big, 45.0, cg_rgba(0, 0, 0, 0));
    cg_chk(r45.w > big.w && r45.h > big.h && cg_get_px(&r45, r45.w / 2, r45.h / 2).r > 200,
           "rotate: 45 degrees grows the canvas and keeps the centre", "wrong result");
    cg_img_free(&r45);
    cg_img_free(&big);
    CgImage fh = cg_flip(&small, 1);
    cg_chk(cg_get_px(&fh, 1, 0).r == 255 && cg_get_px(&fh, 0, 0).g == 255, "flip: horizontal mirrors columns", "wrong");
    cg_img_free(&fh);
    CgImage fv = cg_flip(&small, 0);
    cg_chk(cg_get_px(&fv, 0, 1).r == 255 && cg_get_px(&fv, 0, 0).b == 255, "flip: vertical mirrors rows", "wrong");
    cg_img_free(&fv);
    cg_img_free(&small);

    /* selection */
    unsigned char *m = cg_mask_calloc(10, 10);
    cg_mask_fill_rect(m, 10, 10, 2, 3, 4, 2, 255);
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    cg_chk(cg_mask_count(m, 10, 10) == 8 && cg_mask_bbox(m, 10, 10, &bx0, &by0, &bx1, &by1) &&
           bx0 == 2 && by0 == 3 && bx1 == 5 && by1 == 4, "selection: rectangle mask covers exact pixels", "mask wrong");
    cg_mask_invert(m, 10, 10);
    cg_chk(cg_mask_count(m, 10, 10) == 92, "selection: invert complements the mask", "wrong count");
    memset(m, 0, 100);
    double px_[3] = {0.5, 9.5, 0.5};
    double py_[3] = {0.5, 0.5, 9.5};
    cg_mask_fill_polygon(m, 10, 10, px_, py_, 3, 255);
    int tri = (int)cg_mask_count(m, 10, 10);
    cg_chk(tri == 54, "selection: lasso polygon rasterises a right triangle (54 px)", "wrong area");
    cg_chk(m[0] != 0 && m[99] == 0, "selection: polygon interior/exterior correct", "wrong pixels");
    free(m);

    /* flood fill + strokes */
    CgImage ff = cg_img_new_fill(8, 8, cg_rgba(255, 255, 255, 255));
    for (int y = 0; y < 8; y++)
        cg_set_px(&ff, 3, y, cg_rgba(0, 0, 0, 255));
    int filled = cg_flood_fill(&ff, 0, 0, cg_rgba(255, 0, 0, 255), 0, nullptr);
    cg_chk(filled == 24 && cg_get_px(&ff, 0, 0).r == 255 && cg_get_px(&ff, 0, 0).g == 0 &&
           cg_get_px(&ff, 3, 0).r == 0 && cg_get_px(&ff, 3, 0).g == 0 && cg_get_px(&ff, 7, 7).g == 255,
           "fill: bounded region fills 24 pixels, wall blocks", "wrong region");
    cg_chk(cg_flood_fill(&ff, -1, 0, cg_rgba(0, 0, 0, 255), 0, nullptr) == -1,
           "fill: out-of-bounds seed rejected", "accepted");
    cg_img_free(&ff);

    CgImage st_im = cg_img_new_fill(16, 16, cg_rgba(0, 0, 0, 0));
    CgStroke st;
    memset(&st, 0, sizeof(st));
    cg_stroke_begin(&st, &st_im);
    cg_stroke_dab(&st, &st_im, 8.0, 8.0, 1.0, 0, cg_rgba(255, 0, 0, 255), 0, nullptr);
    cg_chk(cg_get_px(&st_im, 8, 8).r == 255 && cg_get_px(&st_im, 8, 8).a == 255 && cg_get_px(&st_im, 7, 8).a == 0,
           "pencil: 1px dab paints exactly one pixel", "wrong coverage");
    cg_stroke_free(&st);
    memset(&st, 0, sizeof(st));
    cg_stroke_begin(&st, &st_im);
    cg_stroke_segment(&st, &st_im, 2.0, 2.0, 12.0, 2.0, 6.0, 1, cg_rgba(0, 255, 0, 255), 0, nullptr);
    CgRgba edge = cg_get_px(&st_im, 7, 5);
    cg_chk(cg_get_px(&st_im, 7, 2).g == 255 && cg_get_px(&st_im, 7, 2).a == 255 && edge.g == 255 &&
           edge.a > 80 && edge.a < 200 && cg_get_px(&st_im, 7, 6).a == 0,
           "brush: soft segment paints centre fully and edges partially", "soft edge wrong");
    cg_stroke_free(&st);
    memset(&st, 0, sizeof(st));
    cg_stroke_begin(&st, &st_im);
    cg_stroke_dab(&st, &st_im, 8.0, 8.0, 4.0, 1, cg_rgba(0, 0, 0, 255), 1, nullptr);
    cg_chk(cg_get_px(&st_im, 8, 8).a == 0 && cg_get_px(&st_im, 7, 2).g == 255 && cg_get_px(&st_im, 7, 6).a == 0,
           "eraser: clears inside the brush only", "erase wrong");
    cg_stroke_free(&st);
    cg_img_free(&st_im);

    /* document layers / compositing */
    CPLUS_NULLABLE CgDoc *doc = cg_doc_new(4, 4, cg_rgba(0, 0, 0, 255));
    cg_chk(doc != nullptr && doc->n == 1 && doc->w == 4, "doc: new document has one layer", "bad doc");
    int at = cg_doc_add_layer(doc, "Top");
    cg_chk(at == 1 && doc->n == 2 && doc->active == 1, "doc: add layer above the active one", "bad layer");
    CPLUS_NULLABLE CgLayer *top = cg_doc_active_layer(doc);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            cg_set_px(&top->img, x, y, cg_rgba(255, 255, 255, 255));
    top->opacity = 0.5;
    cg_set_px(&top->img, 2, 2, cg_rgba(255, 0, 0, 255));
    CgImage comp;
    cg_doc_render(doc, &comp);
    cg_chk(cg_near_i(cg_get_px(&comp, 0, 0).r, 128, 1) && cg_near_i(cg_get_px(&comp, 2, 2).r, 128, 1) &&
           cg_get_px(&comp, 2, 2).g == 0 && cg_get_px(&comp, 2, 2).a == 255,
           "doc: render composites 50% top layer over black", "wrong composite");
    top = &doc->layers[1];
    top->visible = 0;
    cg_img_free(&comp);
    cg_doc_render(doc, &comp);
    cg_chk(cg_get_px(&comp, 0, 0).r == 0, "doc: hidden layer is skipped in render", "hidden layer drawn");
    cg_img_free(&comp);
    top = &doc->layers[1];
    top->visible = 1;
    top->blend = CG_BLEND_MULTIPLY;
    top->opacity = 1.0;
    cg_set_px(&top->img, 0, 0, cg_rgba(128, 128, 128, 255));
    cg_doc_render(doc, &comp);
    cg_chk(cg_get_px(&comp, 0, 0).r == 0, "doc: multiply over black stays black", "blend wrong");
    cg_img_free(&comp);
    top = &doc->layers[1];
    top->blend = CG_BLEND_NORMAL;
    top->opacity = 0.5;
    cg_chk(cg_doc_merge_down(doc) == 0 && doc->n == 1 && cg_near_i(cg_get_px(&doc->layers[0].img, 1, 1).r, 128, 1) &&
           cg_near_i(cg_get_px(&doc->layers[0].img, 0, 0).r, 64, 1),
           "doc: merge down flattens the top layer", "merge wrong");
    int dup = cg_doc_duplicate_layer(doc);
    cg_chk(dup == 1 && doc->n == 2 && strstr(doc->layers[1].name, "copy") != nullptr, "doc: duplicate layer", "dup failed");
    cg_chk(cg_doc_move_layer(doc, -1) == 1 && doc->active == 0, "doc: move layer down", "move failed");
    cg_chk(cg_doc_delete_layer(doc) == 0 && doc->n == 1, "doc: delete layer", "delete failed");
    cg_chk(cg_doc_delete_layer(doc) != 0, "doc: last layer cannot be deleted", "deleted last layer");
    doc->sel = cg_mask_calloc(doc->w, doc->h);
    cg_mask_fill_rect(doc->sel, doc->w, doc->h, 0, 0, 2, 4, 255);
    unsigned char pre_in = cg_get_px(&doc->layers[0].img, 0, 0).r;
    unsigned char pre_out = cg_get_px(&doc->layers[0].img, 3, 0).r;
    cg_doc_fx_layer(&doc->layers[0].img, CG_FX_INVERT, 0, 0, 0, doc->sel);
    cg_chk(cg_get_px(&doc->layers[0].img, 0, 0).r == (unsigned char)(255 - pre_in) &&
           cg_get_px(&doc->layers[0].img, 3, 0).r == pre_out,
           "doc: filter honours the selection mask", "mask ignored");
    cg_doc_sel_none(doc);
    cg_doc_resize(doc, 8, 8, CG_FILTER_NEAREST);
    cg_chk(doc->w == 8 && doc->h == 8 && doc->layers[0].img.w == 8, "doc: resize resizes every layer", "resize failed");
    cg_chk(cg_doc_crop(doc, 2, 2, 4, 4) == 0 && doc->w == 4 && doc->h == 4, "doc: crop cuts the canvas", "crop failed");
    cg_chk(cg_doc_crop(doc, 3, 3, 4, 4) != 0, "doc: crop past the edge rejected", "accepted");
    cg_doc_rotate(doc, 90.0, cg_rgba(0, 0, 0, 0));
    cg_chk(doc->w == 4 && doc->h == 4, "doc: rotate 90 keeps a square square", "wrong dims");

    /* history */
    CgHist hist;
    cg_hist_init(&hist, doc, 8);
    cg_chk(!cg_hist_can_undo(&hist) && !cg_hist_can_redo(&hist) && hist.n == 1, "history: starts empty", "bad init");
    cg_doc_fx_layer(&doc->layers[0].img, CG_FX_GRAYSCALE, 0, 0, 0, nullptr);
    cg_hist_commit(&hist, doc, "Grayscale");
    cg_doc_fx_layer(&doc->layers[0].img, CG_FX_INVERT, 0, 0, 0, nullptr);
    cg_hist_commit(&hist, doc, "Invert");
    cg_chk(hist.n == 3 && cg_hist_can_undo(&hist) && !cg_hist_can_redo(&hist) && strcmp(cg_hist_undo_label(&hist), "Invert") == 0,
           "history: commits record labels", "bad stack");
    unsigned char before = cg_get_px(&doc->layers[0].img, 1, 1).r;
    CPLUS_NULLABLE CgDoc *prev_state = cg_hist_undo(&hist);
    cg_chk(prev_state != nullptr && cg_hist_redo_label(&hist)[0] != 0, "history: undo returns a previous state", "undo failed");
    cg_chk(cg_get_px(&prev_state->layers[0].img, 1, 1).r == (unsigned char)(255 - before), "history: undo restores the prior pixels", "pixels wrong");
    CPLUS_NULLABLE CgDoc *next_state = cg_hist_redo(&hist);
    cg_chk(next_state != nullptr && cg_get_px(&next_state->layers[0].img, 1, 1).r == before, "history: redo reapplies the pixels", "pixels wrong");
    cg_doc_free(prev_state);
    cg_doc_free(next_state);
    CPLUS_NULLABLE CgDoc *first = cg_hist_undo(&hist);
    cg_hist_commit(&hist, first, "Branch");
    cg_chk(hist.n == 3 && !cg_hist_can_redo(&hist), "history: new edit truncates the redo branch", "redo survived");
    cg_hist_free(&hist);
    cg_doc_free(first);
    cg_doc_free(doc);

    /* file IO round trips (PNG lossless, BMP lossless, JPEG lossy) */
    mkdir(tmpdir, 0700);
    CgImage art = cg_img_new(23, 17);
    for (int y = 0; y < 17; y++) {
        for (int x = 0; x < 23; x++) {
            cg_set_px(&art, x, y, cg_rgba((unsigned char)(x * 11), (unsigned char)(y * 15), (unsigned char)(((x + y) * 7) % 256), (unsigned char)(200 + (x % 2) * 55)));
        }
    }
    char png_path[320], bmp_path[320], jpg_path[320], err[256];
    err[0] = 0;
    snprintf(png_path, sizeof(png_path), "%s/rt.png", tmpdir);
    snprintf(bmp_path, sizeof(bmp_path), "%s/rt.bmp", tmpdir);
    snprintf(jpg_path, sizeof(jpg_path), "%s/rt.jpg", tmpdir);
    CgImage back;
    cg_chk(cg_save(png_path, &art, 90, err, sizeof(err)) == 0 && cg_load(png_path, &back, err, sizeof(err)) == 0, "io: PNG save + load", err);
    int same = cg_img_valid(&back) && back.w == art.w && back.h == art.h && memcmp(back.px, art.px, (size_t)art.w * (size_t)art.h * 4u) == 0;
    cg_chk(same, "io: PNG round trip is pixel-exact (RGBA incl. alpha)", "pixels differ");
    cg_img_free(&back);
    cg_chk(cg_save(bmp_path, &art, 90, err, sizeof(err)) == 0 && cg_load(bmp_path, &back, err, sizeof(err)) == 0 && back.w == art.w,
           "io: BMP save + load", err);
    int bmp_ok = cg_img_valid(&back);
    for (int y = 0; y < 17 && bmp_ok; y++) {
        for (int x = 0; x < 23 && bmp_ok; x++) {
            CgRgba a = cg_get_px(&art, x, y);
            CgRgba b = cg_get_px(&back, x, y);
            /* BMP stores 24-bit RGB over white; fully opaque rows here */
            if (a.a == 255 && (a.r != b.r || a.g != b.g || a.b != b.b))
                bmp_ok = 0;
        }
    }
    cg_chk(bmp_ok, "io: BMP round trip keeps opaque RGB", "pixels differ");
    cg_img_free(&back);
    CgImage opaque = cg_img_new_fill(16, 16, cg_rgba(30, 120, 200, 255));
    cg_chk(cg_save(jpg_path, &opaque, 95, err, sizeof(err)) == 0 && cg_load(jpg_path, &back, err, sizeof(err)) == 0 && back.w == 16,
           "io: JPEG save + load (quality 95)", err);
    CgRgba jc = cg_get_px(&back, 8, 8);
    cg_chk(cg_near_i(jc.r, 30, 6) && cg_near_i(jc.g, 120, 6) && cg_near_i(jc.b, 200, 6) && jc.a == 255,
           "io: JPEG survives the re-encode within tolerance", "too far off");
    cg_img_free(&back);
    CgImage tiny = cg_img_new_fill(2, 2, cg_rgba(1, 2, 3, 255));
    cg_chk(cg_save("/nonexistent/dir/x.png", &tiny, 90, err, sizeof(err)) != 0, "io: unwritable path reports an error", "no error");
    cg_chk(cg_save(png_path, &tiny, 90, err, sizeof(err)) == 0 && cg_format_from_path(png_path) == CG_FORMAT_PNG &&
           cg_format_from_path("x.gif") == CG_FORMAT_UNKNOWN, "io: format detection by extension", "wrong format");
    cg_img_free(&tiny);
    cg_img_free(&opaque);
    cg_img_free(&art);
    CgImage nope;
    cg_chk(cg_load("/nonexistent/cgimp.png", &nope, err, sizeof(err)) != 0, "io: missing file reports an error", "no error");
    CgImage bad;
    char badpath[320];
    snprintf(badpath, sizeof(badpath), "%s/bad.png", tmpdir);
    FILE *fp = fopen(badpath, "wb");
    if (fp != nullptr) {
        fputs("this is not a png", fp);
        fclose(fp);
    }
    cg_chk(cg_load(badpath, &bad, err, sizeof(err)) != 0, "io: corrupt image reports a decode error", "accepted garbage");

    remove(png_path);
    remove(bmp_path);
    remove(jpg_path);
    remove(badpath);
    rmdir(tmpdir);
}

static int cg_run_selftest(void) {
    g_st_pass = 0;
    g_st_fail = 0;
    printf("cgimp selftest\n");
    cg_selftest_suite();
    int total = g_st_pass + g_st_fail;
    if (g_st_fail == 0) {
        printf("SELFTEST PASS %d/%d\n", g_st_pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d (%d failed)\n", g_st_pass, total, g_st_fail);
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("%s", CGIMP_HELP);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        printf("%s", CGIMP_HELP);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
        cg_print_version();
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0)
        return cg_run_selftest();
    if (strcmp(cmd, "info") == 0)
        return cg_cmd_info(argc, argv);
    if (strcmp(cmd, "filter") == 0)
        return cg_cmd_filter(argc, argv);
    if (strcmp(cmd, "resize") == 0)
        return cg_cmd_resize(argc, argv);
    if (strcmp(cmd, "crop") == 0)
        return cg_cmd_crop(argc, argv);
    if (strcmp(cmd, "rotate") == 0)
        return cg_cmd_rotate(argc, argv);
    if (strcmp(cmd, "flip") == 0)
        return cg_cmd_flip(argc, argv);
    if (strcmp(cmd, "convert") == 0)
        return cg_cmd_convert(argc, argv);
    if (strcmp(cmd, "new") == 0)
        return cg_cmd_new(argc, argv);
    if (strcmp(cmd, "gui") == 0)
        return cg_gui_main(argc, argv);
    fprintf(stderr, "cgimp: unknown command '%s' (try cgimp --help)\n", cmd);
    return 2;
}
