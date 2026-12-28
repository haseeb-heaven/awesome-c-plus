/* fc_html_entities.cp — named/numeric character reference decoding (§13.2.5.5).
 *
 * The table covers the legacy/common named entities (171 entries, the same
 * set upstream Falco's spec tokenizer ships).  Names are case-sensitive and
 * stored without the leading '&' or trailing ';'.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

typedef struct fc_entity {
    const char *name;
    const char *value;
} fc_entity;

static const fc_entity fc_entities[] = {
    {"AElig", "\303\206"},
    {"Aacute", "\303\201"},
    {"Acirc", "\303\202"},
    {"Agrave", "\303\200"},
    {"Alpha", "\316\221"},
    {"Aring", "\303\205"},
    {"Atilde", "\303\203"},
    {"Auml", "\303\204"},
    {"Beta", "\316\222"},
    {"Ccedil", "\303\207"},
    {"Chi", "\316\247"},
    {"Dagger", "\342\200\241"},
    {"Delta", "\316\224"},
    {"ETH", "\303\220"},
    {"Eacute", "\303\211"},
    {"Ecirc", "\303\212"},
    {"Egrave", "\303\210"},
    {"Epsilon", "\316\225"},
    {"Eta", "\316\227"},
    {"Euml", "\303\213"},
    {"Gamma", "\316\223"},
    {"Iacute", "\303\215"},
    {"Icirc", "\303\216"},
    {"Igrave", "\303\214"},
    {"Iota", "\316\231"},
    {"Iuml", "\303\217"},
    {"Kappa", "\316\232"},
    {"Lambda", "\316\233"},
    {"Mu", "\316\234"},
    {"Ntilde", "\303\221"},
    {"Nu", "\316\235"},
    {"OElig", "\305\222"},
    {"Oacute", "\303\223"},
    {"Ocirc", "\303\224"},
    {"Ograve", "\303\222"},
    {"Omega", "\316\251"},
    {"Omicron", "\316\237"},
    {"Oslash", "\303\230"},
    {"Otilde", "\303\225"},
    {"Ouml", "\303\226"},
    {"Phi", "\316\246"},
    {"Pi", "\316\240"},
    {"Prime", "\342\200\263"},
    {"Psi", "\316\250"},
    {"Rho", "\316\241"},
    {"Scaron", "\305\240"},
    {"Sigma", "\316\243"},
    {"THORN", "\303\236"},
    {"Tau", "\316\244"},
    {"Theta", "\316\230"},
    {"Uacute", "\303\232"},
    {"Ucirc", "\303\233"},
    {"Ugrave", "\303\231"},
    {"Upsilon", "\316\245"},
    {"Uuml", "\303\234"},
    {"Xi", "\316\236"},
    {"Yacute", "\303\235"},
    {"Yuml", "\305\270"},
    {"Zeta", "\316\226"},
    {"aacute", "\303\241"},
    {"acirc", "\303\242"},
    {"acute", "\302\264"},
    {"aelig", "\303\246"},
    {"agrave", "\303\240"},
    {"alefsym", "\342\204\265"},
    {"alpha", "\316\261"},
    {"amp", "&"},
    {"and", "\342\210\247"},
    {"ang", "\342\210\240"},
    {"apos", "'"},
    {"aring", "\303\245"},
    {"asymp", "\342\211\210"},
    {"atilde", "\303\243"},
    {"auml", "\303\244"},
    {"ballot", "\342\230\221"},
    {"bdquo", "\342\200\236"},
    {"beta", "\316\262"},
    {"brvbar", "\302\246"},
    {"bull", "\342\200\242"},
    {"cap", "\342\210\251"},
    {"ccedil", "\303\247"},
    {"cedil", "\302\270"},
    {"cent", "\302\242"},
    {"check", "\342\234\223"},
    {"chi", "\317\207"},
    {"circ", "\313\206"},
    {"clubs", "\342\231\243"},
    {"cong", "\342\211\205"},
    {"copy", "\302\251"},
    {"crarr", "\342\206\265"},
    {"cross", "\342\234\227"},
    {"cup", "\342\210\252"},
    {"curren", "\302\244"},
    {"dArr", "\342\207\223"},
    {"dagger", "\342\200\240"},
    {"darr", "\342\206\223"},
    {"deg", "\302\260"},
    {"delta", "\316\264"},
    {"diams", "\342\231\246"},
    {"divide", "\303\267"},
    {"eacute", "\303\251"},
    {"ecirc", "\303\252"},
    {"egrave", "\303\250"},
    {"empty", "\342\210\205"},
    {"emsp", "\342\200\203"},
    {"ensp", "\342\200\202"},
    {"epsilon", "\316\265"},
    {"equiv", "\342\211\241"},
    {"eta", "\316\267"},
    {"eth", "\303\260"},
    {"euml", "\303\253"},
    {"euro", "\342\202\254"},
    {"exist", "\342\210\203"},
    {"flat", "\342\231\255"},
    {"fnof", "\306\222"},
    {"forall", "\342\210\200"},
    {"frac12", "\302\275"},
    {"frac14", "\302\274"},
    {"frac34", "\302\276"},
    {"frasl", "\342\201\204"},
    {"gamma", "\316\263"},
    {"ge", "\342\211\245"},
    {"gt", ">"},
    {"hArr", "\342\207\224"},
    {"harr", "\342\206\224"},
    {"hearts", "\342\231\245"},
    {"hearts_u", "\342\231\245"},
    {"hellip", "\342\200\246"},
    {"iacute", "\303\255"},
    {"icirc", "\303\256"},
    {"iexcl", "\302\241"},
    {"igrave", "\303\254"},
    {"image", "\342\204\221"},
    {"infin", "\342\210\236"},
    {"int", "\342\210\253"},
    {"iota", "\316\271"},
    {"iquest", "\302\277"},
    {"isin", "\342\210\210"},
    {"iuml", "\303\257"},
    {"kappa", "\316\272"},
    {"lArr", "\342\207\220"},
    {"lambda", "\316\273"},
    {"lang", "\342\237\250"},
    {"laquo", "\302\253"},
    {"larr", "\342\206\220"},
    {"lceil", "\342\214\210"},
    {"lceil_u", "\342\214\210"},
    {"ldquo", "\342\200\234"},
    {"le", "\342\211\244"},
    {"lfloor", "\342\214\212"},
    {"lowast", "\342\210\227"},
    {"loz", "\342\227\212"},
    {"lrm", "\342\200\216"},
    {"lsaquo", "\342\200\271"},
    {"lsquo", "\342\200\230"},
    {"lt", "<"},
    {"macr", "\302\257"},
    {"mdash", "\342\200\224"},
    {"micro", "\302\265"},
    {"middot", "\302\267"},
    {"minus", "\342\210\222"},
    {"mu", "\316\274"},
    {"nabla", "\342\210\207"},
    {"natural", "\342\231\256"},
    {"nbsp", "\302\240"},
    {"ndash", "\342\200\223"},
    {"ne", "\342\211\240"},
    {"ni", "\342\210\213"},
    {"not", "\302\254"},
    {"notin", "\342\210\211"},
    {"nsub", "\342\212\204"},
    {"ntilde", "\303\261"},
    {"nu", "\316\275"},
    {"oacute", "\303\263"},
    {"ocirc", "\303\264"},
    {"oelig", "\305\223"},
    {"ograve", "\303\262"},
    {"oline", "\342\200\276"},
    {"omega", "\317\211"},
    {"omicron", "\316\277"},
    {"oplus", "\342\212\225"},
    {"or", "\342\210\250"},
    {"ordf", "\302\252"},
    {"ordm", "\302\272"},
    {"oslash", "\303\270"},
    {"otilde", "\303\265"},
    {"otimes", "\342\212\227"},
    {"ouml", "\303\266"},
    {"para", "\302\266"},
    {"part", "\342\210\202"},
    {"permil", "\342\200\260"},
    {"perp", "\342\212\245"},
    {"phi", "\317\206"},
    {"phone", "\342\230\216"},
    {"pi", "\317\200"},
    {"piv", "\317\226"},
    {"plusmn", "\302\261"},
    {"pound", "\302\243"},
    {"prime", "\342\200\262"},
    {"prod", "\342\210\217"},
    {"prop", "\342\210\235"},
    {"psi", "\317\210"},
    {"quot", "\""},
    {"rArr", "\342\207\222"},
    {"radic", "\342\210\232"},
    {"rang", "\342\237\251"},
    {"raquo", "\302\273"},
    {"rarr", "\342\206\222"},
    {"rceil", "\342\214\211"},
    {"rceil_u", "\342\214\211"},
    {"rdquo", "\342\200\235"},
    {"real", "\342\204\234"},
    {"reg", "\302\256"},
    {"rfloor", "\342\214\213"},
    {"rho", "\317\201"},
    {"rlm", "\342\200\217"},
    {"rsaquo", "\342\200\272"},
    {"rsquo", "\342\200\231"},
    {"sbquo", "\342\200\232"},
    {"scaron", "\305\241"},
    {"sdot", "\342\213\205"},
    {"sect", "\302\247"},
    {"sharp", "\342\231\257"},
    {"shy", "\302\255"},
    {"sigma", "\317\203"},
    {"sigmaf", "\317\202"},
    {"sim", "\342\210\274"},
    {"spades", "\342\231\240"},
    {"star", "\342\230\205"},
    {"starf", "\342\230\206"},
    {"sub", "\342\212\202"},
    {"sube", "\342\212\206"},
    {"sum", "\342\210\221"},
    {"sup", "\342\212\203"},
    {"sup1", "\302\271"},
    {"sup2", "\302\262"},
    {"sup3", "\302\263"},
    {"supe", "\342\212\207"},
    {"szlig", "\303\237"},
    {"tau", "\317\204"},
    {"there4", "\342\210\264"},
    {"theta", "\316\270"},
    {"thetasym", "\317\221"},
    {"thinsp", "\342\200\211"},
    {"thorn", "\303\276"},
    {"tilde", "\313\234"},
    {"times", "\303\227"},
    {"trade", "\342\204\242"},
    {"uArr", "\342\207\221"},
    {"uacute", "\303\272"},
    {"uarr", "\342\206\221"},
    {"ucirc", "\303\273"},
    {"ugrave", "\303\271"},
    {"uml", "\302\250"},
    {"upsih", "\317\222"},
    {"upsilon", "\317\205"},
    {"uuml", "\303\274"},
    {"weierp", "\342\204\230"},
    {"xi", "\316\276"},
    {"yacute", "\303\275"},
    {"yen", "\302\245"},
    {"yuml", "\303\277"},
    {"zeta", "\316\266"},
    {"zwj", "\342\200\215"},
    {"zwnj", "\342\200\214"},
};

static const char *fc_legacy_entities[] = {
    "amp", "lt", "gt", "quot", "apos", "nbsp", "copy", "reg", (const char *)0
};

int fc_html_named_entity(const char *name, uint32_t len, const char **value, uint32_t *value_len) {
    uint32_t i;
    for (i = 0u; i < (uint32_t)(sizeof(fc_entities) / sizeof(fc_entities[0])); i++) {
        const char *n = fc_entities[i].name;
        if (strlen(n) == len && memcmp(n, name, len) == 0) {
            *value = fc_entities[i].value;
            if (value_len != (uint32_t *)0)
                *value_len = (uint32_t)strlen(fc_entities[i].value);
            return 1;
        }
    }
    return 0;
}

int fc_html_is_legacy_entity(const char *name, uint32_t len) {
    int i;
    for (i = 0; fc_legacy_entities[i] != (const char *)0; i++) {
        if (strlen(fc_legacy_entities[i]) == len && memcmp(fc_legacy_entities[i], name, len) == 0)
            return 1;
    }
    return 0;
}

/* Numeric character reference replacement table (§13.2.5.80). */
uint32_t fc_html_decode_numeric_ref(uint32_t code) {
    if (code == 0x00u)
        return 0xFFFDu;
    if (code <= 0x7Fu)
        return code;
    switch (code) {
    case 0x80u: return 0x20ACu;
    case 0x82u: return 0x201Au;
    case 0x83u: return 0x0192u;
    case 0x84u: return 0x201Eu;
    case 0x85u: return 0x2026u;
    case 0x86u: return 0x2020u;
    case 0x87u: return 0x2021u;
    case 0x88u: return 0x02C6u;
    case 0x89u: return 0x2030u;
    case 0x8Au: return 0x0160u;
    case 0x8Bu: return 0x2039u;
    case 0x8Cu: return 0x0152u;
    case 0x8Eu: return 0x017Du;
    case 0x91u: return 0x2018u;
    case 0x92u: return 0x2019u;
    case 0x93u: return 0x201Cu;
    case 0x94u: return 0x201Du;
    case 0x95u: return 0x2022u;
    case 0x96u: return 0x2013u;
    case 0x97u: return 0x2014u;
    case 0x98u: return 0x02DCu;
    case 0x99u: return 0x2122u;
    case 0x9Au: return 0x0161u;
    case 0x9Bu: return 0x203Au;
    case 0x9Cu: return 0x0153u;
    case 0x9Eu: return 0x017Eu;
    case 0x9Fu: return 0x0178u;
    default: break;
    }
    if (code >= 0xD800u && code <= 0xDFFFu)
        return 0xFFFDu;
    if (code > 0x10FFFFu)
        return 0xFFFDu;
    if ((code & 0xFFFFu) == 0xFFFEu || (code & 0xFFFFu) == 0xFFFFu)
        return 0xFFFDu;
    if (code >= 0xFDD0u && code <= 0xFDEFu)
        return 0xFFFDu;
    return code;
}

static int fc_is_ascii_alnum(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* Parse a character reference starting at src[pos] == '&'.  Writes the
 * decoded UTF-8 bytes to out (max 16) and the number of input bytes consumed.
 * Returns 1 on success, 0 if the '&' is not a character reference. */
int fc_html_entity_at(const unsigned char *src, uint32_t len, uint32_t pos,
                      char out[16], uint32_t *out_len, uint32_t *consumed,
                      int in_attr) {
    uint32_t i;
    *out_len = 0u;
    *consumed = 0u;
    if (pos >= len || src[pos] != '&')
        return 0;
    i = pos + 1u;
    if (i < len && src[i] == '#') {
        uint32_t code = 0u;
        uint32_t digits = 0u;
        int hex = 0;
        i++;
        if (i < len && (src[i] == 'x' || src[i] == 'X')) {
            hex = 1;
            i++;
        }
        while (i < len) {
            unsigned char c = src[i];
            int d = -1;
            if (c >= '0' && c <= '9')
                d = (int)(c - '0');
            else if (hex && c >= 'a' && c <= 'f')
                d = (int)(c - 'a') + 10;
            else if (hex && c >= 'A' && c <= 'F')
                d = (int)(c - 'A') + 10;
            if (d < 0)
                break;
            if (code <= 0x110000u)
                code = code * (hex ? 16u : 10u) + (uint32_t)d;
            digits++;
            i++;
        }
        if (digits == 0u)
            return 0;
        if (i < len && src[i] == ';')
            i++;
        code = fc_html_decode_numeric_ref(code);
        fc_utf8_encode(code, out, out_len);
        *consumed = i - pos;
        return 1;
    }
    {
        uint32_t name_start = i;
        uint32_t name_max = 0u;
        uint32_t try_len;
        while (i < len && name_max < 32u && fc_is_ascii_alnum(src[i])) {
            i++;
            name_max++;
        }
        for (try_len = name_max; try_len >= 1u; try_len--) {
            const char *value = "";
            uint32_t vlen = 0u;
            if (!fc_html_named_entity((const char *)(src + name_start), try_len, &value, &vlen))
                continue;
            {
                uint32_t after = name_start + try_len;
                int has_semi = (after < len && src[after] == ';');
                if (!has_semi) {
                    if (in_attr)
                        continue;
                    if (!fc_html_is_legacy_entity((const char *)(src + name_start), try_len))
                        continue;
                }
                if (in_attr && !has_semi && after < len) {
                    unsigned char nxt = src[after];
                    if (nxt == '=' || fc_is_ascii_alnum(nxt))
                        continue;
                }
                if (vlen > 15u)
                    vlen = 15u;
                memcpy(out, value, vlen);
                out[vlen] = '\0';
                *out_len = vlen;
                *consumed = (has_semi ? after + 1u : after) - pos;
                return 1;
            }
        }
    }
    return 0;
}

/* Public: decode all character references in a buffer. */
uint32_t fc_html_decode_entities(const char *src, uint32_t len, char *out, uint32_t cap) {
    uint32_t i = 0u;
    uint32_t w = 0u;
    fc_sbuf b;
    char nul[1];
    if (src == (const char *)0 || out == (char *)0 || cap == 0u)
        return 0u;
    fc_sbuf_init(&b);
    while (i < len) {
        if (src[i] == '&') {
            char dec[16];
            uint32_t dlen = 0u;
            uint32_t consumed = 0u;
            if (fc_html_entity_at((const unsigned char *)src, len, i, dec, &dlen, &consumed, 0) &&
                dlen > 0u) {
                fc_sbuf_append(&b, dec, dlen);
                i += consumed;
                continue;
            }
        }
        fc_sbuf_append(&b, src + i, 1u);
        i++;
    }
    w = b.len;
    if (w + 1u > cap)
        w = cap - 1u;
    if (w > 0u && b.data != (char *)0)
        memcpy(out, b.data, w);
    nul[0] = '\0';
    memcpy(out + w, nul, 1u);
    fc_sbuf_free(&b);
    return w;
}
