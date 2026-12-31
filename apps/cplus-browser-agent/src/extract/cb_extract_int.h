/* cb_extract_int.h — internal entry point for the extract module files.
 *
 * The extractor and its state records are classes with their methods inline
 * in cb_extract.hp; the string/JSON/URL algorithms stay in the .cp units as
 * helpers. This header simply pulls in the public contract so every extract
 * .cp file (and the test harness) sees the same definitions.
 */
#ifndef CB_EXTRACT_INT_H
#define CB_EXTRACT_INT_H

#include <stddef.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "../include/cb_css.hp"
#include "../include/cb_html.hp"

#endif /* CB_EXTRACT_INT_H */
