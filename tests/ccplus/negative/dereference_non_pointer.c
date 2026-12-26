/* expect-error: indirection requires a pointer operand */
int main(void) {
    int value = 3;
    return *value;
}
