/* expect-error: not a structure or union */
int main(void) {
    int value = 3;
    return value.field;
}
