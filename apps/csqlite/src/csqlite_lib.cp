/* csqlite_lib.cp — library translation unit for embedding csqlite.
 *
 * Compile to an object file and link it into a C program:
 *   c+ -c src/csqlite_lib.cp --release --sanitize=none -o bin/csqlite.o
 *   cc app.c bin/csqlite.o "$CPLUS_SDK/lib/libcplus_runtime.a" -o app
 * See include/csqlite.h for the public API.
 */
#include "engine.hp"
