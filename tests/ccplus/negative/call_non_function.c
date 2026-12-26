/* expect-error: not a function or function pointer */
int main(void) {
    int value = 3;
    return value(1);
}
