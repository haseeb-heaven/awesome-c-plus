/* expect-error: cannot take the address of an rvalue */
int main(void) {
    int *p = &(1 + 2);
    return *p;
}
