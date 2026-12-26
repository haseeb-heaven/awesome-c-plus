/* expect-error: duplicate case value '2' */
int f(int x) {
    switch (x) {
    case 2:
        return 1;
    case 2:
        return 2;
    }
    return 0;
}
