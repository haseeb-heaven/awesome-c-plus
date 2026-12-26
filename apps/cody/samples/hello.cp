/* hello.cp — a small C+ program */
#include <stdio.h>

#define MAX_ITEMS 64

typedef struct {
    char name[32];
    int count;
} Item;

static int total(const Item *items, int n) {
    int sum = 0;
    for (int i = 0; i < n; i++) sum += items[i]->count;
    return sum;
}

int main(void) {
    Item items[MAX_ITEMS];
    int n = 0;
    // fill a few items
    for (int i = 0; i < 5; i++) {
        items[i].count = i * 3 + 1;
        n++;
    }
    printf("total = %d\n", total(items, n));
    return 0;
}
