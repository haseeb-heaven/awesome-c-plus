/* expect-error: use of undeclared label 'nowhere' */
int main(void) {
    goto nowhere;
    return 0;
}
