/* expect-error: no member named 'y' */
struct Point { int x; int y; };
struct Other { int z; };
int f(struct Other o) {
    return o.y;
}
