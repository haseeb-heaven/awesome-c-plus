/*
 * main.cp — cwriter command line: editor launcher, converters, PNG renderer,
 * layout dumper, search/replace, statistics, validation and self-tests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cwriter.hp"
#include "cwriter_io.hp"
#include "cwriter_layout.hp"
#include "cwriter.h"

class CwCli {
    CwDocumentIO io;
    CwCwdCodec codec;
    CwExporter ex;
    CwMarkdownImporter mdi;
    CwHtmlImporter hti;
    int g_pass;
    int g_fail;

    CwCli(void) {
        this->g_pass = 0;
        this->g_fail = 0;
    }

    const char *cw_version(void) {
        return "1.0.0";
    }

    int fonts_ready(void) {
        CwFonts *fp = &g_fonts;
        return fp->ready();
    }

    const char *base_name(const char *path) {
        const char *slash = strrchr(path, '/');
        return slash != NULL ? slash + 1 : path;
    }
    void print_version(void) {
        printf("cwriter %s\n", this->cw_version());
        printf("language: C+ (Modern C+, safe mode)\n");
        printf("formats: cwd (native), Markdown, HTML, RTF\n");
        printf("gui: SDL3 + stb_truetype\n");
    }

    void print_help(void) {
        printf("cwriter %s - rich-text document editor for C+\n\n", this->cw_version());
        printf("usage:\n");
        printf("  cwriter [<document>]                     open the editor (new document if omitted)\n");
        printf("  cwriter --convert <in> --to <fmt> [-o <out>]\n");
        printf("                                           convert between cwd, md, html, rtf, txt\n");
        printf("  cwriter --render <in> --png <out> [--page N | --preview] [--zoom Z]\n");
        printf("                                           render a page (or all pages) to PNG\n");
        printf("  cwriter --layout <in> [--page N]         print laid-out lines as TSV\n");
        printf("  cwriter --stats <in>                     print document statistics as JSON\n");
        printf("  cwriter --find <in> <query>              list matches (case-insensitive)\n");
        printf("  cwriter --replace <in> <query> <text> [-o out]   replace all matches\n");
        printf("  cwriter --check <in>                     validate a document\n");
        printf("  cwriter --selftest                       run the built-in test suite\n");
        printf("  cwriter --version | --help\n\n");
        printf("options:\n");
        printf("  -o, --output <path>   output file (default: stdout for --convert/--replace)\n");
        printf("  --to <fmt>            output format: cwd | md | html | rtf | txt\n");
        printf("  --png <path>          PNG destination for --render\n");
        printf("  --page <N>            page number for --render/--layout (default 1)\n");
        printf("  --preview             render every page in a print-preview grid\n");
        printf("  --zoom <Z>            scale factor for --render (default 1.0, preview 0.5)\n");
        printf("  --gui-shot <path>     open the editor, save a window screenshot, exit\n");
        printf("  --title <text>        document title used by HTML export\n\n");
        printf("editor keys:\n");
        printf("  Cmd+B/I/U bold/italic/underline     Cmd+Z / Cmd+Shift+Z undo / redo\n");
        printf("  Cmd+F find & replace bar            Cmd+S save as .cwd\n");
        printf("  Cmd+P print preview                 Cmd+A select all\n");
        printf("  Enter new paragraph, Backspace/Delete, Shift+arrows select, toolbar clicks\n\n");
        printf("input formats are detected by extension: .cwd/.json, .md/.markdown, .html/.htm\n");
    }

    int cmd_convert(CwDoc *doc, const char *in_path, CPLUS_NULLABLE const char *fmt, CPLUS_NULLABLE const char *out_path) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        if (out_path == NULL || strcmp(out_path, "-") == 0) {
            CPLUS_NULLABLE char *out = NULL;
            if (strcmp(fmt, "md") == 0 || strcmp(fmt, "markdown") == 0) out = this->ex.to_markdown(doc);
            else if (strcmp(fmt, "html") == 0 || strcmp(fmt, "htm") == 0) out = this->ex.to_html(doc);
            else if (strcmp(fmt, "rtf") == 0) out = this->ex.to_rtf(doc);
            else if (strcmp(fmt, "cwd") == 0) out = this->codec.to_cwd(doc);
            else if (strcmp(fmt, "txt") == 0 || strcmp(fmt, "text") == 0) out = this->ex.to_text(doc);
            else {
                fprintf(stderr, "cwriter: unknown output format: %s\n", fmt);
                return 2;
            }
            if (out == NULL) {
                fprintf(stderr, "cwriter: out of memory\n");
                return 1;
            }
            fputs(out, stdout);
            cw_mem_free(out);
            return 0;
        }
        if (!this->io.save_file(doc, out_path, fmt, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        return 0;
    }

    int cmd_render(CwDoc *doc, const char *in_path, CPLUS_NULLABLE const char *png, int page, int preview, float zoom) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        if (png == NULL) {
            fprintf(stderr, "cwriter: --render needs --png <out>\n");
            return 2;
        }
        float z = zoom > 0.0f ? zoom : (preview ? 0.5f : 1.0f);
        int pg = preview ? 0 : page;
        if (!cw_render_png(doc, pg, png, z, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        printf("rendered %s -> %s\n", this->base_name(in_path), png);
        return 0;
    }

    int cmd_layout(CwDoc *doc, const char *in_path, int only_page) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        CwLayout L = CwLayout();
        L.build(doc);
        printf("pages=%d page_w=%d page_h=%d\n", L.page_count, L.page_w, L.page_h);
        for (int i = 0; i < L.nlines; i++) {
            const CwLine *ln = &L.lines[i];
            if (only_page > 0 && ln->page != only_page) continue;
            char txt[512];
            int tl = 0;
            const CwText *t = (ln->cell >= 0) ? &doc->blocks[ln->block].cells[ln->cell] : &doc->blocks[ln->block].text;
            if (ln->cell >= 0 && ln->block >= 0 && ln->block < doc->nblocks) {
                if (doc->blocks[ln->block].kind != CW_KIND_TABLE) t = NULL;
            } else if (ln->block >= 0 && ln->block < doc->nblocks) {
                if (doc->blocks[ln->block].kind == CW_KIND_TABLE || doc->blocks[ln->block].kind == CW_KIND_IMAGE) t = NULL;
            }
            if (t != NULL) {
                for (int p = ln->pos_start; p < ln->pos_end && tl < (int)sizeof(txt) - 1; p++) txt[tl++] = t->text[p];
            }
            txt[tl] = '\0';
            for (int k = 0; k < tl; k++) {
                if (txt[k] == '\t' || txt[k] == '\n') txt[k] = ' ';
            }
            printf("%d\t%d\t%d\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t%s\n", ln->page, ln->block, ln->cell, ln->size, ln->x, ln->y,
                   ln->w, ln->h, txt);
        }
        for (int i = 0; i < L.nimages; i++) {
            const CwImageBox *ib = &L.images[i];
            if (only_page > 0 && ib->page != only_page) continue;
            printf("%d\t%d\t%d\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t[image]\n", ib->page, ib->block, -2, 0, ib->x, ib->y, ib->w, ib->h);
        }
        L.drop();
        return 0;
    }

    int cmd_stats(CwDoc *doc, const char *in_path) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        CwStats st = CwStats();
        doc->stats(&st);
        CwLayout L = CwLayout();
        L.build(doc);
        st.pages = L.page_count;
        L.drop();
        printf("{\"blocks\":%d,\"headings\":%d,\"paragraphs\":%d,\"bullets\":%d,\"numbered\":%d,\"tables\":%d,\"images\":%d,\"words\":%d,\"chars\":%d,\"pages\":%d}\n",
               st.blocks, st.headings, st.paragraphs, st.bullets, st.numbered, st.tables, st.images, st.words, st.chars,
               st.pages);
        return 0;
    }

    int cmd_find(CwDoc *doc, const char *in_path, const char *query) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        CwMatch matches[512];
        int n = doc->find(query, 0, -1, 0, matches, 512);
        int total = 0;
        for (int i = 0; i < n; i++) {
            char ctx[160];
            int cl = 0;
            CwText *t = doc->text(matches[i].block, matches[i].cell);
            if (t != NULL) {
                int a = matches[i].pos - 24;
                if (a < 0) a = 0;
                int b = matches[i].pos + matches[i].len + 24;
                if (b > t->len) b = t->len;
                for (int p = a; p < b && cl < (int)sizeof(ctx) - 1; p++) ctx[cl++] = t->text[p];
            } else {
                ctx[0] = '\0';
            }
            ctx[cl] = '\0';
            for (int k = 0; k < cl; k++) {
                if (ctx[k] == '\t' || ctx[k] == '\n') ctx[k] = ' ';
            }
            printf("%d\t%d\t%d\t%d\t%s\n", matches[i].block, matches[i].cell, matches[i].pos, matches[i].len, ctx);
            total++;
        }
        printf("matches=%d\n", total);
        return 0;
    }

    int cmd_replace(CwDoc *doc, const char *in_path, const char *query, const char *repl, CPLUS_NULLABLE const char *out_path) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: %s\n", err);
            return 1;
        }
        int count = 0;
        doc->replace_all(query, repl, &count);
        printf("replaced=%d\n", count);
        if (out_path != NULL) {
            const char *ext = "cwd";
            size_t l = strlen(out_path);
            if (l > 4 && strcmp(out_path + l - 4, ".md") == 0) ext = "md";
            else if (l > 5 && strcmp(out_path + l - 5, ".html") == 0) ext = "html";
            else if (l > 4 && strcmp(out_path + l - 4, ".rtf") == 0) ext = "rtf";
            else if (l > 4 && strcmp(out_path + l - 4, ".txt") == 0) ext = "txt";
            if (!this->io.save_file(doc, out_path, ext, err, (int)sizeof(err))) {
                fprintf(stderr, "cwriter: %s\n", err);
                return 1;
            }
        }
        return 0;
    }

    int cmd_check(CwDoc *doc, const char *in_path) {
        char err[256];
        err[0] = '\0';
        if (!this->io.load_file(doc, in_path, err, (int)sizeof(err))) {
            fprintf(stderr, "cwriter: invalid document: %s\n", err);
            return 1;
        }
        CwLayout L = CwLayout();
        L.build(doc);
        printf("OK blocks=%d pages=%d\n", doc->nblocks, L.page_count);
        L.drop();
        return 0;
    }

    void check(int cond, const char *name) {
        if (cond) {
            this->g_pass++;
        } else {
            this->g_fail++;
            printf("FAIL: %s\n", name);
        }
    }

    void test_build_sample(CwDoc *d) {
        d->clear();
        CwBlock *blk = d->new_block(-1, CW_KIND_HEADING);
        blk->level = 1;
        blk->append_text("The Field Guide", 15, 0);
        blk = d->new_block(-1, CW_KIND_PARA);
        blk->append_text("C+ makes documents ", 19, 0);
        blk->append_text("fast", 4, CW_STYLE_BOLD);
        blk->append_text(" and ", 5, 0);
        blk->append_text("safe", 4, CW_STYLE_ITALIC);
        blk->append_text(".", 1, 0);
        blk = d->new_block(-1, CW_KIND_BULLET);
        blk->append_text("First bullet", 12, 0);
        blk = d->new_block(-1, CW_KIND_BULLET);
        blk->append_text("Second bullet", 13, 0);
        blk = d->new_block(-1, CW_KIND_NUMBERED);
        blk->append_text("One", 3, 0);
        blk = d->new_block(-1, CW_KIND_NUMBERED);
        blk->append_text("Two", 3, 0);
        blk = d->new_block(-1, CW_KIND_TABLE);
        d->ensure_cells(d->nblocks - 1, 2, 2);
        blk->set_cell(0, 0, "Metric", CW_STYLE_BOLD);
        blk->set_cell(0, 1, "Value", CW_STYLE_BOLD);
        blk->set_cell(1, 0, "Pages", 0);
        blk->set_cell(1, 1, "3", 0);
    }

    int run_selftest(void) {
        this->g_pass = 0;
        this->g_fail = 0;
        CwText t = CwText();
    
        t.insert(0, "hello world", 11, 0);
        t.erase(5, 11);
        this->check(t.len == 5 && strcmp(t.text, "hello") == 0, "text delete");
        t.insert(5, "!", 1, CW_STYLE_BOLD);
        this->check(t.len == 6 && t.style[5] == CW_STYLE_BOLD, "text insert + style");
        t.set_flag(0, 5, CW_STYLE_ITALIC, 1);
        this->check(t.span_has_flag(0, 5, CW_STYLE_ITALIC) == 1 && t.span_has_flag(0, 6, CW_STYLE_ITALIC) == 0,
              "style flags span");
    

        CwDoc d = CwDoc();
        d.reset();
        this->check(d.nblocks == 1 && d.blocks[0].kind == CW_KIND_PARA, "new doc has one paragraph");
        d.insert(0, -1, 0, "alpha beta", 10, 0);
        this->io.snapshot(&d);
        d.toggle_style(0, -1, 0, 5, CW_STYLE_BOLD);
        this->check(d.blocks[0].text.style[0] == CW_STYLE_BOLD && d.blocks[0].text.style[6] == 0, "toggle bold range");
        this->io.snapshot(&d);
        d.toggle_style(0, -1, 0, 5, CW_STYLE_BOLD);
        this->check(d.blocks[0].text.style[0] == 0, "toggle bold off");
        int nb = d.enter(0, -1, 5);
        this->check(nb == 1 && d.nblocks == 2, "enter splits block");
        this->check(strcmp(d.blocks[0].text.text, "alpha") == 0 && strcmp(d.blocks[1].text.text, " beta") == 0, "enter split text");
        int merged = d.backspace_block(1);
        this->check(merged == 0 && d.nblocks == 1 && strcmp(d.blocks[0].text.text, "alpha beta") == 0, "backspace merges block");
        this->io.snapshot(&d);
        d.set_kind(0, CW_KIND_HEADING, 2);
        this->check(d.blocks[0].kind == CW_KIND_HEADING && d.blocks[0].level == 2, "set heading kind");
        d.set_kind(0, CW_KIND_BULLET, 0);
        int nb2 = d.enter(0, -1, 5);
        this->check(nb2 == 1 && d.blocks[1].kind == CW_KIND_BULLET, "enter in list inherits bullet");
        d.enter(1, -1, 0);
        d.set_align(0, CW_ALIGN_CENTER);
        this->check(d.blocks[0].align == CW_ALIGN_CENTER, "set align");
        d.clear();

        /* selection delete across blocks + undo/redo */
        d.reset();
        d.insert(0, -1, 0, "first block", 11, 0);
        d.enter(0, -1, 5);
        d.insert(1, -1, 0, " second block", 13, 0);
        this->io.snapshot(&d);
        CwPos a = CwPos();
        a.block = 0;
        a.cell = -1;
        a.pos = 3;
        CwPos b = CwPos();
        b.block = 1;
        b.cell = -1;
        b.pos = 7;
        d.delete_selection(a, b);
        this->check(d.nblocks == 1 && strcmp(d.blocks[0].text.text, "fir block block") == 0, "delete selection across blocks");
        this->check(this->io.undo(&d) == 1, "undo returns 1");
        this->check(d.nblocks == 2 && strcmp(d.blocks[1].text.text, " second block block") == 0, "undo restores blocks");
        this->check(this->io.redo(&d) == 1 && d.nblocks == 1, "redo reapplies");
        this->io.snapshot(&d);
        d.insert(0, -1, 0, "X", 1, 0);
        this->check(this->io.redo(&d) == 0, "new edit clears redo");
        this->check(this->io.undo(&d) == 1 && strcmp(d.blocks[0].text.text, "fir block block") == 0, "undo after new edit");
        d.clear();

        /* tables, images, find/replace, stats */
        d.reset();
        this->test_build_sample(&d);
        int tb = 6;
        this->check(d.blocks[tb].kind == CW_KIND_TABLE && d.blocks[tb].rows == 2 && d.blocks[tb].cols == 2, "table block");
        CwText *tc = &d.blocks[tb].cells[3];
        this->check(strcmp(tc->text, "3") == 0, "table cell content");
        this->check(d.insert_image(tb, "/tmp/missing.png", 300) == tb + 1, "insert image block");
        this->check(d.blocks[tb + 1].kind == CW_KIND_IMAGE && d.blocks[tb + 1].img_width == 300, "image fields");
        CwStats st = CwStats();
        d.stats(&st);
        this->check(st.headings == 1 && st.paragraphs == 1 && st.bullets == 2 && st.numbered == 2 && st.tables == 1 && st.images == 1,
              "stats block counts");
        CwMatch ms[16];
        int nm = d.find("BULLET", 0, -1, 0, ms, 16);
        this->check(nm == 2, "find case-insensitive");
        int rc = 0;
        this->io.snapshot(&d);
        d.replace_all("bullet", "item", &rc);
        this->check(rc == 2 && strcmp(d.blocks[2].text.text, "First item") == 0, "replace all");
        this->check(this->io.undo(&d) == 1 && strcmp(d.blocks[2].text.text, "First bullet") == 0, "undo replace all");

        /* exports */
        char *md = this->ex.to_markdown(&d);
        this->check(md != NULL && strstr(md, "# The Field Guide") != NULL && strstr(md, "**fast**") != NULL &&
                  strstr(md, "*safe*") != NULL && strstr(md, "- First bullet") != NULL && strstr(md, "2. Two") != NULL &&
                  strstr(md, "| **Metric** | **Value** |") != NULL && strstr(md, "![image](/tmp/missing.png =300)") != NULL,
              "markdown export");
        char *html = this->ex.to_html(&d);
        this->check(html != NULL && strstr(html, "<h1>The Field Guide</h1>") != NULL && strstr(html, "<strong>fast</strong>") != NULL &&
                  strstr(html, "<em>safe</em>") != NULL && strstr(html, "<table>") != NULL && strstr(html, "<img src=\"/tmp/missing.png\"") != NULL &&
                  strstr(html, "<ol>") != NULL && strstr(html, "<ul>") != NULL,
              "html export");
        char *rtf = this->ex.to_rtf(&d);
        this->check(rtf != NULL && strstr(rtf, "{\\rtf1") != NULL && strstr(rtf, "\\b fast") != NULL && strstr(rtf, "\\i safe") != NULL &&
                  strstr(rtf, "\\trowd") != NULL && strstr(rtf, "\\bullet") != NULL,
              "rtf export");
        char *txt = this->ex.to_text(&d);
        this->check(txt != NULL && strstr(txt, "The Field Guide") != NULL && strstr(txt, "Metric | Value") != NULL, "text export");
        char *cwd1 = this->codec.to_cwd(&d);
        CwDoc d2 = CwDoc();
        d2.reset();
        char err[128];
        err[0] = '\0';
        int loaded = this->codec.from_cwd(&d2, cwd1, err, (int)sizeof(err));
        this->check(loaded == 1, "cwd load");
        char *cwd2 = this->codec.to_cwd(&d2);
        this->check(cwd2 != NULL && strcmp(cwd1, cwd2) == 0, "cwd roundtrip is lossless");
        this->check(d2.nblocks == d.nblocks && d2.blocks[1].text.style[19] == CW_STYLE_BOLD, "cwd preserves styles");
        this->check(this->codec.from_cwd(&d2, "{\"format\":\"cwriter-document\",\"version\":1,\"blocks\":[{\"type\":\"bogus\"}]}", err, (int)sizeof(err)) == 0,
              "cwd rejects unknown block type");
        this->check(this->codec.from_cwd(&d2, "{\"format\":\"nope\",\"blocks\":[]}", err, (int)sizeof(err)) == 0, "cwd rejects wrong format");
        this->check(this->codec.from_cwd(&d2, "{\"format\":\"cwriter-document\",\"version\":1,\"blocks\":[", err, (int)sizeof(err)) == 0,
              "cwd rejects truncated json");
        this->check(this->codec.from_cwd(&d2, "{} trailing", err, (int)sizeof(err)) == 0, "cwd rejects trailing garbage");
        cw_mem_free(md);
        cw_mem_free(html);
        cw_mem_free(rtf);
        cw_mem_free(txt);
        cw_mem_free(cwd1);
        cw_mem_free(cwd2);
        d2.clear();
        d.clear();

        /* markdown import */
        const char *mdsrc = "# Title\n\nHello **bold** and *italic* and <u>under</u> and [link](http://x).\n\n"
                            "- one\n- two\n\n1. first\n2. second\n\n"
                            "| A | B |\n| --- | --- |\n| 1 | 2 |\n\n"
                            "![pic](img.png =200)\n\n<center>Centered line</center>\n";
        d.reset();
        this->check(this->mdi.import_doc(&d, mdsrc) == 1, "markdown import returns 1");
        this->check(d.blocks[0].kind == CW_KIND_HEADING && d.blocks[0].level == 1 && strcmp(d.blocks[0].text.text, "Title") == 0,
              "md h1");
        CwText *bt1 = &d.blocks[1].text;
        this->check(d.blocks[1].kind == CW_KIND_PARA && bt1->span_has_flag(6, 10, CW_STYLE_BOLD) == 1,
              "md bold");
        this->check(bt1->span_has_flag(15, 21, CW_STYLE_ITALIC) == 1, "md italic");
        this->check(bt1->span_has_flag(26, 31, CW_STYLE_UNDERLINE) == 1, "md underline");
        this->check(strstr(d.blocks[1].text.text, "link") != NULL && strstr(d.blocks[1].text.text, "http") == NULL, "md link text kept");
        this->check(d.blocks[2].kind == CW_KIND_BULLET && d.blocks[3].kind == CW_KIND_BULLET, "md bullets");
        this->check(d.blocks[4].kind == CW_KIND_NUMBERED && d.blocks[5].kind == CW_KIND_NUMBERED, "md numbered");
        CwText *mtc = &d.blocks[6].cells[3];
        this->check(d.blocks[6].kind == CW_KIND_TABLE && d.blocks[6].rows == 2 && d.blocks[6].cols == 2 && strcmp(mtc->text, "2") == 0,
              "md table");
        this->check(d.blocks[7].kind == CW_KIND_IMAGE && strcmp(d.blocks[7].src, "img.png") == 0 && d.blocks[7].img_width == 200,
              "md image");
        this->check(d.blocks[8].kind == CW_KIND_PARA && d.blocks[8].align == CW_ALIGN_CENTER, "md centered paragraph");
        char *md2 = this->ex.to_markdown(&d);
        this->check(md2 != NULL && strstr(md2, "**bold**") != NULL && strstr(md2, "<u>under</u>") != NULL &&
                  strstr(md2, "1. first") != NULL && strstr(md2, "![image](img.png =200)") != NULL,
              "markdown re-export");
        cw_mem_free(md2);
        d.clear();

        /* html import */
        const char *htmlsrc = "<!doctype html><html><head><title>T</title><style>p{color:red}</style></head><body>"
                              "<h1>Doc &amp; Title</h1><p>Some <b>bold</b>, <i>italic</i>, <u>under</u> &lt;tag&gt;.</p>"
                              "<p align=\"center\">Middle</p><ul><li>alpha</li><li>beta</li></ul><ol><li>one</li></ol>"
                              "<table><tr><th>H1</th><th>H2</th></tr><tr><td>c1</td><td>c2</td></tr></table>"
                              "<img src=\"photo.png\" width=\"120\"></body></html>";
        d.reset();
        this->check(this->hti.import_doc(&d, htmlsrc) == 1, "html import returns 1");
        this->check(d.blocks[0].kind == CW_KIND_HEADING && strcmp(d.blocks[0].text.text, "Doc & Title") == 0, "html h1 + entity");
        CwText *ht1 = &d.blocks[1].text;
        this->check(d.blocks[1].kind == CW_KIND_PARA && ht1->span_has_flag(5, 9, CW_STYLE_BOLD) == 1 &&
                  ht1->span_has_flag(11, 17, CW_STYLE_ITALIC) == 1 &&
                  ht1->span_has_flag(19, 24, CW_STYLE_UNDERLINE) == 1,
              "html inline styles");
        this->check(strstr(d.blocks[1].text.text, "<tag>") != NULL, "html entity decode");
        this->check(d.blocks[2].align == CW_ALIGN_CENTER && strcmp(d.blocks[2].text.text, "Middle") == 0, "html align");
        this->check(d.blocks[3].kind == CW_KIND_BULLET && d.blocks[4].kind == CW_KIND_BULLET, "html ul");
        this->check(d.blocks[5].kind == CW_KIND_NUMBERED && strcmp(d.blocks[5].text.text, "one") == 0, "html ol");
        CwText *htc = &d.blocks[6].cells[3];
        this->check(d.blocks[6].kind == CW_KIND_TABLE && d.blocks[6].rows == 2 && d.blocks[6].cols == 2 && strcmp(htc->text, "c2") == 0,
              "html table");
        this->check(d.blocks[7].kind == CW_KIND_IMAGE && strcmp(d.blocks[7].src, "photo.png") == 0 && d.blocks[7].img_width == 120,
              "html image");
        d.clear();

        /* layout */
        d.reset();
        this->test_build_sample(&d);
        CwLayout L = CwLayout();
        int pages = L.build(&d);
        this->check(pages == 1 && L.page_count == 1, "single page layout");
        this->check(L.nlines > 8, "layout produced lines");
        int found_h1 = 0;
        int found_body = 0;
        int found_cell = 0;
        int found_number = 0;
        int found_bullet_rect = 0;
        for (int i = 0; i < L.nlines; i++) {
            if (L.lines[i].size == 30) found_h1 = 1;
            if (L.lines[i].size == 16 && L.lines[i].cell < 0) found_body = 1;
            if (L.lines[i].cell == 3) found_cell = 1;
        }
        for (int i = 0; i < L.nspans; i++) {
            if (L.spans[i].text_off >= 0 && L.spans[i].text_len == 2) found_number = 1;
        }
        for (int i = 0; i < L.nrects; i++) {
            if (L.rects[i].kind == 1) found_bullet_rect = 1;
        }
        this->check(found_h1, "heading font size 30");
        this->check(found_body, "body font size 16");
        this->check(found_cell, "table cell line present");
        this->check(found_number, "numbered list marker span");
        this->check(found_bullet_rect, "bullet marker rect");
        /* caret round trip */
        CwPos cp = CwPos();
        cp.block = 1;
        cp.cell = -1;
        cp.pos = 6;
        int cpage = 0;
        float cx = 0.0f;
        float cy = 0.0f;
        float ch = 0.0f;
        int cok = L.caret(cp, &cpage, &cx, &cy, &ch);
        this->check(cok == 1 && cpage == 1 && cx > 72.0f, "caret lookup");
        CwPos hit = CwPos();
        int hl = -1;
        int hok = L.hit(1, cx - 0.5f, cy + ch * 0.5f, &hit, &hl);
        this->check(hok == 1 && hit.block == 1 && hit.pos == 6, "hit test round trip");
        L.drop();

        /* pagination */
        d.reset();
        for (int i = 0; i < 120; i++) {
            CwBlock *pb = d.new_block(-1, CW_KIND_PARA);
            char line[256];
            int n = snprintf(line, sizeof(line),
                             "Paragraph %d carries enough words to occupy a few wrapped lines so that the page breaks arrive quickly and deterministically across the document.",
                             i);
            pb->append_text(line, n, 0);
        }
        int big_pages = L.build(&d);
        this->check(big_pages >= 4, "long document paginates");
        int last_page = 0;
        for (int i = 0; i < L.nlines; i++) {
            if (L.lines[i].page < last_page) {
                this->check(0, "pages are monotonic");
                break;
            }
            if (L.lines[i].y < 0.0f || L.lines[i].y + L.lines[i].h > (float)CW_PAGE_H) {
                this->check(0, "lines stay inside page bounds");
                break;
            }
            last_page = L.lines[i].page;
        }
        this->check(1, "line ordering and bounds");
        L.drop();
        d.clear();

        this->check(this->fonts_ready() == 1, "system fonts available");
        printf("SELFTEST %s %d/%d\n", this->g_fail == 0 ? "PASS" : "FAIL", this->g_pass, this->g_pass + this->g_fail);
        return this->g_fail == 0 ? 0 : 1;
    }

    int run(int argc, char **argv) {
    const char *mode = "gui";
    CPLUS_NULLABLE const char *fmt = NULL;
    CPLUS_NULLABLE const char *out_path = NULL;
    CPLUS_NULLABLE const char *png = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    int page = 0;
    int page_set = 0;
    int preview = 0;
    float zoom = 0.0f;
    const char *pos[8];
    int npos = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            this->print_help();
            return 0;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            this->print_version();
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            return this->run_selftest();
        } else if (strcmp(a, "--convert") == 0 || strcmp(a, "-c") == 0) {
            mode = "convert";
        } else if (strcmp(a, "--render") == 0) {
            mode = "render";
        } else if (strcmp(a, "--layout") == 0) {
            mode = "layout";
        } else if (strcmp(a, "--stats") == 0) {
            mode = "stats";
        } else if (strcmp(a, "--find") == 0) {
            mode = "find";
        } else if (strcmp(a, "--replace") == 0) {
            mode = "replace";
        } else if (strcmp(a, "--check") == 0) {
            mode = "check";
        } else if (strcmp(a, "--to") == 0 && i + 1 < argc) {
            fmt = argv[++i];
        } else if ((strcmp(a, "-o") == 0 || strcmp(a, "--output") == 0) && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(a, "--png") == 0 && i + 1 < argc) {
            png = argv[++i];
        } else if (strcmp(a, "--gui-shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
            mode = "gui";
        } else if (strcmp(a, "--page") == 0 && i + 1 < argc) {
            page = atoi(argv[++i]);
            page_set = 1;
        } else if (strcmp(a, "--preview") == 0) {
            preview = 1;
        } else if (strcmp(a, "--zoom") == 0 && i + 1 < argc) {
            zoom = (float)atof(argv[++i]);
        } else if (strcmp(a, "--") == 0) {
            continue;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cwriter: unknown option %s (try --help)\n", a);
            return 2;
        } else if (npos < 8) {
            pos[npos++] = a;
        }
    }
    CwDoc doc = CwDoc();
    doc.reset();
    int rc = 0;
    if (strcmp(mode, "convert") == 0) {
        if (npos < 1 || fmt == NULL) {
            fprintf(stderr, "cwriter: usage: cwriter --convert <in> --to <md|html|rtf|cwd|txt> [-o out]\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_convert(&doc, pos[0], fmt, out_path);
    } else if (strcmp(mode, "render") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cwriter: usage: cwriter --render <in> --png <out> [--page N|--preview] [--zoom Z]\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_render(&doc, pos[0], png, page_set ? page : 1, preview, zoom);
    } else if (strcmp(mode, "layout") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cwriter: --layout needs an input document\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_layout(&doc, pos[0], page_set ? page : 0);
    } else if (strcmp(mode, "stats") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cwriter: --stats needs an input document\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_stats(&doc, pos[0]);
    } else if (strcmp(mode, "find") == 0) {
        if (npos < 2) {
            fprintf(stderr, "cwriter: usage: cwriter --find <in> <query>\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_find(&doc, pos[0], pos[1]);
    } else if (strcmp(mode, "replace") == 0) {
        if (npos < 3) {
            fprintf(stderr, "cwriter: usage: cwriter --replace <in> <query> <replacement> [-o out]\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_replace(&doc, pos[0], pos[1], pos[2], out_path);
    } else if (strcmp(mode, "check") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cwriter: --check needs an input document\n");
            doc.clear();
            return 2;
        }
        rc = this->cmd_check(&doc, pos[0]);
    } else {
        CPLUS_NULLABLE const char *in_path = npos >= 1 ? pos[0] : NULL;
        if (in_path != NULL) {
            char err[256];
            err[0] = '\0';
            if (!this->io.load_file(&doc, in_path, err, (int)sizeof(err))) {
                fprintf(stderr, "cwriter: %s\n", err);
                doc.clear();
                return 1;
            }
        }
        rc = cw_run_gui(&doc, in_path, shot);
    }
    doc.clear();
    return rc;
    }
};

int main(int argc, char **argv) {
    CwCli cli = CwCli();
    return cli.run(argc, argv);
}
