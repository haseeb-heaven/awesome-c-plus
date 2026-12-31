/* cgit — Git-compatible version control written in C+.
 *
 * A self-contained implementation of the git object model (SHA-1 + zlib
 * loose objects, packfiles with OFS/REF deltas, trees, commits, tags), the
 * v2 index, refs/reflogs, a Myers diff, diff3 three-way merges, .gitignore
 * matching and local/file:// + smart HTTP transports.
 *
 * Modern C+ layout: the object model is the Oid/Repo/Tree/TreeEnt/Commit
 * classes (object.hp), the index is Index/IndexEnt (index.hp), buffers are
 * the Buf/StrVec classes (util.hp) over the stdlib checked heap, the line
 * diff is LineView/LineMatch/DiffOp (diff.hp) with CTL vector line tables,
 * ignore rules are IgnoreRule/Ignores (ignore.hp), merges run through
 * MergeCtx (merge.hp), SHA-1 is the Sha1 class (sha1.hp) and the command
 * line lives in the Cli class below.
 */
#include <fnmatch.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#define CGIT_ST_CTIM(st) ((st).st_ctimespec)
#define CGIT_ST_MTIM(st) ((st).st_mtimespec)
#else
#define CGIT_ST_CTIM(st) ((st).st_ctim)
#define CGIT_ST_MTIM(st) ((st).st_mtim)
#endif

#include "util.hp"
#include "sha1.hp"
#include "zlibio.hp"
#include "object.hp"
#include "refs.hp"
#include "index.hp"
#include "ignore.hp"
#include "diff.hp"
#include "worktree.hp"
#include "merge.hp"
#include "cmd_core.hp"
#include "cmd_sync.hp"
#include "http.hp"
#include "cmd_transport.hp"
#include "selftest.hp"

/* The cgit command-line front end: usage text, command dispatch and main. */
class Cli {
    void print_usage(FILE *out) {
        fprintf(out,
                "cgit %s — Git-compatible version control (C+)\n"
                "\n"
                "usage: cgit [-C <dir>] <command> [<args>]\n"
                "\n"
                "start a working area\n"
                "   init [--bare] [-b <branch>] [<dir>]   create an empty repository\n"
                "   clone [--bare] [--branch <b>] <url|path> [<dir>]\n"
                "                                         clone a repository (local, file://, smart HTTP)\n"
                "\n"
                "work on the current change\n"
                "   add [-A|-u] <paths...>                stage file contents for the next commit\n"
                "   rm [--cached] <paths...>              remove files from the index and worktree\n"
                "   restore [--staged] [--source <rev>] [--] <paths...>\n"
                "                                         restore worktree/index files\n"
                "   reset [--soft|--mixed|--hard] [<rev>] [-- <paths>...]\n"
                "                                         move HEAD and optionally index/worktree\n"
                "\n"
                "examine the history and state\n"
                "   status [-s|--short] [--porcelain]     show working tree status\n"
                "   log [--oneline] [--parents] [--stat] [-n <N>] [--all] [<rev>]\n"
                "                                         show commit logs\n"
                "   diff [--staged] [--stat] [--name-only] [--name-status] [--exit-code]\n"
                "        [<rev>] [<rev2>] [-- <paths>...]  show changes\n"
                "   show [--stat] [<rev>]                 show a commit and its diff\n"
                "   branch [-v|-a|-d|-D] [<name> [<start>]]\n"
                "                                         list, create or delete branches\n"
                "   tag [-a -m <msg> | -d | -l [<pattern>]] [<name> [<rev>]]\n"
                "                                         list, create or delete tags\n"
                "   fsck                                  verify loose object hashes\n"
                "\n"
                "grow, mark and tweak your history\n"
                "   commit -m <msg> [-a] [--allow-empty] [--author \"Name <email>\"]\n"
                "                                         record changes to the repository\n"
                "   merge [-m <msg>] <branch|commit>      join development histories (ff + 3-way)\n"
                "   checkout [-b <new>] <branch|commit>   switch branches or restore files\n"
                "   checkout <rev> -- <paths...>          restore paths from a revision\n"
                "   switch [-c <new>] <branch>            switch branches\n"
                "\n"
                "collaborate\n"
                "   remote add <name> <url> | remote -v | remote remove <name>\n"
                "   fetch [<remote> [<branch>]]           download objects and refs\n"
                "   pull [<remote> [<branch>]]            fetch and integrate\n"
                "   push [--force] [<remote> [<branch>]]  update remote refs (local/file:// remotes)\n"
                "\n"
                "plumbing\n"
                "   cat-file (-t|-s|-p|-e) <object>       show object type/size/content\n"
                "   rev-parse [--short[=N]] <rev>         resolve a revision to an object id\n"
                "   ls-files [-s]                         list index entries\n"
                "   hash-object [-t <type>] [-w] <file>   compute/write an object id\n"
                "\n"
                "other\n"
                "   --selftest                            run built-in unit checks\n"
                "   --version                             print version\n"
                "   --help                                this text\n"
                "\n"
                "Limitations: no rebase/cherry-pick/stash/submodules; push is implemented for\n"
                "local and file:// remotes only; clone supports local repos and smart HTTP v0.\n",
                CGIT_VERSION);
    }

    int dispatch(int argc, char **argv) {
        const char *cmd = argv[0];
        int rest_argc = argc - 1;
        char **rest = argv + 1;
        if (cg_streq(cmd, "init"))
            return cmd_init(rest_argc, rest);
        if (cg_streq(cmd, "add"))
            return cmd_add(rest_argc, rest);
        if (cg_streq(cmd, "status"))
            return cmd_status(rest_argc, rest);
        if (cg_streq(cmd, "commit"))
            return cmd_commit(rest_argc, rest);
        if (cg_streq(cmd, "log"))
            return cmd_log(rest_argc, rest);
        if (cg_streq(cmd, "diff"))
            return cmd_diff(rest_argc, rest);
        if (cg_streq(cmd, "show"))
            return cmd_show(rest_argc, rest);
        if (cg_streq(cmd, "branch"))
            return cmd_branch(rest_argc, rest);
        if (cg_streq(cmd, "tag"))
            return cmd_tag(rest_argc, rest);
        if (cg_streq(cmd, "checkout"))
            return cmd_checkout(rest_argc, rest);
        if (cg_streq(cmd, "restore"))
            return cmd_restore(rest_argc, rest);
        if (cg_streq(cmd, "reset"))
            return cmd_reset(rest_argc, rest);
        if (cg_streq(cmd, "merge"))
            return cmd_merge(rest_argc, rest);
        if (cg_streq(cmd, "remote"))
            return cmd_remote(rest_argc, rest);
        if (cg_streq(cmd, "clone"))
            return cmd_clone(rest_argc, rest);
        if (cg_streq(cmd, "fetch"))
            return cmd_fetch(rest_argc, rest);
        if (cg_streq(cmd, "pull"))
            return cmd_pull(rest_argc, rest);
        if (cg_streq(cmd, "push"))
            return cmd_push(rest_argc, rest);
        if (cg_streq(cmd, "cat-file"))
            return cmd_cat_file(rest_argc, rest);
        if (cg_streq(cmd, "rev-parse"))
            return cmd_rev_parse(rest_argc, rest);
        if (cg_streq(cmd, "ls-files"))
            return cmd_ls_files(rest_argc, rest);
        if (cg_streq(cmd, "hash-object"))
            return cmd_hash_object(rest_argc, rest);
        if (cg_streq(cmd, "rm"))
            return cmd_rm(rest_argc, rest);
        if (cg_streq(cmd, "fsck"))
            return cmd_fsck(rest_argc, rest);
        if (cg_streq(cmd, "switch")) {
            /* switch [-c <new>] [-C <new>] <branch> maps onto checkout */
            char **mapped = (char **)cg_alloc((size_t)(rest_argc + 2) * sizeof(char *));
            int n = 0;
            int i;
            int rc;
            for (i = 0; i < rest_argc; i++) {
                if (cg_streq(rest[i], "-c") || cg_streq(rest[i], "-C"))
                    mapped[n++] = (char *)"-b";
                else
                    mapped[n++] = rest[i];
            }
            rc = cmd_checkout(n, mapped);
            cg_free(mapped);
            return rc;
        }
        fprintf(stderr, "cgit: '%s' is not a cgit command. See 'cgit --help'.\n", cmd);
        return 1;
    }

  public:
    int run(int argc, char **argv) {
        int i = 1;
        int rc;
        curl_global_init(CURL_GLOBAL_DEFAULT);
        while (i < argc) {
            if (cg_streq(argv[i], "-C")) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "fatal: option '-C' requires a value\n");
                    curl_global_cleanup();
                    return 129;
                }
                if (chdir(argv[i + 1]) != 0) {
                    fprintf(stderr, "fatal: cannot change to '%s'\n", argv[i + 1]);
                    curl_global_cleanup();
                    return 128;
                }
                i += 2;
            } else if (cg_streq(argv[i], "--version") || cg_streq(argv[i], "-v")) {
                printf("cgit version %s\n", CGIT_VERSION);
                curl_global_cleanup();
                return 0;
            } else if (cg_streq(argv[i], "--help") || cg_streq(argv[i], "-h") || cg_streq(argv[i], "help")) {
                this->print_usage(stdout);
                curl_global_cleanup();
                return 0;
            } else if (cg_streq(argv[i], "--selftest")) {
                rc = run_selftest();
                curl_global_cleanup();
                return rc;
            } else {
                break;
            }
        }
        if (i >= argc) {
            this->print_usage(stdout);
            curl_global_cleanup();
            return 1;
        }
        rc = this->dispatch(argc - i, argv + i);
        pack_cache_clear();
        curl_global_cleanup();
        return rc;
    }
};

int main(int argc, char **argv) {
    Cli cli = Cli();
    return cli.run(argc, argv);
}
