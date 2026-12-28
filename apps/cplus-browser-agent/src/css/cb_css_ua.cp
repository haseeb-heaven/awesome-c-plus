/* cb_css_ua.cp — built-in user-agent stylesheet.
 *
 * A compact HTML UA sheet (display defaults, block margins, heading sizes,
 * list markers, form controls, table display roles, hidden elements). It is
 * parsed by the same stylesheet parser as author CSS and applied at
 * CB_ORIGIN_UA, so author rules always win unless the UA rule is !important.
 */
#include "cb_css_internal.hp"

static const char CB_UA_SHEET[] =
    "html, body, div, p, pre, blockquote, figure, figcaption, form, fieldset, legend, hr,\n"
    "h1, h2, h3, h4, h5, h6, hgroup, ol, ul, menu, dl, dt, dd, article, aside, section, nav,\n"
    "main, header, footer, address, center, details, summary, dialog, dir, search, listing {\n"
    "  display: block;\n"
    "}\n"
    "head, title, base, link, meta, style, script, template, noscript, param, source, track,\n"
    "datalist, [hidden] { display: none; }\n"
    "body { margin: 8px; }\n"
    "p { margin-top: 1em; margin-bottom: 1em; }\n"
    "ul, ol, menu, dir { margin-top: 1em; margin-bottom: 1em; padding-left: 40px; }\n"
    "ul { list-style-type: disc; }\n"
    "ol { list-style-type: decimal; }\n"
    "ul ul, ol ul { list-style-type: circle; }\n"
    "ul ul ul { list-style-type: square; }\n"
    "dl, pre, listing { margin-top: 1em; margin-bottom: 1em; }\n"
    "dd { margin-left: 40px; }\n"
    "li, summary { display: list-item; }\n"
    "h1 { font-size: 2em; font-weight: bold; margin-top: 0.67em; margin-bottom: 0.67em; }\n"
    "h2 { font-size: 1.5em; font-weight: bold; margin-top: 0.83em; margin-bottom: 0.83em; }\n"
    "h3 { font-size: 1.17em; font-weight: bold; margin-top: 1em; margin-bottom: 1em; }\n"
    "h4 { font-size: 1em; font-weight: bold; margin-top: 1.33em; margin-bottom: 1.33em; }\n"
    "h5 { font-size: 0.83em; font-weight: bold; margin-top: 1.67em; margin-bottom: 1.67em; }\n"
    "h6 { font-size: 0.67em; font-weight: bold; margin-top: 2.33em; margin-bottom: 2.33em; }\n"
    "blockquote, figure { margin: 1em 40px; }\n"
    "pre, code, kbd, samp, tt, listing, xmp { font-family: monospace; }\n"
    "pre, listing, xmp { white-space: pre; }\n"
    "strong, b { font-weight: bold; }\n"
    "em, i, cite, dfn, var, address { font-style: italic; }\n"
    "small { font-size: smaller; }\n"
    "big { font-size: larger; }\n"
    "sub { vertical-align: sub; font-size: smaller; }\n"
    "sup { vertical-align: super; font-size: smaller; }\n"
    "u, ins { text-decoration-line: underline; }\n"
    "s, strike, del { text-decoration-line: line-through; }\n"
    "a[href] { color: #0000ee; text-decoration-line: underline; cursor: pointer; }\n"
    "mark { background-color: yellow; color: black; }\n"
    "hr { border-style: inset; border-width: 1px; margin-top: 0.5em; margin-bottom: 0.5em; }\n"
    "table { display: table; border-collapse: separate; border-spacing: 2px; }\n"
    "thead { display: table-header-group; }\n"
    "tbody { display: table-row-group; }\n"
    "tfoot { display: table-footer-group; }\n"
    "tr { display: table-row; }\n"
    "td, th { display: table-cell; padding: 1px; }\n"
    "th { font-weight: bold; text-align: center; }\n"
    "caption { display: table-caption; text-align: center; }\n"
    "img, input, button, select, textarea, progress, meter { display: inline-block; }\n"
    "input[type=hidden] { display: none; }\n"
    "button, input, select, textarea { font-family: Arial; font-size: 13.3333px; margin: 0; }\n"
    "iframe { border-width: 2px; border-style: inset; }\n"
    "noembed, noframes, rp { display: none; }\n"
    "fieldset { display: block; margin-left: 2px; margin-right: 2px; padding: 0.35em 0.75em 0.625em; }\n"
    "legend { padding-left: 2px; padding-right: 2px; }\n";

const char *cb_css_ua_stylesheet(void) { return CB_UA_SHEET; }
