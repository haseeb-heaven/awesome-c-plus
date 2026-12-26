/* expect-error: invalid cast */
struct Pair { int a; };
int main(void) {
    struct Pair p;
    return (int)p;
}
