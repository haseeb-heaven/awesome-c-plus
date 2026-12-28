/* fc_fonts_shim.c — system font file enumeration for fc_fonts.
 *
 * macOS and Linux: recursively scans the platform font directories for
 * .ttf/.ttc/.otf/.otc files and reports unique sorted paths (a .ttc is
 * reported once; the C+ side expands its faces).  Directory scanning avoids
 * the CoreText font-daemon round trip on every render.
 *
 * Build: clang -c shims/fc_fonts_shim.c -o fc_fonts_shim.o
 *   macOS link: -framework CoreText -framework CoreFoundation
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef void (*fc_sysfonts_sink)(const char *path, void *user);

/* ---------------------------------------------------------------- */
/* Small string set for de-duplication                              */
/* ---------------------------------------------------------------- */

typedef struct FcPathSet {
    char **items;
    size_t count;
    size_t cap;
} FcPathSet;

static int fc_pathset_has(const FcPathSet *set, const char *path) {
    size_t i;
    for (i = 0; i < set->count; i++) {
        if (strcmp(set->items[i], path) == 0) return 1;
    }
    return 0;
}

static int fc_pathset_add(FcPathSet *set, const char *path) {
    char *copy;
    if (set->count == set->cap) {
        size_t ncap = set->cap ? set->cap * 2 : 64;
        char **next = (char **)realloc(set->items, ncap * sizeof(char *));
        if (!next) return 0;
        set->items = next;
        set->cap = ncap;
    }
    copy = (char *)malloc(strlen(path) + 1);
    if (!copy) return 0;
    strcpy(copy, path);
    set->items[set->count++] = copy;
    return 1;
}

static void fc_pathset_free(FcPathSet *set) {
    size_t i;
    for (i = 0; i < set->count; i++) free(set->items[i]);
    free(set->items);
    set->items = NULL;
    set->count = 0;
    set->cap = 0;
}

static int fc_path_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Font enumeration order is not guaranteed (CoreText / directory reads), so
 * sort the collected paths before handing them to the C+ side.  The face
 * table order then stays identical across runs. */
static void fc_pathset_sort(FcPathSet *set) {
    if (set->count > 1) qsort(set->items, set->count, sizeof(char *), fc_path_cmp);
}

#include <dirent.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreText/CoreText.h>
#endif

static int has_font_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    dot++;
    return (strcasecmp(dot, "ttf") == 0 || strcasecmp(dot, "ttc") == 0 ||
            strcasecmp(dot, "otf") == 0 || strcasecmp(dot, "otc") == 0);
}

static void scan_dir(const char *dir, int depth, FcPathSet *seen) {
    DIR *d;
    struct dirent *ent;
    if (depth > 6 || seen->count >= 4096) return;
    d = opendir(dir);
    if (!d) return;
    while ((ent = readdir(d)) != NULL) {
        char full[4096];
        struct stat st;
        if (ent->d_name[0] == '.') continue;
        if (strlen(dir) + strlen(ent->d_name) + 2 >= sizeof(full)) continue;
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_dir(full, depth + 1, seen);
            continue;
        }
        if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) continue;
        if (!has_font_ext(ent->d_name)) continue;
        if (fc_pathset_has(seen, full)) continue;
        (void)fc_pathset_add(seen, full);
    }
    closedir(d);
}

#ifdef __APPLE__
/* Fallback for hosts whose fonts are not in the scanned directories: ask
 * CoreText for every installed PostScript name and resolve its file URL. */
static int fc_apple_enumerate_ct(fc_sysfonts_sink sink, void *user) {
    FcPathSet seen;
    CFArrayRef names;
    CFIndex i, n;
    int count = 0;
    memset(&seen, 0, sizeof(seen));
    names = CTFontManagerCopyAvailablePostScriptNames();
    if (!names) return -1;
    n = CFArrayGetCount(names);
    for (i = 0; i < n; i++) {
        CFStringRef ps = (CFStringRef)CFArrayGetValueAtIndex(names, i);
        CTFontDescriptorRef desc;
        CFURLRef url;
        char path[4096];
        Boolean ok;
        if (!ps) continue;
        desc = CTFontDescriptorCreateWithNameAndSize(ps, 12.0);
        if (!desc) continue;
        url = (CFURLRef)CTFontDescriptorCopyAttribute(desc, kCTFontURLAttribute);
        CFRelease(desc);
        if (!url) continue;
        path[0] = '\0';
        ok = CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, (CFIndex)sizeof(path));
        CFRelease(url);
        if (!ok || path[0] == '\0') continue;
        if (fc_pathset_has(&seen, path)) continue;
        if (!fc_pathset_add(&seen, path)) continue;
    }
    CFRelease(names);
    fc_pathset_sort(&seen);
    for (i = 0; i < (CFIndex)seen.count; i++) {
        sink(seen.items[i], user);
        count++;
    }
    fc_pathset_free(&seen);
    return count;
}
#endif

int fc_sysfonts_enumerate(fc_sysfonts_sink sink, void *user) {
    FcPathSet seen;
    int count = 0;
    const char *home;
    char home_dir[4096];
#ifdef __APPLE__
    static const char *dirs[] = {
        "/System/Library/Fonts", "/Library/Fonts",
        "/System/Library/PrivateFrameworks/FontServices.framework/Resources/Reserved",
    };
#else
    static const char *dirs[] = {
        "/usr/share/fonts", "/usr/local/share/fonts", "/Library/Fonts",
        "/System/Library/Fonts", "/System/Library/Fonts/Supplemental",
    };
#endif
    size_t i;
    memset(&seen, 0, sizeof(seen));
    if (!sink) return -1;
    home = getenv("HOME");
    if (home && home[0]) {
        snprintf(home_dir, sizeof(home_dir), "%s/.local/share/fonts", home);
        scan_dir(home_dir, 0, &seen);
        snprintf(home_dir, sizeof(home_dir), "%s/.fonts", home);
        scan_dir(home_dir, 0, &seen);
#ifdef __APPLE__
        snprintf(home_dir, sizeof(home_dir), "%s/Library/Fonts", home);
        scan_dir(home_dir, 0, &seen);
#endif
    }
    for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        scan_dir(dirs[i], 0, &seen);
    }
#ifdef __APPLE__
    if (seen.count == 0) {
        fc_pathset_free(&seen);
        return fc_apple_enumerate_ct(sink, user);
    }
#endif
    fc_pathset_sort(&seen);
    for (i = 0; i < seen.count; i++) {
        sink(seen.items[i], user);
        count++;
    }
    fc_pathset_free(&seen);
    return count;
}
