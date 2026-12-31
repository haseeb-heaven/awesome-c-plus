/* cgimp - raster image editor in C+.
 *   - headless CLI: info, filter, resize, crop, rotate, flip, convert, new
 *   - interactive SDL3 GUI editor (cgimp gui [FILE])
 *   - --help / --version / --selftest
 */
#include "cgimp_doc.hp"
#include "cgimp_gui.hp"

class CgCli {
    int st_pass;
    int st_fail;

    CgCli(void) {
        this->st_pass = 0;
        this->st_fail = 0;
    }

    void cg_chk(int cond, const char *name, const char *detail);
    void cg_selftest_suite(void);
    int cg_run_selftest(void);
    int cg_cmd_info(int argc, char **argv);
    int cg_cmd_filter(int argc, char **argv);
    int cg_cmd_resize(int argc, char **argv);
    int cg_cmd_crop(int argc, char **argv);
    int cg_cmd_rotate(int argc, char **argv);
    int cg_cmd_flip(int argc, char **argv);
    int cg_cmd_convert(int argc, char **argv);
    int cg_cmd_new(int argc, char **argv);
    int run(int argc, char **argv);
};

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
    if (img->load_file(path, err, sizeof(err)) != 0) {
        fprintf(stderr, "cgimp: %s\n", err);
        return -1;
    }
    return 0;
}

static int cg_save_or_report(const char *path, CgImage *img, int quality) {
    char err[256];
    err[0] = 0;
    if (img->save_file(path, quality, err, sizeof(err)) != 0) {
        fprintf(stderr, "cgimp: %s\n", err);
        return -1;
    }
    long bytes = cg_file_size(path);
    printf("cgimp: wrote %s (%dx%d, %ld bytes)\n", path, img->w, img->h, bytes);
    return 0;
}

static void cg_print_stats_json(const char *path, CgImage *img) {
    CgStats s = cg_image_stats(img);
    CgStats *ps = &s;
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

int CgCli::cg_cmd_info(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "cgimp: info needs an input file\n");
        return 2;
    }
    const char *path = argv[2];
    int want_json = cg_opt_flag(argc, argv, 3, "--json");
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(path, &img) != 0)
        return 1;
    if (want_json != 0) {
        cg_print_stats_json(path, &img);
        pimg->drop();
        return 0;
    }
    CgStats s = cg_image_stats(&img);
    CgStats *ps = &s;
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
    pimg->drop();
    return 0;
}

int CgCli::cg_cmd_filter(int argc, char **argv) {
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

    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(in_path, &img) != 0)
        return 1;

    if (strcmp(name, "blur") == 0) {
        if (sigma <= 0.0 || sigma > 100.0) {
            fprintf(stderr, "cgimp: blur --sigma must be in (0, 100], got %g\n", sigma);
            pimg->drop();
            return 2;
        }
        pimg->blur( sigma);
    } else if (strcmp(name, "sharpen") == 0) {
        if (amount <= 0.0 || amount > 20.0) {
            fprintf(stderr, "cgimp: sharpen --amount must be in (0, 20], got %g\n", amount);
            pimg->drop();
            return 2;
        }
        pimg->sharpen( amount);
    } else if (strcmp(name, "levels") == 0) {
        if (white <= black || gamma <= 0.0 || gamma > 100.0) {
            fprintf(stderr, "cgimp: levels needs white > black and gamma in (0, 100]\n");
            pimg->drop();
            return 2;
        }
        pimg->levels( black, white, gamma);
    } else if (strcmp(name, "threshold") == 0) {
        if (level < 0.0 || level > 255.0) {
            fprintf(stderr, "cgimp: threshold --level must be in [0, 255]\n");
            pimg->drop();
            return 2;
        }
        pimg->threshold( level);
    } else if (strcmp(name, "grayscale") == 0) {
        pimg->grayscale();
    } else if (strcmp(name, "invert") == 0) {
        pimg->invert();
    } else if (strcmp(name, "brightness") == 0) {
        if (delta < -1.0 || delta > 1.0) {
            fprintf(stderr, "cgimp: brightness --delta must be in [-1, 1]\n");
            pimg->drop();
            return 2;
        }
        pimg->brightness( delta);
    } else if (strcmp(name, "contrast") == 0) {
        double amt = amount;
        rc = cg_opt_double(argc, argv, 5, "--amount", &amt);
        if (amt < -1.0 || amt > 1.0) {
            fprintf(stderr, "cgimp: contrast --amount must be in [-1, 1]\n");
            pimg->drop();
            return 2;
        }
        pimg->contrast( amt);
    } else {
        fprintf(stderr, "cgimp: unknown filter '%s' (blur, sharpen, levels, threshold, grayscale, invert, brightness, contrast)\n", name);
        pimg->drop();
        return 2;
    }
    int wrc = cg_save_or_report(out_path, &img, 90);
    pimg->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_resize(int argc, char **argv) {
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
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(in_path, &img) != 0)
        return 1;
    CgImage out = CgImage();
    CgImage *pout = &out;
    int nw, nh;
    if (has_s) {
        out = pimg->scaled( scale, scale, mode);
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
            pimg->drop();
            return 2;
        }
        out = pimg->resized( nw, nh, mode);
    }
    pimg->drop();
    if (!pout->valid()) {
        fprintf(stderr, "cgimp: resize failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(out_path, &out, 90);
    pout->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_crop(int argc, char **argv) {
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
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out = CgImage();
    CgImage *pout = &out;
    if (pimg->crop( x, y, w, h, &out) != 0) {
        fprintf(stderr, "cgimp: crop %dx%d+%d+%d is outside the %dx%d image\n", w, h, x, y, img.w, img.h);
        pimg->drop();
        return 2;
    }
    pimg->drop();
    int wrc = cg_save_or_report(argv[3], &out, 90);
    pout->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_rotate(int argc, char **argv) {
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
    CgColor bg = cg_make_color(0, 0, 0, 0);
    CgColor *pbg = &bg;
    CPLUS_NULLABLE const char *bgs = nullptr;
    if (cg_opt_str(argc, argv, 4, "--bg", &bgs) == 1) {
        if (pbg->parse(bgs) != 0) {
            fprintf(stderr, "cgimp: invalid colour '%s'\n", bgs);
            return 2;
        }
    }
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out = pimg->rotated( angle, bg);
    CgImage *pout = &out;
    pimg->drop();
    if (!pout->valid()) {
        fprintf(stderr, "cgimp: rotate failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(argv[3], &out, 90);
    pout->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_flip(int argc, char **argv) {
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
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    CgImage out = pimg->flipped( horiz);
    CgImage *pout = &out;
    pimg->drop();
    if (!pout->valid()) {
        fprintf(stderr, "cgimp: flip failed\n");
        return 1;
    }
    int wrc = cg_save_or_report(argv[3], &out, 90);
    pout->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_convert(int argc, char **argv) {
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
    CgImage img = CgImage();
    CgImage *pimg = &img;
    if (cg_load_or_report(argv[2], &img) != 0)
        return 1;
    int wrc = cg_save_or_report(argv[3], &img, quality);
    pimg->drop();
    return wrc == 0 ? 0 : 1;
}

int CgCli::cg_cmd_new(int argc, char **argv) {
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
    CgColor color = cg_make_color(255, 255, 255, 255);
    CgColor *pcolor = &color;
    CPLUS_NULLABLE const char *cs = nullptr;
    if (cg_opt_str(argc, argv, 4, "--color", &cs) == 1) {
        if (pcolor->parse(cs) != 0) {
            fprintf(stderr, "cgimp: invalid colour '%s'\n", cs);
            return 2;
        }
    }
    CPLUS_NULLABLE const char *gs = nullptr;
    CgColor from = color, to = color;
    CgColor *pfrom = &from;
    CgColor *pto = &to;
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
        if (pfrom->parse(abuf) != 0 || pto->parse(colon + 1) != 0) {
            fprintf(stderr, "cgimp: invalid gradient colour in '%s'\n", gs);
            return 2;
        }
        has_gradient = 1;
    }
    int vertical = cg_opt_flag(argc, argv, 4, "--vertical");
    CgImage img = cg_image_new(w, h);
    CgImage *pimg = &img;
    if (!pimg->valid()) {
        fprintf(stderr, "cgimp: out of memory creating %dx%d canvas\n", w, h);
        return 1;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            CgColor c = color;
            CgColor *pc = &c;
            if (has_gradient) {
                double t = vertical ? ((double)y + 0.5) / (double)h : ((double)x + 0.5) / (double)w;
                c.r = cg_clamp_u8((double)from.r + ((double)to.r - (double)from.r) * t);
                c.g = cg_clamp_u8((double)from.g + ((double)to.g - (double)from.g) * t);
                c.b = cg_clamp_u8((double)from.b + ((double)to.b - (double)from.b) * t);
                c.a = cg_clamp_u8((double)from.a + ((double)to.a - (double)from.a) * t);
            }
            pimg->set( x, y, c);
        }
    }
    int wrc = cg_save_or_report(out_path, &img, 90);
    pimg->drop();
    return wrc == 0 ? 0 : 1;
}

/* ---------------- --selftest ---------------- */



void CgCli::cg_chk(int cond, const char *name, const char *detail) {
    if (cond) {
        this->st_pass++;
        printf("  [ok]   %s\n", name);
    } else {
        this->st_fail++;
        printf("  [FAIL] %s%s%s\n", name, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
    }
}

static int cg_near_i(int a, int b, int tol) {
    int d = a - b;
    if (d < 0) d = -d;
    return d <= tol;
}

void CgCli::cg_selftest_suite(void) {
    char tmpdir[256];
    snprintf(tmpdir, sizeof(tmpdir), "/tmp/cgimp_selftest_%ld", (long)getpid());

    /* colours */
    CgColor c = CgColor();
    CgColor *pc = &c;
    this->cg_chk(pc->parse("#ff8000") == 0 && c.r == 255 && c.g == 128 && c.b == 0 && c.a == 255, "colour: parse #rrggbb", "wrong channels");
    this->cg_chk(pc->parse("#0f8") == 0 && c.r == 0 && c.g == 255 && c.b == 136 && c.a == 255, "colour: parse #rgb short form", "wrong channels");
    this->cg_chk(pc->parse("red") == 0 && c.r == 255 && c.g == 0 && c.b == 0, "colour: named colour", "wrong channels");
    this->cg_chk(pc->parse("#12345") != 0 && pc->parse("zzz") != 0, "colour: reject malformed", "accepted bad input");
    this->cg_chk(pc->parse("#11223344") == 0 && c.a == 0x44, "colour: parse alpha", "alpha wrong");
    int iv = 0;
    double dv;
    this->cg_chk(cg_parse_int("42", &iv) == 0 && iv == 42 && cg_parse_int("4x", &iv) != 0, "numbers: integer parse/reject", "bad");
    this->cg_chk(cg_parse_double("2.5", &dv) == 0 && cg_parse_double("", &dv) != 0, "numbers: double parse/reject", "bad");

    /* base image ops */
    CgImage im = cg_image_fill_rgba(8, 8, 10, 20, 30, 255);
    CgImage *pim = &im;
    this->cg_chk(pim->valid() && im.w == 8 && im.h == 8 && pim->get( 3, 4).g == 20, "image: create and fill", "pixel wrong");
    pim->set( 1, 1, cg_make_color(200, 0, 0, 255));
    this->cg_chk(pim->get( 1, 1).r == 200 && pim->get( 7, 7).r == 10, "image: set pixel", "pixel wrong");
    this->cg_chk(pim->get( -1, 0).a == 0 && pim->get( 8, 8).a == 0, "image: out-of-range read is empty", "not empty");

    CgColor over = cg_make_color(0, 0, 0, 255);
    CgColor *pover = &over;
    CgColor over_src = cg_make_color(255, 255, 255, 255);
    CgColor *pover_src = &over_src;
    cg_color_over(&over, &over_src, 0.5);
    this->cg_chk(cg_near_i(over.r, 128, 1) && over.a == 255, "blend: 50% white over black is mid grey", "wrong result");
    CgColor over2 = cg_make_color(0, 0, 0, 0);
    CgColor *pover2 = &over2;
    CgColor over_src2 = cg_make_color(200, 100, 50, 255);
    CgColor *pover_src2 = &over_src2;
    cg_color_over(&over2, &over_src2, 1.0);
    this->cg_chk(over2.r == 200 && over2.g == 100 && over2.b == 50 && over2.a == 255, "blend: opaque over transparent", "wrong result");
    CgColor over3 = cg_make_color(255, 0, 0, 255);
    CgColor *pover3 = &over3;
    CgColor over_src3 = cg_make_color(0, 0, 255, 0);
    CgColor *pover_src3 = &over_src3;
    cg_color_over(&over3, &over_src3, 1.0);
    this->cg_chk(over3.r == 255 && over3.a == 255, "blend: transparent source keeps destination", "wrong result");

    /* filters */
    CgImage flat = cg_image_fill_rgba(16, 16, 90, 90, 90, 255);
    CgImage *pflat = &flat;
    pflat->blur( 2.0);
    this->cg_chk(pflat->get( 8, 8).r == 90 && pflat->get( 0, 0).r == 90, "blur: constant image stays constant", "edge or centre changed");
    pflat->drop();

    CgImage impulse = cg_image_fill_rgba(9, 9, 0, 0, 0, 255);
    CgImage *pimpulse = &impulse;
    pimpulse->set( 4, 4, cg_make_color(255, 255, 255, 255));
    CgImage blurred0 = pimpulse->blurred( 1.0);
    CgImage *pblurred0 = &blurred0;
    CgColor bc = pblurred0->get( 4, 4);
    CgColor *pbc = &bc;
    CgColor bn = pblurred0->get( 5, 4);
    CgColor *pbn = &bn;
    this->cg_chk(bc.r > 20 && bc.r < 120 && bn.r > 0 && bn.r < bc.r, "blur: impulse spreads symmetrically", "kernel wrong");
    this->cg_chk(pblurred0->get( 0, 0).r == 0, "blur: far corner stays black", "leak");
    pblurred0->drop();
    pimpulse->drop();

    CgImage sharp = cg_image_fill_rgba(8, 8, 100, 100, 100, 255);
    CgImage *psharp = &sharp;
    psharp->set( 4, 4, cg_make_color(200, 200, 200, 255));
    CgImage sharp_before = psharp->copy();
    CgImage *psharp_before = &sharp_before;
    psharp->sharpen( 1.0);
    this->cg_chk(psharp->get( 4, 4).r > 200, "sharpen: bright centre increases", "no boost");
    this->cg_chk(psharp->get( 0, 0).r == 100, "sharpen: flat area unchanged", "changed flat area");
    psharp->drop();
    psharp_before->drop();

    CgImage lv = cg_image_fill_rgba(4, 1, 128, 0, 255, 255);
    CgImage *plv = &lv;
    plv->set( 1, 0, cg_make_color(64, 128, 192, 255));
    plv->levels( 0, 255, 1.0);
    this->cg_chk(plv->get( 0, 0).r == 128 && plv->get( 1, 0).g == 128, "levels: identity (gamma 1)", "changed pixels");
    plv->levels( 64, 192, 1.0);
    this->cg_chk(plv->get( 1, 0).g == 128 && plv->get( 0, 0).r == 128 && plv->get( 0, 0).b == 255, "levels: black/white stretch", "wrong mapping");
    plv->levels( 0, 255, 2.0);
    this->cg_chk(cg_near_i(plv->get( 1, 0).g, 180, 1), "levels: gamma 2 brightens midtones (128 -> 180)", "wrong gamma");
    plv->drop();

    CgImage th = cg_image_fill_rgba(4, 1, 200, 200, 200, 255);
    CgImage *pth = &th;
    pth->set( 1, 0, cg_make_color(100, 100, 100, 255));
    pth->set( 2, 0, cg_make_color(128, 128, 128, 255));
    pth->threshold( 127.0);
    this->cg_chk(pth->get( 0, 0).r == 255 && pth->get( 1, 0).r == 0 && pth->get( 2, 0).r == 255,
           "threshold: luma >= level becomes white, below becomes black", "wrong side of threshold");
    pth->drop();

    CgImage gs = cg_image_fill_rgba(2, 1, 255, 0, 0, 255);
    CgImage *pgs = &gs;
    pgs->set( 1, 0, cg_make_color(0, 255, 0, 255));
    pgs->grayscale();
    this->cg_chk(cg_near_i(pgs->get( 0, 0).r, 76, 1) && cg_near_i(pgs->get( 1, 0).r, 150, 1),
           "grayscale: BT.601 luma of pure red/green", "wrong luma");
    pgs->invert();
    this->cg_chk(cg_near_i(pgs->get( 0, 0).r, 179, 1), "invert: 76 -> 179", "wrong invert");
    pgs->drop();

    CgImage br = cg_image_fill_rgba(1, 1, 100, 100, 100, 255);
    CgImage *pbr = &br;
    pbr->brightness( 0.5);
    this->cg_chk(pbr->get( 0, 0).r == 228, "brightness: +0.5 adds 127.5", "wrong result");
    pbr->contrast( 0.0);
    this->cg_chk(pbr->get( 0, 0).r == 228, "contrast: zero amount is identity", "changed");
    pbr->drop();

    /* geometry */
    CgImage small = cg_image_fill_rgba(2, 2, 0, 0, 0, 255);
    CgImage *psmall = &small;
    psmall->set( 0, 0, cg_make_color(255, 0, 0, 255));
    psmall->set( 1, 0, cg_make_color(0, 255, 0, 255));
    psmall->set( 0, 1, cg_make_color(0, 0, 255, 255));
    psmall->set( 1, 1, cg_make_color(255, 255, 255, 255));
    CgImage up = psmall->resized( 4, 4, CG_FILTER_NEAREST);
    CgImage *pup = &up;
    this->cg_chk(pup->valid() && up.w == 4 && up.h == 4 && pup->get( 0, 0).r == 255 && pup->get( 1, 1).r == 255 &&
           pup->get( 2, 0).g == 255 && pup->get( 0, 2).b == 255,
           "resize: nearest 2x duplicates pixels", "mapping wrong");
    pup->drop();
    CgImage down = psmall->resized( 1, 1, CG_FILTER_BILINEAR);
    CgImage *pdown = &down;
    CgColor dc = pdown->get( 0, 0);
    CgColor *pdc = &dc;
    this->cg_chk(pdown->valid() && cg_near_i(dc.r, 128, 2) && cg_near_i(dc.g, 128, 2) && cg_near_i(dc.b, 128, 2),
           "resize: bilinear 2x2 -> 1x1 averages corners", "wrong average");
    pdown->drop();
    CgImage sc = psmall->scaled( 1.5, 2.0, CG_FILTER_BILINEAR);
    CgImage *psc = &sc;
    this->cg_chk(psc->valid() && sc.w == 3 && sc.h == 4, "scale: fractional factors round to nearest pixel", "wrong dims");
    psc->drop();

    CgImage cc = CgImage();
    CgImage *pcc = &cc;
    this->cg_chk(psmall->crop( 1, 0, 1, 2, &cc) == 0 && cc.w == 1 && cc.h == 2 && pcc->get( 0, 0).g == 255 && pcc->get( 0, 1).a == 255,
           "crop: extracts the right column", "wrong pixels");
    pcc->drop();
    this->cg_chk(psmall->crop( 1, 1, 2, 2, &cc) != 0, "crop: out-of-bounds rectangle rejected", "accepted");

    CgImage r90 = psmall->rotated( 90.0, cg_make_color(0, 0, 0, 0));
    CgImage *pr90 = &r90;
    this->cg_chk(r90.w == 2 && r90.h == 2 && pr90->get( 1, 0).r == 255 && pr90->get( 1, 0).g == 0 &&
           pr90->get( 0, 0).b == 255 && pr90->get( 1, 1).g == 255 &&
           pr90->get( 0, 1).r == 255 && pr90->get( 0, 1).g == 255,
           "rotate: 90 degrees clockwise is exact", "pixel mapping wrong");
    pr90->drop();
    CgImage r180 = psmall->rotated( 180.0, cg_make_color(0, 0, 0, 0));
    CgImage *pr180 = &r180;
    this->cg_chk(pr180->get( 1, 1).r == 255 && pr180->get( 1, 1).g == 0 && pr180->get( 0, 0).r == 255 &&
           pr180->get( 0, 0).g == 255,
           "rotate: 180 degrees swaps corners", "pixel mapping wrong");
    pr180->drop();
    CgImage r270 = psmall->rotated( 270.0, cg_make_color(0, 0, 0, 0));
    CgImage *pr270 = &r270;
    this->cg_chk(pr270->get( 0, 1).r == 255 && pr270->get( 0, 1).g == 0 && pr270->get( 0, 0).g == 255 &&
           pr270->get( 1, 1).b == 255 && pr270->get( 1, 0).a == 255 && pr270->get( 1, 0).r == 255 &&
           pr270->get( 1, 0).g == 255,
           "rotate: 270 degrees is three clockwise quarter turns", "pixel mapping wrong");
    pr270->drop();
    CgImage big = cg_image_fill_rgba(21, 11, 10, 20, 30, 255);
    CgImage *pbig = &big;
    pbig->set( 10, 5, cg_make_color(255, 255, 255, 255));
    CgImage r45 = pbig->rotated( 45.0, cg_make_color(0, 0, 0, 0));
    CgImage *pr45 = &r45;
    this->cg_chk(r45.w > big.w && r45.h > big.h && pr45->get( r45.w / 2, r45.h / 2).r > 200,
           "rotate: 45 degrees grows the canvas and keeps the centre", "wrong result");
    pr45->drop();
    pbig->drop();
    CgImage fh = psmall->flipped( 1);
    CgImage *pfh = &fh;
    this->cg_chk(pfh->get( 1, 0).r == 255 && pfh->get( 0, 0).g == 255, "flip: horizontal mirrors columns", "wrong");
    pfh->drop();
    CgImage fv = psmall->flipped( 0);
    CgImage *pfv = &fv;
    this->cg_chk(pfv->get( 0, 1).r == 255 && pfv->get( 0, 0).b == 255, "flip: vertical mirrors rows", "wrong");
    pfv->drop();
    psmall->drop();

    /* selection */
    CgMask msk = CgMask();
    CgMask *pmsk = &msk;
    CgMask *mp = &msk;
    mp->ensure(10, 10);
    mp->fill_rect(2, 3, 4, 2, 255);
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    this->cg_chk(mp->count() == 8 && cg_mask_bbox(mp, &bx0, &by0, &bx1, &by1) &&
           bx0 == 2 && by0 == 3 && bx1 == 5 && by1 == 4, "selection: rectangle mask covers exact pixels", "mask wrong");
    mp->invert();
    this->cg_chk(mp->count() == 92, "selection: invert complements the mask", "wrong count");
    memset(mp->ptr(), 0, 100);
    double px_[3] = {0.5, 9.5, 0.5};
    double py_[3] = {0.5, 0.5, 9.5};
    mp->fill_polygon(px_, py_, 3, 255);
    int tri = (int)mp->count();
    this->cg_chk(tri == 54, "selection: lasso polygon rasterises a right triangle (54 px)", "wrong area");
    this->cg_chk(mp->ptr()[0] != 0 && mp->ptr()[99] == 0, "selection: polygon interior/exterior correct", "wrong pixels");
    pmsk->drop();

    /* flood fill + strokes */
    CgImage ff = cg_image_fill_rgba(8, 8, 255, 255, 255, 255);
    CgImage *pff = &ff;
    for (int y = 0; y < 8; y++)
        pff->set( 3, y, cg_make_color(0, 0, 0, 255));
    int filled = pff->flood_fill( 0, 0, cg_make_color(255, 0, 0, 255), 0, nullptr);
    this->cg_chk(filled == 24 && pff->get( 0, 0).r == 255 && pff->get( 0, 0).g == 0 &&
           pff->get( 3, 0).r == 0 && pff->get( 3, 0).g == 0 && pff->get( 7, 7).g == 255,
           "fill: bounded region fills 24 pixels, wall blocks", "wrong region");
    this->cg_chk(pff->flood_fill( -1, 0, cg_make_color(0, 0, 0, 255), 0, nullptr) == -1,
           "fill: out-of-bounds seed rejected", "accepted");
    pff->drop();

    CgImage st_im = cg_image_fill_rgba(16, 16, 0, 0, 0, 0);
    CgImage *pst_im = &st_im;
    CgStroke st = CgStroke();
    CgStroke *pst = &st;
    pst->begin( &st_im);
    pst->dab( &st_im, 8.0, 8.0, 1.0, 0, cg_make_color(255, 0, 0, 255), 0, nullptr);
    this->cg_chk(pst_im->get( 8, 8).r == 255 && pst_im->get( 8, 8).a == 255 && pst_im->get( 7, 8).a == 0,
           "pencil: 1px dab paints exactly one pixel", "wrong coverage");
    pst->drop();
    pst->begin( &st_im);
    pst->segment( &st_im, 2.0, 2.0, 12.0, 2.0, 6.0, 1, cg_make_color(0, 255, 0, 255), 0, nullptr);
    CgColor edge = pst_im->get( 7, 5);
    CgColor *pedge = &edge;
    this->cg_chk(pst_im->get( 7, 2).g == 255 && pst_im->get( 7, 2).a == 255 && edge.g == 255 &&
           edge.a > 80 && edge.a < 200 && pst_im->get( 7, 6).a == 0,
           "brush: soft segment paints centre fully and edges partially", "soft edge wrong");
    pst->drop();
    pst->begin( &st_im);
    pst->dab( &st_im, 8.0, 8.0, 4.0, 1, cg_make_color(0, 0, 0, 255), 1, nullptr);
    this->cg_chk(pst_im->get( 8, 8).a == 0 && pst_im->get( 7, 2).g == 255 && pst_im->get( 7, 6).a == 0,
           "eraser: clears inside the brush only", "erase wrong");
    pst->drop();
    pst_im->drop();

    /* document layers / compositing */
    CPLUS_NULLABLE CgDoc *doc = cg_doc_new_rgba(4, 4, 0, 0, 0, 255);
    this->cg_chk(doc != nullptr && doc->n == 1 && doc->w == 4, "doc: new document has one layer", "bad doc");
    int at = doc->add_layer("Top");
    this->cg_chk(at == 1 && doc->n == 2 && doc->active == 1, "doc: add layer above the active one", "bad layer");
    CPLUS_NULLABLE CgLayer *top = doc->active_layer();
    CgImage *timg = &top->img;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            timg->set( x, y, cg_make_color(255, 255, 255, 255));
    top->opacity = 0.5;
    timg->set( 2, 2, cg_make_color(255, 0, 0, 255));
    CgImage comp = CgImage();
    CgImage *pcomp = &comp;
    doc->render(&comp);
    this->cg_chk(cg_near_i(pcomp->get( 0, 0).r, 128, 1) && cg_near_i(pcomp->get( 2, 2).r, 128, 1) &&
           pcomp->get( 2, 2).g == 0 && pcomp->get( 2, 2).a == 255,
           "doc: render composites 50% top layer over black", "wrong composite");
    top = &doc->layers[1];
    top->visible = 0;
    pcomp->drop();
    doc->render(&comp);
    this->cg_chk(pcomp->get( 0, 0).r == 0, "doc: hidden layer is skipped in render", "hidden layer drawn");
    pcomp->drop();
    top = &doc->layers[1];
    top->visible = 1;
    top->blend = CG_BLEND_MULTIPLY;
    top->opacity = 1.0;
    timg->set( 0, 0, cg_make_color(128, 128, 128, 255));
    doc->render(&comp);
    this->cg_chk(pcomp->get( 0, 0).r == 0, "doc: multiply over black stays black", "blend wrong");
    pcomp->drop();
    top = &doc->layers[1];
    top->blend = CG_BLEND_NORMAL;
    top->opacity = 0.5;
    CgImage *limg = &doc->layers[0].img;
    this->cg_chk(doc->merge_down() == 0 && doc->n == 1 && cg_near_i(limg->get( 1, 1).r, 128, 1) &&
           cg_near_i(limg->get( 0, 0).r, 64, 1),
           "doc: merge down flattens the top layer", "merge wrong");
    int dup = doc->duplicate_layer();
    this->cg_chk(dup == 1 && doc->n == 2 && strstr(doc->layers[1].name, "copy") != nullptr, "doc: duplicate layer", "dup failed");
    this->cg_chk(doc->move_layer(-1) == 1 && doc->active == 0, "doc: move layer down", "move failed");
    this->cg_chk(doc->delete_layer() == 0 && doc->n == 1, "doc: delete layer", "delete failed");
    this->cg_chk(doc->delete_layer() != 0, "doc: last layer cannot be deleted", "deleted last layer");
    doc->sel_rect(0, 0, 2, 4);
    unsigned char pre_in = limg->get( 0, 0).r;
    unsigned char pre_out = limg->get( 3, 0).r;
    doc->fx_layer(&doc->layers[0].img, CG_FX_INVERT, 0, 0, 0);
    this->cg_chk(limg->get( 0, 0).r == (unsigned char)(255 - pre_in) &&
           limg->get( 3, 0).r == pre_out,
           "doc: filter honours the selection mask", "mask ignored");
    doc->sel_none();
    doc->resize(8, 8, CG_FILTER_NEAREST);
    this->cg_chk(doc->w == 8 && doc->h == 8 && doc->layers[0].img.w == 8, "doc: resize resizes every layer", "resize failed");
    this->cg_chk(doc->crop(2, 2, 4, 4) == 0 && doc->w == 4 && doc->h == 4, "doc: crop cuts the canvas", "crop failed");
    this->cg_chk(doc->crop(3, 3, 4, 4) != 0, "doc: crop past the edge rejected", "accepted");
    doc->rotate(90.0, cg_make_color(0, 0, 0, 0));
    this->cg_chk(doc->w == 4 && doc->h == 4, "doc: rotate 90 keeps a square square", "wrong dims");

    /* history */
    CgHistory hist = CgHistory();
    CgHistory *phist = &hist;
    phist->init(doc, 8);
    this->cg_chk(!phist->can_undo() && !phist->can_redo() && hist.n == 1, "history: starts empty", "bad init");
    doc->fx_layer(&doc->layers[0].img, CG_FX_GRAYSCALE, 0, 0, 0);
    phist->commit(doc, "Grayscale");
    doc->fx_layer(&doc->layers[0].img, CG_FX_INVERT, 0, 0, 0);
    phist->commit(doc, "Invert");
    this->cg_chk(hist.n == 3 && phist->can_undo() && !phist->can_redo() && strcmp(phist->undo_label(), "Invert") == 0,
           "history: commits record labels", "bad stack");
    unsigned char before = limg->get( 1, 1).r;
    CPLUS_NULLABLE CgDoc *prev_state = phist->undo();
    this->cg_chk(prev_state != nullptr && phist->redo_label()[0] != 0, "history: undo returns a previous state", "undo failed");
    CgImage *pimg_prev = &prev_state->layers[0].img;
    this->cg_chk(pimg_prev->get( 1, 1).r == (unsigned char)(255 - before), "history: undo restores the prior pixels", "pixels wrong");
    CPLUS_NULLABLE CgDoc *next_state = phist->redo();
    CgImage *pimg_next = &next_state->layers[0].img;
    this->cg_chk(next_state != nullptr && pimg_next->get( 1, 1).r == before, "history: redo reapplies the pixels", "pixels wrong");
    cg_doc_free(prev_state);
    cg_doc_free(next_state);
    CPLUS_NULLABLE CgDoc *first = phist->undo();
    phist->commit(first, "Branch");
    this->cg_chk(hist.n == 3 && !phist->can_redo(), "history: new edit truncates the redo branch", "redo survived");
    phist->drop();
    cg_doc_free(first);
    cg_doc_free(doc);

    /* file IO round trips (PNG lossless, BMP lossless, JPEG lossy) */
    mkdir(tmpdir, 0700);
    CgImage art = cg_image_new(23, 17);
    CgImage *part = &art;
    for (int y = 0; y < 17; y++) {
        for (int x = 0; x < 23; x++) {
            part->set( x, y, cg_make_color((unsigned char)(x * 11), (unsigned char)(y * 15), (unsigned char)(((x + y) * 7) % 256), (unsigned char)(200 + (x % 2) * 55)));
        }
    }
    char png_path[320], bmp_path[320], jpg_path[320], err[256];
    err[0] = 0;
    snprintf(png_path, sizeof(png_path), "%s/rt.png", tmpdir);
    snprintf(bmp_path, sizeof(bmp_path), "%s/rt.bmp", tmpdir);
    snprintf(jpg_path, sizeof(jpg_path), "%s/rt.jpg", tmpdir);
    CgImage back = CgImage();
    CgImage *pback = &back;
    this->cg_chk(part->save_file(png_path, 90, err, sizeof(err)) == 0 && pback->load_file(png_path, err, sizeof(err)) == 0, "io: PNG save + load", err);
    int same = pback->valid() && back.w == art.w && back.h == art.h && memcmp(back.px, art.px, (size_t)art.w * (size_t)art.h * 4u) == 0;
    this->cg_chk(same, "io: PNG round trip is pixel-exact (RGBA incl. alpha)", "pixels differ");
    pback->drop();
    this->cg_chk(part->save_file(bmp_path, 90, err, sizeof(err)) == 0 && pback->load_file(bmp_path, err, sizeof(err)) == 0 && back.w == art.w,
           "io: BMP save + load", err);
    int bmp_ok = pback->valid();
    for (int y = 0; y < 17 && bmp_ok; y++) {
        for (int x = 0; x < 23 && bmp_ok; x++) {
            CgColor a = part->get( x, y);
            CgColor *pa = &a;
            CgColor b = pback->get( x, y);
            CgColor *pb = &b;
            /* BMP stores 24-bit RGB over white; fully opaque rows here */
            if (a.a == 255 && (a.r != b.r || a.g != b.g || a.b != b.b))
                bmp_ok = 0;
        }
    }
    this->cg_chk(bmp_ok, "io: BMP round trip keeps opaque RGB", "pixels differ");
    pback->drop();
    CgImage opaque = cg_image_fill_rgba(16, 16, 30, 120, 200, 255);
    CgImage *popaque = &opaque;
    this->cg_chk(popaque->save_file(jpg_path, 95, err, sizeof(err)) == 0 && pback->load_file(jpg_path, err, sizeof(err)) == 0 && back.w == 16,
           "io: JPEG save + load (quality 95)", err);
    CgColor jc = pback->get( 8, 8);
    CgColor *pjc = &jc;
    this->cg_chk(cg_near_i(jc.r, 30, 6) && cg_near_i(jc.g, 120, 6) && cg_near_i(jc.b, 200, 6) && jc.a == 255,
           "io: JPEG survives the re-encode within tolerance", "too far off");
    pback->drop();
    CgImage tiny = cg_image_fill_rgba(2, 2, 1, 2, 3, 255);
    CgImage *ptiny = &tiny;
    this->cg_chk(ptiny->save_file("/nonexistent/dir/x.png", 90, err, sizeof(err)) != 0, "io: unwritable path reports an error", "no error");
    this->cg_chk(ptiny->save_file(png_path, 90, err, sizeof(err)) == 0 && cg_format_from_path(png_path) == CG_FORMAT_PNG &&
           cg_format_from_path("x.gif") == CG_FORMAT_UNKNOWN, "io: format detection by extension", "wrong format");
    ptiny->drop();
    popaque->drop();
    part->drop();
    CgImage nope = CgImage();
    CgImage *pnope = &nope;
    this->cg_chk(pnope->load_file("/nonexistent/cgimp.png", err, sizeof(err)) != 0, "io: missing file reports an error", "no error");
    CgImage bad = CgImage();
    CgImage *pbad = &bad;
    char badpath[320];
    snprintf(badpath, sizeof(badpath), "%s/bad.png", tmpdir);
    FILE *fp = fopen(badpath, "wb");
    if (fp != nullptr) {
        fputs("this is not a png", fp);
        fclose(fp);
    }
    this->cg_chk(pbad->load_file(badpath, err, sizeof(err)) != 0, "io: corrupt image reports a decode error", "accepted garbage");

    remove(png_path);
    remove(bmp_path);
    remove(jpg_path);
    remove(badpath);
    rmdir(tmpdir);
}

int CgCli::cg_run_selftest(void) {
    this->st_pass = 0;
    this->st_fail = 0;
    printf("cgimp selftest\n");
    this->cg_selftest_suite();
    int total = this->st_pass + this->st_fail;
    if (this->st_fail == 0) {
        printf("SELFTEST PASS %d/%d\n", this->st_pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d (%d failed)\n", this->st_pass, total, this->st_fail);
    return 1;
}

int CgCli::run(int argc, char **argv) {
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
        return this->cg_run_selftest();
    if (strcmp(cmd, "info") == 0)
        return this->cg_cmd_info(argc, argv);
    if (strcmp(cmd, "filter") == 0)
        return this->cg_cmd_filter(argc, argv);
    if (strcmp(cmd, "resize") == 0)
        return this->cg_cmd_resize(argc, argv);
    if (strcmp(cmd, "crop") == 0)
        return this->cg_cmd_crop(argc, argv);
    if (strcmp(cmd, "rotate") == 0)
        return this->cg_cmd_rotate(argc, argv);
    if (strcmp(cmd, "flip") == 0)
        return this->cg_cmd_flip(argc, argv);
    if (strcmp(cmd, "convert") == 0)
        return this->cg_cmd_convert(argc, argv);
    if (strcmp(cmd, "new") == 0)
        return this->cg_cmd_new(argc, argv);
    if (strcmp(cmd, "gui") == 0) {
        CgApp app = CgApp();
        return app.main(argc, argv);
    }
    fprintf(stderr, "cgimp: unknown command '%s' (try cgimp --help)\n", cmd);
    return 2;
}

int main(int argc, char **argv) {
    CgCli cli = CgCli();
    return cli.run(argc, argv);
}
