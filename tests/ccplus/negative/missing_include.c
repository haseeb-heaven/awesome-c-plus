/* expect-error: cannot open include file 'does_not_exist.h' */
#include "does_not_exist.h"
int main(void) { return 0; }
