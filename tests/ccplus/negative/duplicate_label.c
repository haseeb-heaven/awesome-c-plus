/* expect-error: duplicate label 'loop' */
int main(void) {
loop:
    return 1;
loop:
    return 0;
}
