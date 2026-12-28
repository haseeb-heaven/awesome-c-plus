/* cb_extract_int.h — internal helpers shared by the extract module files.
 * Not a public contract: only the extract module sources include this header.
 */
#ifndef CB_EXTRACT_INT_H
#define CB_EXTRACT_INT_H

#include <stddef.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "../include/cb_css.hp"
#include "../include/cb_html.hp"

/* ------------------------------------------------------------------ */
/* Element classification                                              */
/* ------------------------------------------------------------------ */

typedef enum CbxTag {
    CBX_TAG_INLINE = 0,
    CBX_TAG_BLOCK,
    CBX_TAG_P,
    CBX_TAG_HEADING,
    CBX_TAG_HR,
    CBX_TAG_BR,
    CBX_TAG_PRE,
    CBX_TAG_QUOTE,
    CBX_TAG_OL,
    CBX_TAG_UL,
    CBX_TAG_LI,
    CBX_TAG_DL,
    CBX_TAG_DT,
    CBX_TAG_DD,
    CBX_TAG_FIGCAPTION,
    CBX_TAG_A,
    CBX_TAG_EM,
    CBX_TAG_STRONG,
    CBX_TAG_DEL,
    CBX_TAG_CODE,
    CBX_TAG_SUB,
    CBX_TAG_SUP,
    CBX_TAG_KBD,
    CBX_TAG_Q,
    CBX_TAG_ABBR,
    CBX_TAG_RUBY,
    CBX_TAG_RT,
    CBX_TAG_RP,
    CBX_TAG_IMG,
    CBX_TAG_MEDIA,
    CBX_TAG_TABLE,
    CBX_TAG_CAPTION,
    CBX_TAG_ROWGROUP,
    CBX_TAG_TR,
    CBX_TAG_CELL,
    CBX_TAG_SUMMARY,
    CBX_TAG_DIALOG,
    CBX_TAG_INPUT,
    CBX_TAG_BUTTON,
    CBX_TAG_LABEL,
    CBX_TAG_SCRIPT,
    CBX_TAG_SVG,
    CBX_TAG_MATH,
    CBX_TAG_MJX,
    CBX_TAG_SKIP
} CbxTag;

#define CBX_VIS_NO 0
#define CBX_VIS_YES 1
#define CBX_VIS_INVISIBLE 2
#define CBX_VIS_MARK 3

CbxTag cbx_tag_of(const CbDom *dom, uint32_t node);
const char *cbx_tag_name(const CbDom *dom, uint32_t node);
int cbx_breaks_line(CbxTag t);
int cbx_breaks_any(CbxTag t);
int cbx_is_ws(unsigned char c);
int cbx_is_block_tag(CbxTag t);
int cbx_streq(const char *a, const char *b);
int cbx_streq_ci(const char *a, const char *b);
int cbx_prefix_ci(const char *s, const char *prefix);
const char *cbx_attr(const CbDom *dom, uint32_t node, const char *name);
void cbx_collapse(const char *s, size_t len, CbBuf *out);
int cbx_has_visible_text(const CbDom *dom, uint32_t node);
int cbx_node_shows(const CbDom *dom, const CbStyleTable *styles, uint32_t node, CbxTag tag);
int cbx_noise(const CbDom *dom, uint32_t node);
int cbx_text_of_node(const CbDom *dom, uint32_t node, CbBuf *out);
void cbx_json_append(CbBuf *b, const char *s);
int cbx_is_word_byte(unsigned char c);

/* ------------------------------------------------------------------ */
/* URL resolution                                                      */
/* ------------------------------------------------------------------ */

#define CBX_HREF_EMPTY 0
#define CBX_HREF_FRAGMENT 1
#define CBX_HREF_WEB 2
#define CBX_HREF_OTHER 3
#define CBX_HREF_INERT 4

typedef struct CbxBase {
    CbBuf scheme;
    CbBuf host;
    CbBuf dir;
    CbBuf path;
    CbBuf query;
    int ok;
} CbxBase;

void cbx_base_init(CbxBase *b);
void cbx_base_drop(CbxBase *b);
int cbx_parse_base(const char *url, CbxBase *b);
int cbx_base_of(const CbDom *dom, const char *given, CbxBase *b);
int cbx_resolve_url(const CbxBase *base, const char *href, CbBuf *out);
void cbx_url_value(const CbxBase *base, const char *href, CbBuf *out);

/* ------------------------------------------------------------------ */
/* Visible text                                                        */
/* ------------------------------------------------------------------ */

int cbx_visible_text(const CbDom *dom, const CbStyleTable *styles, uint32_t top, int prune, int alt,
                     CbBuf *out);

/* ------------------------------------------------------------------ */
/* Markdown                                                            */
/* ------------------------------------------------------------------ */

int cbx_markdown_at(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                    uint32_t root, CbBuf *out);

/* ------------------------------------------------------------------ */
/* Tables / grid                                                       */
/* ------------------------------------------------------------------ */

typedef struct CbxCell {
    size_t from;
    size_t to;
    uint32_t row;
    uint32_t cols;
    uint32_t rows;
    int head;
    unsigned char align;
} CbxCell;

#define CBX_NO_CELL 0xFFFFFFFFu
#define CBX_BY_COL 0x80000000u
#define CBX_BY_ROW 0x40000000u
#define CBX_CELL_BITS 0x3FFFFFFFu

typedef struct CbxGrid {
    uint32_t *at;
    size_t at_count;
    size_t at_cap;
    size_t *row_start;
    size_t *row_end;
    size_t row_count;
    size_t row_cap;
    size_t width;
} CbxGrid;

void cbx_grid_drop(CbxGrid *g);
int cbx_grid_lay_out(const CbxCell *cells, size_t cell_count, uint32_t rows, CbxGrid *g);
uint32_t cbx_grid_entry(const CbxGrid *g, uint32_t row, size_t col);
uint32_t cbx_num_attr(const CbDom *dom, uint32_t node, const char *name, uint32_t def);

/* ------------------------------------------------------------------ */
/* JSON value tree (spec + json_ld)                                    */
/* ------------------------------------------------------------------ */

typedef enum CbxJsonType {
    CBX_JSON_NULL = 0,
    CBX_JSON_BOOL,
    CBX_JSON_NUM,
    CBX_JSON_STR,
    CBX_JSON_ARR,
    CBX_JSON_OBJ
} CbxJsonType;

typedef struct CbxJson {
    CbxJsonType type;
    int boolean;
    double number;
    char *str;
    size_t slen;
    struct CbxJson **items;
    char **keys;
    size_t *key_lens;
    size_t count;
    size_t cap;
} CbxJson;

CPLUS_NULLABLE CbxJson *cbx_json_parse(const char *s, size_t len);
typedef struct CbxJsonSlot { CbxJson *v; } CbxJsonSlot;
void cbx_json_free(CbxJson *v);
int cbx_json_encode(const CbxJson *v, CbBuf *out);
CPLUS_NULLABLE const CbxJson *cbx_json_get(const CbxJson *obj, const char *key);

#endif /* CB_EXTRACT_INT_H */
