#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "include/cb_base.hp"
static int f(void) { CbIntern in; uint32_t id = in.get("abc"); return (int)id; }
int main(void) { return f(); }
