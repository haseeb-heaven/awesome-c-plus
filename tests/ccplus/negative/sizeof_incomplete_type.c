/* expect-error: incomplete type */
struct Forward;
int main(void) {
    return (int)sizeof(struct Forward);
}
