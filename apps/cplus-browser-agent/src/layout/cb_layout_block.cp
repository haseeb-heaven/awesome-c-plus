/* cb_layout_block.cp — block formatting context, width resolution, margin
 * collapsing, replaced-box sizing and scroll bounds.
 *
 * The block-flow algorithms are CbLayoutCtx methods (cb_layout_internal.hp);
 * this unit only pulls in the shared engine definition.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"
