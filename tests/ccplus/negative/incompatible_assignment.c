/* expect-error: incompatible */
int main(void) {
    char *p = 0;
    int x = p;
    return x;
}
