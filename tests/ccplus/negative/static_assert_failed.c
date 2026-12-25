/* expect-error: static assertion failed */
_Static_assert(sizeof(int) == 8, "int is 8 bytes");
int main(void) { return 0; }
