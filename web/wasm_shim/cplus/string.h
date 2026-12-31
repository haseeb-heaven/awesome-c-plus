/* Minimal stand-in for <cplus/string.h> when compiling lowered C for wasm32.
 * The STL string helpers are emitted into the lowered C itself, so the shim
 * only needs the shared C+ runtime declarations. */
#ifndef CPLUS_STL_STRING_H
#define CPLUS_STL_STRING_H
#include <cplus/cplus.h>
#endif /* CPLUS_STL_STRING_H */
