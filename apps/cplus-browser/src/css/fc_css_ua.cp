/* fc_css_ua.cp — the user-agent stylesheet (the browser defaults).
 *
 * Mirrors Falco's ComputedStyle::ua_for() defaults as real CSS rules, so the
 * style cascade can parse it with fc_css_parse() and tag every declaration
 * with FC_ORIGIN_UA through fc_css_ua_attach().  Wave 1-4 (style cascade)
 * calls fc_css_ua_attach() from fc_style_ua_attach().
 */
#include <stdint.h>
#include <string.h>
#include "fc_css_internal.hp"

static const char FC_UA_CSS[] =
    "head, title, meta, link, base, script, style, noscript, template { display: none; }\n"
    "html, body, div, section, article, header, footer, main, nav, aside, p, ul, ol, li, "
    "blockquote, pre, form, fieldset, hr, table, thead, tbody, tfoot, tr, td, th, "
    "h1, h2, h3, h4, h5, h6, figure, figcaption, details, summary, dialog, dl, dt, dd, "
    "address, caption { display: block; }\n"
    "a, span, b, strong, i, em, code, tt, u, small, sub, sup, label, abbr, cite, q, mark, "
    "time, kbd, samp, var, input, br, button, select, textarea { display: inline; }\n"
    "img { display: inline-block; }\n"
    "table { border-collapse: collapse; }\n"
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
    "hr { margin-top: 8px; margin-bottom: 8px; border-bottom-width: 1px; "
    "border-bottom-style: solid; border-bottom-color: rgb(200, 200, 200); }\n"
    "pre, code, kbd, samp, tt { font-family: monospace; }\n"
    "pre { font-size: 13px; margin-top: 16px; margin-bottom: 16px; white-space: pre; }\n"
    "b, strong { font-weight: 700; }\n"
    "i, em { font-style: italic; }\n"
    "small { font-size: 12px; }\n"
    "input { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; padding-right: 8px; "
    "width: 150px; height: 32px; }\n"
    "button { padding-top: 6px; padding-bottom: 6px; padding-left: 16px; padding-right: 16px; "
    "height: 32px; }\n"
    "textarea { padding-top: 6px; padding-bottom: 6px; padding-left: 8px; padding-right: 8px; "
    "width: 300px; height: 80px; }\n"
    "img { width: 300px; height: 200px; }\n"
    "audio { display: block; width: 300px; height: 40px; }\n"
    "video { display: block; width: 480px; height: 270px; }\n"
    "svg { display: block; width: 300px; height: 150px; }\n";

const char *fc_css_ua_text(void) {
    return FC_UA_CSS;
}

int fc_css_ua_attach(fc_intern *t, fc_stylesheet *sheet, uint32_t vw, uint32_t vh) {
    const char *ua = FC_UA_CSS;
    uint32_t len = (uint32_t)strlen(ua);
    int rc = fc_css_parse(sheet, t, ua, len, vw, vh);
    if (rc != 0)
        return rc;
    fc_css_set_origin(sheet, FC_ORIGIN_UA);
    return 0;
}
