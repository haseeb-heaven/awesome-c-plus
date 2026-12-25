/* Headless tests for the cedit core: text buffer, find/replace, Markdown
 * parser, HTML export, syntax highlighter and untrusted-input handling.
 * No SDL; compiled and run by app/cedit/tests/run_tests.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../apps-desktop/cedit/src/cedit_text.hp"
#include "../../apps-desktop/cedit/src/cedit_md.hp"
#include "../../apps-desktop/cedit/src/cedit_hl.hp"

static int g_pass = 0;
static int g_fail = 0;

static void check(int cond, const char *name) {
    if (cond) {
        g_pass++;
    } else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static void check_str(const char *actual, const char *expected,
                      const char *name) {
    if (actual == (const char *)0 || expected == (const char *)0 ||
        strcmp(actual, expected) != 0) {
        g_fail++;
        printf("FAIL %s (got '%s')\n", name,
               actual == (const char *)0 ? "(null)" : actual);
    } else {
        g_pass++;
    }
}

static int buf_contains(const CeditBuf *b, const char *needle) {
    size_t n = strlen(needle);
    size_t i;
    if (b->data == (char *)0 || n == 0u)
        return 0;
    for (i = 0; i + n <= b->len; i++) {
        if (memcmp(b->data + i, needle, n) == 0)
            return 1;
    }
    return 0;
}

static void test_text_edit(void) {
    CeditDoc doc;
    cd_init(&doc);
    cd_set_doc(&doc, "", 0);
    check(cd_insert_str(&doc, "abc") == 1, "insert returns 1");
    check(cedit_doc_len(&doc) == 3u, "insert length");
    check(doc.cursor == 3u, "cursor after insert");
    cd_move_to(&doc, 0, 0);
    check(cd_insert_str(&doc, "X") == 1, "insert at start");
    check_str(cedit_doc_data(&doc), "Xabc", "insert at start text");
    cd_backspace(&doc);
    check_str(cedit_doc_data(&doc), "abc", "backspace");
    cd_move_to(&doc, 1, 0);
    cd_delete_forward(&doc);
    check_str(cedit_doc_data(&doc), "ac", "delete forward");
    check(cd_undo(&doc) == 1, "undo");
    check_str(cedit_doc_data(&doc), "abc", "undo restores");
    check(cd_redo(&doc) == 1, "redo");
    check_str(cedit_doc_data(&doc), "ac", "redo restores");
    /* Selection delete. */
    cd_move_to(&doc, 0, 0);
    doc.anchor = 0;
    doc.cursor = cedit_doc_len(&doc);
    cd_backspace(&doc);
    check(cedit_doc_len(&doc) == 0u, "selection delete empties");
    /* UTF-8 codepoint stepping: a, e-acute (2 bytes), emoji (4), b. */
    cd_set_doc(&doc, "a\xc3\xa9\xf0\x9f\x98\x80" "b", 8u);
    check(cd_prev_cp(cedit_doc_data(&doc), 8u, 0u) == 7u, "prev cp ascii");
    check(cd_prev_cp(cedit_doc_data(&doc), 7u, 0u) == 3u, "prev cp emoji");
    check(cd_prev_cp(cedit_doc_data(&doc), 3u, 0u) == 1u, "prev cp e-acute");
    check(cd_prev_cp(cedit_doc_data(&doc), 1u, 0u) == 0u, "prev cp start");
    check(cd_next_cp(cedit_doc_data(&doc), 8u, 0u, 8u) == 1u, "next cp");
    check(cd_col_of(&doc, 8u) == 4u, "column counts codepoints");
    /* Vertical movement keeps the column. */
    cd_set_doc(&doc, "one\ntwo\nthree", 13u);
    cd_move_to(&doc, 3, 0);
    cd_move_vertical(&doc, 1, 0);
    check(doc.cursor == 7u, "vertical down");
    cd_move_vertical(&doc, -1, 0);
    check(doc.cursor == 3u, "vertical up");
    check(cd_line_count(&doc) == 3, "line count");
    check(cd_line_of(&doc, 8u) == 2u, "line of");
    check(cd_line_start_at(&doc, 8u) == 8u, "line start");
    /* Bounds clamps. */
    cd_move_to(&doc, 999999u, 0);
    check(doc.cursor == 13u, "move clamps to end");
    cd_drop(&doc);
}

static void test_find_replace(void) {
    CeditDoc doc;
    cd_init(&doc);
    cd_set_doc(&doc, "Hello world hello HELLO", 23u);
    check(cd_find_next(&doc, "hello", 0u, 1, 1) == 12u,
          "find case sensitive");
    check(cd_find_next(&doc, "hello", 0u, 1, 0) == 0u,
          "find case insensitive");
    check(cd_find_next(&doc, "nope", 0u, 1, 0) == (size_t)-1, "find miss");
    check(cd_count_matches(&doc, "hello", 0) == 3, "count insensitive");
    check(cd_count_matches(&doc, "hello", 1) == 1, "count sensitive");
    check(cd_replace_all(&doc, "hello", "hi", 1) == 1, "replace matches");
    check_str(cedit_doc_data(&doc), "Hello world hi HELLO", "replace result");
    check(cd_replace_all(&doc, "hi", "", 1) == 1, "replace with empty");
    check_str(cedit_doc_data(&doc), "Hello world  HELLO",
              "replace with empty result");
    check(cd_replace_all(&doc, "", "x", 1) == 0, "empty needle no-op");
    check(cd_replace_all(&doc, "zzz", "x", 1) == 0, "no occurrence no-op");
    cd_set_doc(&doc, "aAa", 3u);
    check(cd_replace_all(&doc, "a", "b", 0) == 3, "case-insensitive replace");
    check_str(cedit_doc_data(&doc), "bbb", "case-insensitive result");
    cd_set_doc(&doc, "aaaa", 4u);
    check(cd_replace_all(&doc, "aa", "b", 1) == 2, "non-overlapping replace");
    check_str(cedit_doc_data(&doc), "bb", "non-overlapping result");
    cd_drop(&doc);
}

static void test_markdown_parse(void) {
    static const char *src =
        "# Title\n\n"
        "Para with **bold**, *it*, `code`, ~~gone~~ and [link](https://x.y).\n\n"
        "## Second\n\n"
        "```c\nint x = 1;\n```\n\n"
        "- one\n"
        "  - nested\n"
        "- [ ] todo\n"
        "- [x] done\n\n"
        "1. first\n"
        "2. second\n\n"
        "> quote line\n\n"
        "> [!WARNING]\n> watch out\n\n"
        "| A | B |\n"
        "| :-- | --: |\n"
        "| 1 | 2 |\n\n"
        "---\n";
    MdDoc doc;
    MdOutlineEntry outline[16];
    int heads;
    size_t i;
    int seen_head = 0;
    int seen_code = 0;
    int seen_task0 = 0;
    int seen_task1 = 0;
    int seen_warn = 0;
    int seen_table = 0;
    int seen_hr = 0;
    int seen_quote = 0;
    md_init(&doc);
    md_parse(&doc, src, strlen(src));
    for (i = 0; i < doc.nblocks; i++) {
        MdBlock *b = &doc.blocks[i];
        if (b->type == MD_HEAD && b->level == 1 && b->text_len == 5u &&
            memcmp(doc.text.data + b->text_off, "Title", 5u) == 0)
            seen_head = 1;
        if (b->type == MD_CODE && b->lang_len == 1u &&
            memcmp(doc.text.data + b->lang_off, "c", 1u) == 0 &&
            memcmp(doc.text.data + b->text_off, "int x = 1;", 10u) == 0)
            seen_code = 1;
        if (b->type == MD_ITEM && b->checked == 0)
            seen_task0 = 1;
        if (b->type == MD_ITEM && b->checked == 1)
            seen_task1 = 1;
        if (b->type == MD_QUOTE && b->alert == MD_ALERT_WARNING)
            seen_warn = 1;
        if (b->type == MD_QUOTE && b->alert == MD_ALERT_NONE &&
            b->group_start == 1)
            seen_quote = 1;
        if (b->type == MD_TABLE) {
            MdTable *t = &doc.tables[b->table_index];
            if (t->rows == 2 && t->cols == 2 &&
                t->cells[0].align == MD_ALIGN_LEFT &&
                t->cells[1].align == MD_ALIGN_RIGHT)
                seen_table = 1;
        }
        if (b->type == MD_HR)
            seen_hr = 1;
    }
    check(seen_head, "heading parsed");
    check(seen_code, "code fence parsed with lang");
    check(seen_task0 && seen_task1, "task checkboxes parsed");
    check(seen_warn, "warning alert parsed");
    check(seen_quote, "blockquote parsed");
    check(seen_table, "table parsed with alignment");
    check(seen_hr, "horizontal rule parsed");
    heads = md_outline(&doc, outline, 16);
    check(heads == 2, "outline headings");
    check(outline[0].level == 1 && outline[1].level == 2, "outline levels");
    /* Inline span styles on the paragraph. */
    for (i = 0; i < doc.nblocks; i++) {
        MdBlock *b = &doc.blocks[i];
        if (b->type == MD_PARA) {
            MdSpanVec v;
            int has_bold = 0;
            int has_italic = 0;
            int has_code = 0;
            int has_strike = 0;
            int has_link = 0;
            int k;
            md_inline(&doc, b->text_off, b->text_len, &v);
            for (k = 0; k < v.count; k++) {
                if (v.items[k].style & MD_ST_BOLD)
                    has_bold = 1;
                if (v.items[k].style & MD_ST_ITALIC)
                    has_italic = 1;
                if (v.items[k].style & MD_ST_CODE)
                    has_code = 1;
                if (v.items[k].style & MD_ST_STRIKE)
                    has_strike = 1;
                if (v.items[k].style & MD_ST_LINK)
                    has_link = 1;
            }
            md_spans_free(&v);
            check(has_bold && has_italic && has_code && has_strike && has_link,
                  "inline styles parsed");
            break;
        }
    }
    md_drop(&doc);
}

static void test_html_export(void) {
    static const char *src =
        "# Head\n\n"
        "A **b** *i* `c` ~~s~~ [l](https://e.x/?a=1&b=2)\n\n"
        "- item\n"
        "- [x] done\n\n"
        "> alert\n\n"
        "> [!TIP]\n> tip text\n\n"
        "| K | V |\n| --- | --- |\n| a | b |\n\n"
        "---\n\n"
        "Raw <script>alert(\"x\")</script> & text\n";
    MdDoc doc;
    CeditBuf html;
    md_init(&doc);
    md_parse(&doc, src, strlen(src));
    cb_init(&html);
    md_write_html_document(&doc, "Test <Title>", 1, &html);
    check(buf_contains(&html, "<!DOCTYPE html>"), "html doctype");
    check(buf_contains(&html, "<title>Test &lt;Title&gt;</title>"),
          "html title escaped");
    check(buf_contains(&html, "<h1>Head</h1>"), "html heading");
    check(buf_contains(&html, "<strong>b</strong>"), "html strong");
    check(buf_contains(&html, "<em>i</em>"), "html em");
    check(buf_contains(&html, "<code>c</code>"), "html code");
    check(buf_contains(&html, "<del>s</del>"), "html del");
    check(buf_contains(&html, "<a href=\"https://e.x/?a=1&amp;b=2\">l</a>"),
          "html link href escaped");
    check(buf_contains(&html, "<li class=\"task\"><input type=\"checkbox\" "
                              "checked disabled> done</li>"),
          "html task list");
    check(buf_contains(&html, "<blockquote>"), "html blockquote");
    check(buf_contains(&html, "alert alert-tip"), "html alert");
    check(buf_contains(&html, "<table>") && buf_contains(&html, "<th>K</th>"),
          "html table");
    check(buf_contains(&html, "<hr>"), "html hr");
    check(buf_contains(&html, "&lt;script&gt;alert(&quot;x&quot;)"
                              "&lt;/script&gt;"),
          "html escapes raw markup");
    check(!buf_contains(&html, "<script>"), "html has no raw script tag");
    check(!buf_contains(&html, "class=\"light\""), "dark body class");
    cb_free(&html);
    cb_init(&html);
    md_write_html_document(&doc, "Test", 0, &html);
    check(buf_contains(&html, "class=\"light\""), "light body class");
    cb_free(&html);
    md_drop(&doc);
}

static void test_untrusted_input(void) {
    MdDoc doc;
    CeditBuf html;
    static const char *weird =
        "```\nunterminated fence\n"
        "| a | b |\n| - | - |\n| 1 |\n"
        "****** bold\n"
        "[unclosed link(\n"
        "###### six\n"
        "####### seven\n"
        "\xff\xfe broken utf8 \\\n";
    static const char *empty = "";
    size_t i;
    md_init(&doc);
    md_parse(&doc, weird, strlen(weird));
    cb_init(&html);
    md_write_html_document(&doc, "Weird", 1, &html);
    check(html.len > 0u, "weird input produces html");
    cb_free(&html);
    md_drop(&doc);
    md_init(&doc);
    md_parse(&doc, empty, 0u);
    check(doc.nblocks == 0u, "empty input has no blocks");
    cb_init(&html);
    md_write_html_document(&doc, "Empty", 1, &html);
    check(buf_contains(&html, "<article"), "empty input exports");
    cb_free(&html);
    md_drop(&doc);
    /* A giant paragraph and a giant line must parse and wrap without crash. */
    {
        char *big = (char *)malloc(20001u);
        CeditBuf out;
        size_t p;
        size_t line = 0;
        if (big == (char *)0) {
            check(0, "big alloc");
            return;
        }
        for (p = 0; p < 20000u; p++)
            big[p] = (p % 80u) == 79u ? '\n' : 'a';
        big[20000] = '\0';
        md_init(&doc);
        md_parse(&doc, big, 20000u);
        check(doc.nblocks >= 1u, "giant paragraph parses");
        cb_init(&out);
        md_write_html_document(&doc, "Big", 1, &out);
        check(out.len > 20000u, "giant html exports");
        cb_free(&out);
        md_drop(&doc);
        free(big);
        (void)i;
        (void)line;
    }
    /* A file with NUL bytes: cd_load_file drops NULs and keeps the text. */
    {
        FILE *fp = fopen("/tmp/cedit_core_nul.md", "wb");
        CeditDoc cdoc;
        if (fp != (FILE *)0) {
            size_t wrote = fwrite("a\0b\n", 1u, 4u, fp);
            if (wrote != 4u)
                check(0, "write NUL fixture");
            fclose(fp);
        }
        cd_init(&cdoc);
        check(cd_load_file(&cdoc, "/tmp/cedit_core_nul.md") == 0,
              "load file with NUL");
        check(cedit_doc_len(&cdoc) == 3u, "NUL dropped on load");
        check_str(cedit_doc_data(&cdoc), "ab\n", "NUL load text");
        cd_drop(&cdoc);
        remove("/tmp/cedit_core_nul.md");
    }
    {
        CeditDoc cdoc;
        cd_init(&cdoc);
        check(cd_load_file(&cdoc, "/nonexistent/cedit-file.md") != 0,
              "missing file rejected");
        cd_drop(&cdoc);
    }
    /* Save + load round trip. */
    {
        CeditDoc a;
        CeditDoc b;
        cd_init(&a);
        cd_set_doc(&a, "round trip #1\n", 14u);
        check(cd_save_file(&a, "/tmp/cedit_core_rt.md") == 0, "save file");
        cd_init(&b);
        check(cd_load_file(&b, "/tmp/cedit_core_rt.md") == 0, "reload file");
        check(cedit_doc_len(&b) == 14u, "reload length");
        check_str(cedit_doc_data(&b), "round trip #1\n", "reload text");
        cd_drop(&a);
        cd_drop(&b);
        remove("/tmp/cedit_core_rt.md");
    }
}

static void test_highlighter(void) {
    HlSeg segs[HL_MAX_SEGS];
    int n = 0;
    hl_line("## Title", 8, 0, (const char *)0, 0, segs, &n);
    check(n >= 2 && segs[0].style == HL_MARK && segs[1].style == HL_HEAD,
          "heading highlight");
    n = 0;
    hl_line("int x = 42; // note", 19, 1, "c", 1, segs, &n);
    {
        int has_kw = 0;
        int has_num = 0;
        int has_comment = 0;
        int i;
        for (i = 0; i < n; i++) {
            if (segs[i].style == HL_KEYWORD)
                has_kw = 1;
            if (segs[i].style == HL_NUMBER)
                has_num = 1;
            if (segs[i].style == HL_COMMENT)
                has_comment = 1;
        }
        check(has_kw && has_num && has_comment, "code highlight");
    }
    n = 0;
    hl_line("```python", 9, 2, (const char *)0, 0, segs, &n);
    check(n == 1 && segs[0].style == HL_MARK, "fence line highlight");
    n = 0;
    hl_line("def f(): return \"s\" # c", 23, 1, "python", 6, segs, &n);
    {
        int has_kw = 0;
        int has_str = 0;
        int has_comment = 0;
        int i;
        for (i = 0; i < n; i++) {
            if (segs[i].style == HL_KEYWORD)
                has_kw = 1;
            if (segs[i].style == HL_STRING)
                has_str = 1;
            if (segs[i].style == HL_COMMENT)
                has_comment = 1;
        }
        check(has_kw && has_str && has_comment, "python code highlight");
    }
}

int main(void) {
    test_text_edit();
    test_find_replace();
    test_markdown_parse();
    test_html_export();
    test_untrusted_input();
    test_highlighter();
    printf("CEDIT_CORE_TESTS passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
