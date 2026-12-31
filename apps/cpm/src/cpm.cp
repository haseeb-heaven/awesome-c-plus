/* cpm — a package manager for C+ projects.
 *
 * Manifest (cplus.json), semver dependency resolution, lockfile (cplus.lock)
 * with SHA-256 integrity, local + HTTP registries, verified install into a
 * per-project vendor/cache directory, generated build-integration header,
 * pack/publish, and dependency explanation.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "util.hp"
#include "sha256.hp"
#include "json.hp"
#include "semver.hp"
#include "model.hp"
#include "http.hp"
#include "registry_io.hp"
#include "tar.hp"
#include "resolver.hp"
#include "install.hp"
#include "selftest.hp"

/* Parsed command line plus one method per subcommand. */
class Cli {
    char command[32];
    char args[6][256];
    int nargs;
    char registry[512];
    char dir[CPM_PATH_MAX];
    char out[CPM_PATH_MAX];
    char name[96];
    int offline;
    int frozen;
    int force;
    int json;
    int no_install;

    Cli() {
        this->command[0] = '\0';
        this->nargs = 0;
        this->registry[0] = '\0';
        this->dir[0] = '\0';
        this->out[0] = '\0';
        this->name[0] = '\0';
        this->offline = 0;
        this->frozen = 0;
        this->force = 0;
        this->json = 0;
        this->no_install = 0;
    }

    int parse(int argc, char **argv);
    int registry_spec(Manifest *m, char *out, size_t cap);
    void print_deps_brief(Lockfile *l);
    int prune_vendor(const char *proj, Lockfile *lock);
    int init(void);
    int add(void);
    int remove(void);
    int resolve(void);
    int install(void);
    int list(void);
    int outdated(void);
    int explain(void);
    int pack(void);
    int publish(void);
};

static void print_usage(FILE *out) {
    fprintf(out,
            "cpm %s — package manager for C+ projects\n"
            "\n"
            "usage: cpm [global options] <command> [arguments]\n"
            "\n"
            "project commands:\n"
            "  init [dir]                     create cplus.json and a starter src/main.cp\n"
            "  add <name>[@<range>]           add a dependency, resolve and install it\n"
            "  remove <name>                  remove a dependency from cplus.json\n"
            "  resolve, lock                  resolve dependencies and write cplus.lock\n"
            "  install                        fetch, verify (SHA-256) and unpack locked deps\n"
            "  list                           list locked dependencies\n"
            "  outdated                       show locked versions vs registry latest\n"
            "  explain [<name>]               show the dependency graph and constraints\n"
            "\n"
            "packaging commands:\n"
            "  pack [--out <file>]            build <name>-<version>.tar.gz + sha256\n"
            "  publish                        pack and add this package to a local registry\n"
            "\n"
            "global options:\n"
            "  --registry <dir|url>           local registry directory or http:// URL\n"
            "  -C <dir>                       run as if started in <dir>\n"
            "  --offline                      install from vendor/cache only, no network\n"
            "  --frozen                       fail if cplus.lock is out of date\n"
            "  --force                        re-extract already installed packages\n"
            "  --no-install                   with add: update manifest + lock only\n"
            "  --json                         machine-readable output (list/outdated/pack)\n"
            "  --name <name>                  package name for init\n"
            "  --out <file>                   tarball path for pack/publish\n"
            "  --selftest                     run built-in checks\n"
            "  --version                      print version\n"
            "  --help                         show this help\n"
            "\n"
            "Registry selection order: --registry, $CPM_REGISTRY, manifest \"registry\".\n",
            CPM_VERSION);
}

static void proj_path(const char *proj, const char *leaf, char *out, size_t cap) {
    cpm_join(out, cap, proj, leaf);
}

int Cli::registry_spec(Manifest *m, char *out, size_t cap) {
    if (this->registry[0]) {
        cpm_copy(out, cap, this->registry);
        return 1;
    }
    const char *env = getenv("CPM_REGISTRY");
    if (env && env[0]) {
        cpm_copy(out, cap, env);
        return 1;
    }
    if (m && m->registry[0]) {
        cpm_copy(out, cap, m->registry);
        return 1;
    }
    out[0] = '\0';
    return 0;
}

void Cli::print_deps_brief(Lockfile *l) {
    for (int i = 0; i < l->npkgs; i++)
        printf("  %-20s %s\n", l->pkgs[i].name, l->pkgs[i].version);
}

/* ---------------- init ---------------- */

int Cli::init(void) {
    const char *dir = this->nargs > 0 ? this->args[0] : ".";
    if (!cpm_mkdir_p(dir)) {
        fprintf(stderr, "cpm: cannot create directory %s\n", dir);
        return 1;
    }
    char mpath[CPM_PATH_MAX];
    proj_path(dir, "cplus.json", mpath, sizeof(mpath));
    if (cpm_file_exists(mpath)) {
        fprintf(stderr, "cpm: %s already exists\n", mpath);
        return 1;
    }
    Manifest m;
    manifest_init(&m);
    if (this->name[0]) {
        cpm_copy(m.name, sizeof(m.name), this->name);
    } else {
        char absdir[CPM_PATH_MAX];
        if (realpath(dir, absdir))
            cpm_basename(absdir, m.name, sizeof(m.name));
        else
            cpm_basename(dir, m.name, sizeof(m.name));
        if (strcmp(m.name, ".") == 0 || m.name[0] == '\0')
            cpm_copy(m.name, sizeof(m.name), "cplus-app");
    }
    if (this->registry[0])
        cpm_copy(m.registry, sizeof(m.registry), this->registry);
    if (!manifest_save(mpath, &m)) {
        fprintf(stderr, "cpm: cannot write %s\n", mpath);
        return 1;
    }
    char srcdir[CPM_PATH_MAX], mainpath[CPM_PATH_MAX];
    proj_path(dir, "src", srcdir, sizeof(srcdir));
    proj_path(srcdir, "main.cp", mainpath, sizeof(mainpath));
    if (!cpm_file_exists(mainpath)) {
        cpm_mkdir_p(srcdir);
        Buf code;
        buf_init(&code);
        buf_printf(&code, "#include <stdio.h>\n\nint main() {\n    printf(\"Hello from %s\\n\");\n    return 0;\n}\n",
                   m.name);
        cpm_write_file(mainpath, code.data, code.len);
        buf_free(&code);
    }
    printf("Initialized %s project %s %s\n", "C+", m.name, m.version);
    printf("  created %s\n", mpath);
    printf("  created %s\n", mainpath);
    printf("Next: cpm add <package>, then cpm install\n");
    return 0;
}

/* ---------------- add / remove ---------------- */

int Cli::add(void) {
    if (this->nargs < 1) {
        fprintf(stderr, "cpm: add requires <name>[@<range>]\n");
        return 2;
    }
    char spec[256];
    cpm_copy(spec, sizeof(spec), this->args[0]);
    char name[64], range[64];
    split_pkg_spec(spec, name, sizeof(name), range, sizeof(range));
    if (!name_is_valid(name)) {
        fprintf(stderr, "cpm: invalid package name '%s'\n", name);
        return 2;
    }
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj)) {
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    }
    char mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    size_t orig_len = 0;
    char *orig = cpm_read_file(mpath, &orig_len);
    if (!orig) {
        fprintf(stderr, "cpm: no cplus.json in %s (run cpm init first)\n", proj);
        return 1;
    }
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_free(orig);
        return 1;
    }
    char regspec[512];
    if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
        fprintf(stderr, "cpm: no registry configured (pass --registry or set CPM_REGISTRY)\n");
        cpm_free(orig);
        return 1;
    }
    RegistrySource src;
    if (!registry_source_parse(regspec, proj, &src, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_free(orig);
        return 1;
    }
    Registry reg;
    if (!registry_load(&src, &reg, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_free(orig);
        return 1;
    }
    RegPackage *rp = registry_find(&reg, name);
    if (!rp) {
        fprintf(stderr, "cpm: package '%s' not found in registry\n", name);
        registry_free(&reg);
        cpm_free(orig);
        return 1;
    }
    if (range[0] == '\0') {
        RegVersion *latest = regpackage_latest(rp);
        if (!latest) {
            fprintf(stderr, "cpm: package '%s' has no published versions\n", name);
            registry_free(&reg);
            cpm_free(orig);
            return 1;
        }
        snprintf(range, sizeof(range), "^%s", latest->version);
    }
    DepSpec *existing = (DepSpec *)manifest_find_dep(&m, name);
    if (existing) {
        cpm_copy(existing->range, sizeof(existing->range), range);
    } else {
        if (m.deps.count >= CPM_MAX_DEPS) {
            fprintf(stderr, "cpm: too many dependencies (max %d)\n", CPM_MAX_DEPS);
            registry_free(&reg);
            cpm_free(orig);
            return 1;
        }
        deps_add(&m.deps, name, range);
    }
    if (!manifest_save(mpath, &m)) {
        fprintf(stderr, "cpm: cannot write %s\n", mpath);
        registry_free(&reg);
        cpm_free(orig);
        return 1;
    }
    Manifest saved;
    if (!manifest_load(mpath, &saved, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_write_file(mpath, orig, orig_len);
        registry_free(&reg);
        cpm_free(orig);
        return 1;
    }
    Lockfile lock;
    if (!resolve_manifest(&reg, &saved, &lock, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_write_file(mpath, orig, orig_len);
        cpm_exit_code = 3;
        registry_free(&reg);
        cpm_free(orig);
        return 3;
    }
    char lpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    if (!lock_save(lpath, &lock)) {
        fprintf(stderr, "cpm: cannot write %s\n", lpath);
        cpm_write_file(mpath, orig, orig_len);
        lock_free(&lock);
        registry_free(&reg);
        cpm_free(orig);
        return 1;
    }
    printf("added %s %s\n", name, range);
    printf("resolved %d package(s) -> cplus.lock\n", lock.npkgs);
    this->print_deps_brief(&lock);
    if (!this->no_install) {
        InstallStats st;
        if (!install_lock(proj, &src, &lock, this->offline, this->force, &st, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            int code = cpm_exit_code;
            lock_free(&lock);
            registry_free(&reg);
            cpm_free(orig);
            return code;
        }
        install_write_integration(proj, &lock, err, sizeof(err));
        printf("installed %d package(s) into vendor/cache (%d cached); wrote vendor/cpm_deps.h\n", st.installed,
               st.cached);
    }
    lock_free(&lock);
    registry_free(&reg);
    cpm_free(orig);
    return 0;
}

int Cli::prune_vendor(const char *proj, Lockfile *lock) {
    char vendor[CPM_PATH_MAX], cache[CPM_PATH_MAX], tarballs[CPM_PATH_MAX];
    cpm_vendor_paths(proj, vendor, sizeof(vendor), cache, sizeof(cache), tarballs, sizeof(tarballs));
    DIR *d = opendir(cache);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (e->d_name[0] == '.')
                continue;
            int keep = 0;
            for (int i = 0; i < lock->npkgs; i++) {
                char want[160];
                snprintf(want, sizeof(want), "%s-%s", lock->pkgs[i].name, lock->pkgs[i].version);
                if (strcmp(e->d_name, want) == 0) {
                    keep = 1;
                    break;
                }
            }
            if (!keep) {
                char full[CPM_PATH_MAX];
                cpm_join(full, sizeof(full), cache, e->d_name);
                cpm_rm_rf(full);
            }
        }
        closedir(d);
    }
    DIR *td = opendir(tarballs);
    if (td) {
        struct dirent *e;
        while ((e = readdir(td)) != nullptr) {
            if (e->d_name[0] == '.')
                continue;
            int keep = 0;
            for (int i = 0; i < lock->npkgs; i++) {
                char want[160];
                snprintf(want, sizeof(want), "%s-%s.tar.gz", lock->pkgs[i].name, lock->pkgs[i].version);
                if (strcmp(e->d_name, want) == 0) {
                    keep = 1;
                    break;
                }
            }
            if (!keep) {
                char full[CPM_PATH_MAX];
                cpm_join(full, sizeof(full), tarballs, e->d_name);
                cpm_remove_file(full);
            }
        }
        closedir(td);
    }
    return 1;
}

int Cli::remove(void) {
    if (this->nargs < 1) {
        fprintf(stderr, "cpm: remove requires <name>\n");
        return 2;
    }
    const char *name = this->args[0];
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    size_t orig_len = 0;
    char *orig = cpm_read_file(mpath, &orig_len);
    if (!orig) {
        fprintf(stderr, "cpm: no cplus.json in %s\n", proj);
        return 1;
    }
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        cpm_free(orig);
        return 1;
    }
    if (!manifest_remove_dep(&m, name)) {
        fprintf(stderr, "cpm: package '%s' is not a direct dependency\n", name);
        cpm_free(orig);
        return 1;
    }
    if (!manifest_save(mpath, &m)) {
        fprintf(stderr, "cpm: cannot write %s\n", mpath);
        cpm_free(orig);
        return 1;
    }
    Manifest saved;
    manifest_load(mpath, &saved, err, sizeof(err));
    Lockfile lock;
    char regspec[512];
    if (saved.deps.count == 0) {
        lock_init(&lock);
        cpm_copy(lock.manifest_hash, sizeof(lock.manifest_hash), saved.raw_sha);
    } else {
        if (!this->registry_spec(&saved, regspec, sizeof(regspec))) {
            fprintf(stderr, "cpm: no registry configured to re-resolve remaining dependencies\n");
            cpm_write_file(mpath, orig, orig_len);
            cpm_free(orig);
            return 1;
        }
        RegistrySource src;
        Registry reg;
        if (!registry_source_parse(regspec, proj, &src, err, sizeof(err)) ||
            !registry_load(&src, &reg, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            cpm_write_file(mpath, orig, orig_len);
            cpm_free(orig);
            return 1;
        }
        if (!resolve_manifest(&reg, &saved, &lock, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            cpm_write_file(mpath, orig, orig_len);
            registry_free(&reg);
            cpm_free(orig);
            return 3;
        }
        registry_free(&reg);
    }
    char lpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    lock_save(lpath, &lock);
    this->prune_vendor(proj, &lock);
    install_write_integration(proj, &lock, err, sizeof(err));
    printf("removed %s\n", name);
    printf("resolved %d package(s) -> cplus.lock\n", lock.npkgs);
    lock_free(&lock);
    cpm_free(orig);
    return 0;
}

/* ---------------- resolve ---------------- */

int Cli::resolve(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    Lockfile lock;
    if (m.deps.count == 0) {
        lock_init(&lock);
        cpm_copy(lock.manifest_hash, sizeof(lock.manifest_hash), m.raw_sha);
    } else {
        char regspec[512];
        if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
            fprintf(stderr, "cpm: no registry configured (pass --registry or set CPM_REGISTRY)\n");
            return 1;
        }
        RegistrySource src;
        Registry reg;
        if (!registry_source_parse(regspec, proj, &src, err, sizeof(err)) ||
            !registry_load(&src, &reg, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            return 1;
        }
        if (!resolve_manifest(&reg, &m, &lock, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            registry_free(&reg);
            return 3;
        }
        registry_free(&reg);
    }
    char lpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    if (!lock_save(lpath, &lock)) {
        fprintf(stderr, "cpm: cannot write %s\n", lpath);
        lock_free(&lock);
        return 1;
    }
    printf("resolved %d package(s) -> cplus.lock\n", lock.npkgs);
    this->print_deps_brief(&lock);
    lock_free(&lock);
    return 0;
}

/* ---------------- install ---------------- */

int Cli::install(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char mpath[CPM_PATH_MAX], lpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    Lockfile lock;
    int have_lock = cpm_file_exists(lpath);
    int need_resolve = 0;
    if (have_lock) {
        if (!lock_load(lpath, &lock, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            return 1;
        }
        if (strcmp(lock.manifest_hash, m.raw_sha) != 0) {
            if (this->frozen || this->offline) {
                fprintf(stderr, "cpm: cplus.lock is out of date with cplus.json (run cpm resolve)\n");
                lock_free(&lock);
                return 1;
            }
            need_resolve = 1;
        }
    } else {
        if (this->frozen) {
            fprintf(stderr, "cpm: --frozen requires an existing cplus.lock\n");
            return 1;
        }
        if (this->offline) {
            fprintf(stderr, "cpm: --offline requires an existing cplus.lock\n");
            return 1;
        }
        need_resolve = 1;
    }
    if (need_resolve) {
        if (have_lock)
            lock_free(&lock);
        if (m.deps.count == 0) {
            lock_init(&lock);
            cpm_copy(lock.manifest_hash, sizeof(lock.manifest_hash), m.raw_sha);
        } else {
            char regspec[512];
            if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
                fprintf(stderr, "cpm: no registry configured (pass --registry or set CPM_REGISTRY)\n");
                return 1;
            }
            RegistrySource src;
            Registry reg;
            if (!registry_source_parse(regspec, proj, &src, err, sizeof(err)) ||
                !registry_load(&src, &reg, err, sizeof(err))) {
                fprintf(stderr, "cpm: %s\n", err);
                return 1;
            }
            if (!resolve_manifest(&reg, &m, &lock, err, sizeof(err))) {
                fprintf(stderr, "cpm: %s\n", err);
                registry_free(&reg);
                return 3;
            }
            registry_free(&reg);
        }
        if (!lock_save(lpath, &lock)) {
            fprintf(stderr, "cpm: cannot write %s\n", lpath);
            lock_free(&lock);
            return 1;
        }
        printf("resolved %d package(s) -> cplus.lock\n", lock.npkgs);
    }
    RegistrySource src;
    memset(&src, 0, sizeof(src));
    if (!this->offline && lock.npkgs > 0) {
        char regspec[512];
        if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
            fprintf(stderr, "cpm: no registry configured (pass --registry or set CPM_REGISTRY)\n");
            lock_free(&lock);
            return 1;
        }
        if (!registry_source_parse(regspec, proj, &src, err, sizeof(err))) {
            fprintf(stderr, "cpm: %s\n", err);
            lock_free(&lock);
            return 1;
        }
    }
    InstallStats st;
    if (!install_lock(proj, &src, &lock, this->offline, this->force, &st, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        int code = cpm_exit_code;
        lock_free(&lock);
        return code;
    }
    if (!install_write_integration(proj, &lock, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        lock_free(&lock);
        return 1;
    }
    printf("installed %d package(s), %d cached (total %d) -> vendor/cache\n", st.installed, st.cached, st.total);
    printf("wrote vendor/cpm_deps.h and vendor/cpm_flags.txt\n");
    lock_free(&lock);
    return 0;
}

/* ---------------- list / outdated ---------------- */

int Cli::list(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char lpath[CPM_PATH_MAX], mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Lockfile lock;
    char err[512];
    if (!lock_load(lpath, &lock, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s (run cpm resolve first)\n", err);
        return 1;
    }
    Manifest m;
    int have_manifest = manifest_load(mpath, &m, err, sizeof(err));
    char vendor[CPM_PATH_MAX], cache[CPM_PATH_MAX], tarballs[CPM_PATH_MAX];
    cpm_vendor_paths(proj, vendor, sizeof(vendor), cache, sizeof(cache), tarballs, sizeof(tarballs));
    if (this->json) {
        Buf b;
        buf_init(&b);
        buf_adds(&b, "{\n  \"packages\": [\n");
        for (int i = 0; i < lock.npkgs; i++) {
            LockPkg *p = &lock.pkgs[i];
            int direct = have_manifest && manifest_find_dep(&m, p->name) != nullptr;
            char pkg_dir[CPM_PATH_MAX];
            snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s-%s", cache, p->name, p->version);
            int installed = cpm_dir_exists(pkg_dir);
            buf_adds(&b, "    {\"name\": ");
            jwrite_str(&b, p->name);
            buf_adds(&b, ", \"version\": ");
            jwrite_str(&b, p->version);
            buf_adds(&b, ", \"source\": ");
            jwrite_str(&b, p->source);
            buf_adds(&b, ", \"integrity\": ");
            jwrite_str(&b, p->integrity);
            buf_printf(&b, ", \"direct\": %s, \"installed\": %s}", direct ? "true" : "false",
                       installed ? "true" : "false");
            if (i + 1 < lock.npkgs)
                buf_addc(&b, ',');
            buf_addc(&b, '\n');
        }
        buf_adds(&b, "  ]\n}\n");
        fputs(b.data, stdout);
        buf_free(&b);
    } else {
        printf("%-20s %-10s %-9s %s\n", "NAME", "VERSION", "KIND", "SOURCE");
        for (int i = 0; i < lock.npkgs; i++) {
            LockPkg *p = &lock.pkgs[i];
            int direct = have_manifest && manifest_find_dep(&m, p->name) != nullptr;
            char pkg_dir[CPM_PATH_MAX];
            snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s-%s", cache, p->name, p->version);
            const char *kind = direct ? "direct" : "transitive";
            char status[16];
            cpm_copy(status, sizeof(status), cpm_dir_exists(pkg_dir) ? "installed" : "pending");
            printf("%-20s %-10s %-9s %s [%s]\n", p->name, p->version, kind, p->source, status);
        }
        if (lock.npkgs == 0)
            printf("(no dependencies)\n");
    }
    lock_free(&lock);
    return 0;
}

int Cli::outdated(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char lpath[CPM_PATH_MAX], mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    Lockfile lock;
    if (!lock_load(lpath, &lock, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s (run cpm resolve first)\n", err);
        return 1;
    }
    char regspec[512];
    if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
        fprintf(stderr, "cpm: no registry configured (pass --registry or set CPM_REGISTRY)\n");
        lock_free(&lock);
        return 1;
    }
    RegistrySource src;
    Registry reg;
    if (!registry_source_parse(regspec, proj, &src, err, sizeof(err)) ||
        !registry_load(&src, &reg, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        lock_free(&lock);
        return 1;
    }
    int outdated = 0;
    if (this->json) {
        Buf b;
        buf_init(&b);
        buf_adds(&b, "{\n  \"packages\": [\n");
        for (int i = 0; i < lock.npkgs; i++) {
            LockPkg *p = &lock.pkgs[i];
            RegPackage *rp = registry_find(&reg, p->name);
            RegVersion *latest = rp ? regpackage_latest(rp) : nullptr;
            const char *latest_v = latest ? latest->version : p->version;
            int is_out = semver_cmp_str(latest_v, p->version) > 0;
            if (is_out)
                outdated++;
            buf_adds(&b, "    {\"name\": ");
            jwrite_str(&b, p->name);
            buf_adds(&b, ", \"locked\": ");
            jwrite_str(&b, p->version);
            buf_adds(&b, ", \"latest\": ");
            jwrite_str(&b, latest_v);
            buf_printf(&b, ", \"outdated\": %s}", is_out ? "true" : "false");
            if (i + 1 < lock.npkgs)
                buf_addc(&b, ',');
            buf_addc(&b, '\n');
        }
        buf_adds(&b, "  ]\n}\n");
        fputs(b.data, stdout);
        buf_free(&b);
    } else {
        for (int i = 0; i < lock.npkgs; i++) {
            LockPkg *p = &lock.pkgs[i];
            RegPackage *rp = registry_find(&reg, p->name);
            RegVersion *latest = rp ? regpackage_latest(rp) : nullptr;
            if (latest && semver_cmp_str(latest->version, p->version) > 0) {
                printf("%-20s %-10s -> %-10s (latest)\n", p->name, p->version, latest->version);
                outdated++;
            } else {
                printf("%-20s %-10s up to date\n", p->name, p->version);
            }
        }
        printf("%d of %d package(s) outdated\n", outdated, lock.npkgs);
    }
    registry_free(&reg);
    lock_free(&lock);
    return 0;
}

/* ---------------- explain ---------------- */

static void explain_tree(const Lockfile *lock, const char *name, const char *range, int depth, int is_root) {
    for (int i = 0; i < depth; i++)
        printf("  ");
    LockPkg *p = lock_find((Lockfile *)lock, name);
    if (is_root) {
        printf("%s (%s)\n", name, range);
    } else if (p) {
        printf("+ %s %s", p->name, p->version);
        if (range && range[0])
            printf(" [%s]", range);
        printf("\n");
    } else {
        printf("+ %s (unresolved)\n", name);
    }
    if (!p)
        return;
    for (int d = 0; d < p->deps.count; d++)
        explain_tree(lock, p->deps.items[d].name, p->deps.items[d].range, depth + 1, 0);
}

int Cli::explain(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char lpath[CPM_PATH_MAX], mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.lock", lpath, sizeof(lpath));
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    Lockfile lock;
    if (!lock_load(lpath, &lock, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s (run cpm resolve first)\n", err);
        return 1;
    }
    if (this->nargs == 0) {
        printf("%s %s\n", m.name, m.version);
        for (int i = 0; i < m.deps.count; i++)
            explain_tree(&lock, m.deps.items[i].name, m.deps.items[i].range, 1, 0);
        if (m.deps.count == 0)
            printf("  (no dependencies)\n");
        lock_free(&lock);
        return 0;
    }
    const char *name = this->args[0];
    LockPkg *target = lock_find(&lock, name);
    if (!target) {
        fprintf(stderr, "cpm: package '%s' is not in the dependency graph\n", name);
        lock_free(&lock);
        return 1;
    }
    printf("%s %s\n", target->name, target->version);
    printf("  required by:\n");
    int reqs = 0;
    DepSpec *direct = (DepSpec *)manifest_find_dep(&m, name);
    if (direct) {
        printf("    - %s %s (%s)\n", m.name, m.version, direct->range);
        reqs++;
    }
    for (int i = 0; i < lock.npkgs; i++) {
        LockPkg *p = &lock.pkgs[i];
        for (int d = 0; d < p->deps.count; d++) {
            if (strcmp(p->deps.items[d].name, name) == 0) {
                printf("    - %s %s (%s)\n", p->name, p->version, p->deps.items[d].range);
                reqs++;
            }
        }
    }
    if (reqs == 0)
        printf("    (nothing requires it)\n");
    printf("  selected version: %s (highest version satisfying all constraints)\n", target->version);
    printf("  source: %s\n", target->source);
    printf("  integrity: %s\n", target->integrity);
    printf("  depends on:\n");
    if (target->deps.count == 0)
        printf("    (none)\n");
    for (int d = 0; d < target->deps.count; d++) {
        LockPkg *dp = lock_find(&lock, target->deps.items[d].name);
        printf("    - %s %s (%s)\n", target->deps.items[d].name, dp ? dp->version : "?", target->deps.items[d].range);
    }
    lock_free(&lock);
    return 0;
}

/* ---------------- pack / publish ---------------- */

/* Outcome of a pack: tarball path, integrity digest and byte count. */
class PackResult {
    char tarball[CPM_PATH_MAX];
    char integrity[96];
    int files;
    size_t bytes;

    PackResult() {
        this->tarball[0] = '\0';
        this->integrity[0] = '\0';
        this->files = 0;
        this->bytes = 0;
    }
};

/* Collects project files into a reproducible .tar.gz package. */
class Packer {
    char proj[CPM_PATH_MAX];

    Packer(const char *proj) {
        cpm_copy(this->proj, sizeof(this->proj), proj);
    }

    int file_exists(const char *leaf) {
        char p[CPM_PATH_MAX];
        if (!cpm_join(p, sizeof(p), this->proj, leaf))
            return 0;
        return cpm_file_exists(p);
    }

    void add_tar_entry(TarEnt *ents, int *n, const char *rel, size_t *total_bytes) {
        if (*n >= 4000)
            return;
        char full[CPM_PATH_MAX];
        if (!cpm_join(full, sizeof(full), this->proj, rel))
            return;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode))
            return;
        size_t len = 0;
        char *data = cpm_read_file(full, &len);
        if (!data)
            return;
        ents[*n] = TarEnt();
        ents[*n].rel = cpm_strdup(rel);
        ents[*n].data = data;
        ents[*n].len = len;
        ents[*n].mode = (st.st_mode & 0111) ? 0755 : 0644;
        (*total_bytes) += len;
        (*n)++;
    }

    int pack(Manifest *m, const char *out_path, PackResult *res, char *err, size_t errcap) {
        FileList fl;
        fl_init(&fl);
        fl_push(&fl, "cplus.json");
        if (this->file_exists("README.md"))
            fl_push(&fl, "README.md");
        if (this->file_exists("LICENSE"))
            fl_push(&fl, "LICENSE");
        if (this->file_exists("LICENSE.md"))
            fl_push(&fl, "LICENSE.md");
        const char *dirs[2] = {"src", "include"};
        for (int di = 0; di < 2; di++) {
            char dpath[CPM_PATH_MAX];
            if (!cpm_join(dpath, sizeof(dpath), this->proj, dirs[di]))
                continue;
            if (!cpm_dir_exists(dpath))
                continue;
            FileList sub;
            fl_init(&sub);
            cpm_list_files(dpath, &sub);
            for (int i = 0; i < sub.n; i++) {
                char rel[CPM_PATH_MAX];
                snprintf(rel, sizeof(rel), "%s/%s", dirs[di], sub.items[i]);
                fl_push(&fl, rel);
            }
            fl_free(&sub);
        }
        int cap = fl.n;
        TarEnt *ents = (TarEnt *)malloc(sizeof(TarEnt) * (size_t)(cap > 0 ? cap : 1));
        int nents = 0;
        size_t total = 0;
        for (int i = 0; i < fl.n; i++)
            this->add_tar_entry(ents, &nents, fl.items[i], &total);
        if (nents == 0) {
            fl_free(&fl);
            cpm_free(ents);
            cpm_copy(err, errcap, "no files to pack");
            return 0;
        }
        unsigned long long mtime = 0;
        const char *sde = getenv("SOURCE_DATE_EPOCH");
        if (sde && sde[0])
            mtime = strtoull(sde, nullptr, 10);
        char outdir[CPM_PATH_MAX];
        cpm_dirname(out_path, outdir, sizeof(outdir));
        if (strcmp(outdir, ".") != 0)
            cpm_mkdir_p(outdir);
        char terr[256];
        int ok = tar_gz_write(out_path, ents, nents, mtime, terr, sizeof(terr));
        fl_free(&fl);
        for (int i = 0; i < nents; i++) {
            cpm_free((void *)ents[i].rel);
            cpm_free((void *)ents[i].data);
        }
        cpm_free(ents);
        if (!ok) {
            cpm_copy(err, errcap, terr);
            return 0;
        }
        char hex[65];
        if (!cpm_sha256_file(out_path, hex)) {
            cpm_copy(err, errcap, "cannot hash packed tarball");
            return 0;
        }
        struct stat st;
        stat(out_path, &st);
        cpm_copy(res->tarball, sizeof(res->tarball), out_path);
        snprintf(res->integrity, sizeof(res->integrity), "sha256:%s", hex);
        res->files = nents;
        res->bytes = (size_t)st.st_size;
        (void)m;
        return 1;
    }
};

int Cli::pack(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    char outpath[CPM_PATH_MAX];
    if (this->out[0]) {
        cpm_copy(outpath, sizeof(outpath), this->out);
    } else {
        char dist[CPM_PATH_MAX];
        proj_path(proj, "dist", dist, sizeof(dist));
        snprintf(outpath, sizeof(outpath), "%s/%s-%s.tar.gz", dist, m.name, m.version);
    }
    PackResult res;
    memset(&res, 0, sizeof(res));
    Packer packer = Packer(proj);
    if (!packer.pack(&m, outpath, &res, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    if (this->json) {
        Buf b;
        buf_init(&b);
        buf_adds(&b, "{\"name\": ");
        jwrite_str(&b, m.name);
        buf_adds(&b, ", \"version\": ");
        jwrite_str(&b, m.version);
        buf_adds(&b, ", \"tarball\": ");
        jwrite_str(&b, res.tarball);
        buf_adds(&b, ", \"integrity\": ");
        jwrite_str(&b, res.integrity);
        buf_printf(&b, ", \"files\": %d, \"bytes\": %zu}\n", res.files, res.bytes);
        fputs(b.data, stdout);
        buf_free(&b);
    } else {
        printf("packed %s %s -> %s (%d files, %zu bytes)\n", m.name, m.version, res.tarball, res.files, res.bytes);
        printf("%s\n", res.integrity);
    }
    return 0;
}

static int registry_add_version(const char *reg_dir, const Manifest *m, const char *tarball_rel, const char *integrity,
                                char *err, size_t errcap) {
    char ipath[CPM_PATH_MAX];
    cpm_join(ipath, sizeof(ipath), reg_dir, "index.json");
    JVal *root = nullptr;
    if (cpm_file_exists(ipath)) {
        size_t len = 0;
        char *data = cpm_read_file(ipath, &len);
        if (!data) {
            cpm_copy(err, errcap, "cannot read registry index");
            return 0;
        }
        char jerr[256];
        root = jparse(data, jerr, sizeof(jerr));
        cpm_free(data);
        if (!root) {
            snprintf(err, errcap, "invalid registry index: %s", jerr);
            return 0;
        }
    } else {
        root = jnew_obj();
        jobj_set(root, "schema", jnew_num(1));
        jobj_set(root, "packages", jnew_obj());
    }
    JVal *pkgs = jobj_get_mut(root, "packages");
    if (!pkgs || pkgs->type != J_OBJ) {
        pkgs = jnew_obj();
        jobj_set(root, "packages", pkgs);
    }
    JVal *pkg = jobj_get_mut(pkgs, m->name);
    if (!pkg) {
        pkg = jnew_obj();
        jobj_set(pkgs, m->name, pkg);
    }
    if (m->description[0] || !jobj_get_mut(pkg, "description"))
        jobj_set(pkg, "description", jnew_str(m->description));
    JVal *versions = jobj_get_mut(pkg, "versions");
    if (!versions) {
        versions = jnew_obj();
        jobj_set(pkg, "versions", versions);
    }
    JVal *v = jnew_obj();
    jobj_set(v, "tarball", jnew_str(tarball_rel));
    jobj_set(v, "integrity", jnew_str(integrity));
    jobj_set(v, "dependencies", deps_to_json(&m->deps));
    jobj_set(versions, m->version, v);
    Buf b;
    buf_init(&b);
    jwrite(&b, root, 0);
    buf_addc(&b, '\n');
    jfree(root);
    int ok = cpm_write_file(ipath, b.data, b.len);
    if (!ok)
        snprintf(err, errcap, "cannot write %s", ipath);
    buf_free(&b);
    return ok;
}

int Cli::publish(void) {
    char proj[CPM_PATH_MAX];
    if (!realpath(this->dir[0] ? this->dir : ".", proj))
        cpm_copy(proj, sizeof(proj), this->dir[0] ? this->dir : ".");
    char mpath[CPM_PATH_MAX];
    proj_path(proj, "cplus.json", mpath, sizeof(mpath));
    Manifest m;
    char err[512];
    if (!manifest_load(mpath, &m, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    char regspec[512];
    if (!this->registry_spec(&m, regspec, sizeof(regspec))) {
        fprintf(stderr, "cpm: no registry configured (pass --registry <local-dir>)\n");
        return 1;
    }
    RegistrySource src;
    if (!registry_source_parse(regspec, proj, &src, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    if (src.is_http) {
        fprintf(stderr, "cpm: publish requires a local registry directory (HTTP publishing is not implemented)\n");
        return 1;
    }
    char outpath[CPM_PATH_MAX];
    if (this->out[0]) {
        cpm_copy(outpath, sizeof(outpath), this->out);
    } else {
        char dist[CPM_PATH_MAX];
        proj_path(proj, "dist", dist, sizeof(dist));
        snprintf(outpath, sizeof(outpath), "%s/%s-%s.tar.gz", dist, m.name, m.version);
    }
    PackResult res;
    memset(&res, 0, sizeof(res));
    Packer packer = Packer(proj);
    if (!packer.pack(&m, outpath, &res, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    char tbdir[CPM_PATH_MAX];
    cpm_join(tbdir, sizeof(tbdir), src.base, "tarballs");
    if (!cpm_mkdir_p(tbdir)) {
        fprintf(stderr, "cpm: cannot create %s\n", tbdir);
        return 1;
    }
    char rel[512];
    snprintf(rel, sizeof(rel), "tarballs/%s-%s.tar.gz", m.name, m.version);
    char dest[CPM_PATH_MAX];
    cpm_join(dest, sizeof(dest), src.base, rel);
    if (!cpm_copy_file(res.tarball, dest)) {
        fprintf(stderr, "cpm: cannot copy %s to %s\n", res.tarball, dest);
        return 1;
    }
    if (!registry_add_version(src.base, &m, rel, res.integrity, err, sizeof(err))) {
        fprintf(stderr, "cpm: %s\n", err);
        return 1;
    }
    printf("published %s %s -> %s\n", m.name, m.version, dest);
    printf("%s\n", res.integrity);
    return 0;
}

/* ---------------- main ---------------- */

int Cli::parse(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_usage(stdout);
            return 2;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            printf("cpm %s\n", CPM_VERSION);
            return 2;
        } else if (strcmp(a, "--selftest") == 0) {
            cpm_copy(this->command, sizeof(this->command), "--selftest");
        } else if (strcmp(a, "--registry") == 0 && i + 1 < argc) {
            cpm_copy(this->registry, sizeof(this->registry), argv[++i]);
        } else if (strcmp(a, "-C") == 0 && i + 1 < argc) {
            cpm_copy(this->dir, sizeof(this->dir), argv[++i]);
        } else if (strcmp(a, "--out") == 0 && i + 1 < argc) {
            cpm_copy(this->out, sizeof(this->out), argv[++i]);
        } else if (strcmp(a, "--name") == 0 && i + 1 < argc) {
            cpm_copy(this->name, sizeof(this->name), argv[++i]);
        } else if (strcmp(a, "--offline") == 0) {
            this->offline = 1;
        } else if (strcmp(a, "--frozen") == 0) {
            this->frozen = 1;
        } else if (strcmp(a, "--force") == 0) {
            this->force = 1;
        } else if (strcmp(a, "--json") == 0) {
            this->json = 1;
        } else if (strcmp(a, "--no-install") == 0) {
            this->no_install = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cpm: unknown option %s\n", a);
            return -1;
        } else if (this->command[0] == '\0') {
            cpm_copy(this->command, sizeof(this->command), a);
        } else if (this->nargs < 6) {
            cpm_copy(this->args[this->nargs++], sizeof(this->args[0]), a);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    Cli c = Cli();
    int pr = c.parse(argc, argv);
    if (pr == 2)
        return 0;
    if (pr < 0)
        return 2;
    if (c.command[0] == '\0') {
        print_usage(stderr);
        return 2;
    }
    if (c.dir[0] && chdir(c.dir) != 0) {
        fprintf(stderr, "cpm: cannot change directory to %s\n", c.dir);
        return 1;
    }
    if (strcmp(c.command, "--selftest") == 0) {
        return cpm_selftest();
    } else if (strcmp(c.command, "init") == 0) {
        return c.init();
    } else if (strcmp(c.command, "add") == 0) {
        return c.add();
    } else if (strcmp(c.command, "remove") == 0 || strcmp(c.command, "rm") == 0) {
        return c.remove();
    } else if (strcmp(c.command, "resolve") == 0 || strcmp(c.command, "lock") == 0) {
        return c.resolve();
    } else if (strcmp(c.command, "install") == 0) {
        return c.install();
    } else if (strcmp(c.command, "list") == 0 || strcmp(c.command, "ls") == 0) {
        return c.list();
    } else if (strcmp(c.command, "outdated") == 0) {
        return c.outdated();
    } else if (strcmp(c.command, "explain") == 0) {
        return c.explain();
    } else if (strcmp(c.command, "pack") == 0) {
        return c.pack();
    } else if (strcmp(c.command, "publish") == 0) {
        return c.publish();
    } else if (strcmp(c.command, "version") == 0) {
        printf("cpm %s\n", CPM_VERSION);
        return 0;
    }
    fprintf(stderr, "cpm: unknown command '%s' (try cpm --help)\n", c.command);
    return 2;
}
