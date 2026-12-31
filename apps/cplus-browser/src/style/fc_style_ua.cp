/* fc_style_ua.cp — the user-agent stylesheet (upstream Falco defaults).
 *
 * Every UA rule is parsed into an fc_stylesheet with FC_ORIGIN_UA so the
 * cascade ranks author declarations above them.  Defaults mirror
 * ComputedStyle::ua_for in upstream src/style/mod.rs.
 */
#include <string.h>
#include <stdint.h>
#include "fc_style_internal.hp"

static int g_fc_style_standards = 0;

void fc_style_set_standards(int on) {
    g_fc_style_standards = on != 0 ? 1 : 0;
}

int fc_style_standards(void) {
    return g_fc_style_standards;
}

int fc_style_doc_prefers_standards(const fc_document *doc) {
    uint32_t count;
    uint32_t i;
    if (doc == (const fc_document *)0)
        return 0;
    count = fc_dom_count(doc);
    for (i = 0u; i < count; i++) {
        const fc_node *n = fc_dom_node(doc, i);
        const char *tag;
        if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
            continue;
        tag = fc_dom_tag(doc, i);
        if (tag == (const char *)0)
            continue;
        if (strcmp(tag, "meta") == 0) {
            const char *name = fc_dom_get_attr(doc, i, "name");
            if (name != (const char *)0 && strcmp(name, "viewport") == 0)
                return 1;
        } else if (strcmp(tag, "link") == 0) {
            if (fc_dom_get_attr(doc, i, "href") != (const char *)0)
                return 1;
        } else if (strcmp(tag, "script") == 0) {
            if (fc_dom_get_attr(doc, i, "src") != (const char *)0)
                return 1;
        }
    }
    return 0;
}

static const char FC_STYLE_UA_STANDARDS[] =
    "head, title, meta, link, base, script, style, noscript, template { display: none; }\n"
    "html, body, div, section, article, header, footer, main, nav, aside, p, ul, ol, li, "
    "blockquote, pre, form, fieldset, hr, thead, tbody, tfoot, caption, h1, h2, h3, h4, "
    "h5, h6, figure, figcaption, details, summary, dialog { display: block; }\n"
    "table { display: table; }\n"
    "tr { display: table-row; }\n"
    "td { display: table-cell; text-align: left; }\n"
    "th { display: table-cell; text-align: center; }\n"
    "center { display: block; text-align: center; }\n"
    "a, span, b, strong, i, em, code, tt, u, small, sub, sup, label, abbr, cite, q, mark, "
    "time, kbd, samp, var, input, br, button, select, textarea { display: inline; }\n"
    "img { display: inline-block; }\n"
    "audio { display: block; width: 300px; height: 40px; }\n"
    "video { display: block; width: 480px; height: 270px; }\n"
    "svg { display: block; width: 300px; height: 150px; }\n"
    "rect, circle, ellipse, line, polyline, polygon, path, text, g, defs, lineargradient, "
    "radialgradient, stop, use, symbol { display: block; width: 0px; height: 0px; }\n"
    "body { margin: 8px; }\n"
    "h1 { font-size: 32px; font-weight: 700; margin-top: 21.4px; margin-bottom: 21.4px; }\n"
    "h2 { font-size: 24px; font-weight: 700; margin-top: 19.1px; margin-bottom: 19.1px; }\n"
    "h3 { font-size: 18.7px; font-weight: 700; margin-top: 18.7px; margin-bottom: 18.7px; }\n"
    "h4 { font-size: 16px; font-weight: 700; margin-top: 21.3px; margin-bottom: 21.3px; }\n"
    "h5 { font-size: 13.3px; font-weight: 700; margin-top: 22.2px; margin-bottom: 22.2px; }\n"
    "h6 { font-size: 10.7px; font-weight: 700; margin-top: 24.6px; margin-bottom: 24.6px; }\n"
    "p { margin-top: 16px; margin-bottom: 16px; }\n"
    "ul, ol { margin-top: 16px; margin-bottom: 16px; padding-left: 40px; }\n"
    "blockquote { margin-top: 16px; margin-bottom: 16px; padding-left: 20px; "
    "color: rgb(100, 100, 100); }\n"
    "hr { margin-top: 8px; margin-bottom: 8px; border-bottom: 1px solid rgb(200, 200, 200); }\n"
    "pre { font-size: 13px; margin-top: 16px; margin-bottom: 16px; white-space: pre; }\n"
    "code { font-family: monospace; }\n"
    "b, strong, th { font-weight: 700; }\n"
    "i, em { font-style: italic; }\n"
    "small { font-size: 12px; }\n"
    "input { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; padding-right: 8px; }\n"
    "button { padding-top: 6px; padding-bottom: 6px; padding-left: 16px; "
    "padding-right: 16px; }\n"
    "textarea { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; "
    "padding-right: 8px; }\n";

const char *fc_style_ua_css(void) {
    static const char css[] =
        "head, title, meta, link, base, script, style, noscript { display: none; }\n"
        "html, body, div, section, article, header, footer, main, nav, aside, p, ul, ol, li, "
        "blockquote, pre, form, fieldset, hr, table, thead, tbody, tr, td, th, h1, h2, h3, h4, "
        "h5, h6, figure, figcaption, details, summary, dialog { display: block; }\n"
        "a, span, b, strong, i, em, code, tt, u, small, sub, sup, label, abbr, cite, q, mark, "
        "time, kbd, samp, var, input, br, button, select, textarea { display: inline; }\n"
        "img { display: inline-block; width: 300px; height: 200px; }\n"
        "audio { display: block; width: 300px; height: 40px; }\n"
        "video { display: block; width: 480px; height: 270px; }\n"
        "svg { display: block; width: 300px; height: 150px; }\n"
        "rect, circle, ellipse, line, polyline, polygon, path, text, g, defs, lineargradient, "
        "radialgradient, stop, use, symbol { display: block; width: 0px; height: 0px; }\n"
        "h1 { font-size: 32px; font-weight: 700; margin-top: 21.4px; margin-bottom: 21.4px; }\n"
        "h2 { font-size: 24px; font-weight: 700; margin-top: 19.1px; margin-bottom: 19.1px; }\n"
        "h3 { font-size: 18.7px; font-weight: 700; margin-top: 18.7px; margin-bottom: 18.7px; }\n"
        "h4 { font-size: 16px; font-weight: 700; margin-top: 21.3px; margin-bottom: 21.3px; }\n"
        "h5 { font-size: 13.3px; font-weight: 700; margin-top: 22.2px; margin-bottom: 22.2px; }\n"
        "h6 { font-size: 10.7px; font-weight: 700; margin-top: 24.6px; margin-bottom: 24.6px; }\n"
        "p { margin-top: 16px; margin-bottom: 16px; }\n"
        "ul, ol { margin-top: 16px; margin-bottom: 16px; padding-left: 40px; }\n"
        "blockquote { margin-top: 16px; margin-bottom: 16px; padding-left: 20px; "
        "color: rgb(100, 100, 100); }\n"
        "hr { margin-top: 8px; margin-bottom: 8px; border-bottom: 1px solid rgb(200, 200, 200); }\n"
        "pre { font-size: 13px; margin-top: 16px; margin-bottom: 16px; }\n"
        "code { font-family: monospace; }\n"
        "b, strong { font-weight: 700; }\n"
        "i, em { font-style: italic; }\n"
        "small { font-size: 12px; }\n"
        "input { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; padding-right: 8px; }\n"
        "button { padding-top: 6px; padding-bottom: 6px; padding-left: 16px; "
        "padding-right: 16px; }\n"
        "textarea { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; "
        "padding-right: 8px; }\n";
    if (g_fc_style_standards != 0)
        return FC_STYLE_UA_STANDARDS;
    return css;
}

static fc_stylesheet *fc_style_ua_alias(fc_stylesheet *p) {
    uintptr_t addr = (uintptr_t)p;
    return (fc_stylesheet *)addr;
}

int fc_style_ua_attach(FCIntern *t, fc_stylesheet *sheet, uint32_t vw, uint32_t vh) {
    const char *css;
    fc_decl *decls;
    uint32_t n;
    uint32_t i;
    if (t == (FCIntern *)0 || sheet == (fc_stylesheet *)0)
        return -1;
    memset(sheet, 0, sizeof(*sheet));
    sheet->intern = t;
    sheet->viewport_w = vw;
    sheet->viewport_h = vh;
    css = fc_style_ua_css();
    if (fc_css_parse(sheet, t, css, (uint32_t)strlen(css), vw, vh) != 0)
        return -1;
    {
        fc_stylesheet *sh = fc_style_ua_alias(sheet);
    FCArena *fc_ref_0 = &sh->decls;
        decls = (fc_decl *)fc_ref_0->ptr( 0);
        n = decls != (fc_decl *)0 ? sh->decls.len / (uint32_t)sizeof(fc_decl) : 0u;
    }
    for (i = 0; i < n; i++)
        decls[i].origin = FC_ORIGIN_UA;
    return 0;
}
