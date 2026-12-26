/* expect-error: invalid operands to binary '+' */
struct Pair { int a; int b; };
int main(void) {
    struct Pair p;
    struct Pair q;
    return p + q;
}
