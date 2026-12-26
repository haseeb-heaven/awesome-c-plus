/*
 * tour.cp — a small Modern C+ program used in the cvi screenshots.
 * Build: c+ build samples/tour.cp --release -o bin/tour
 */
#include "cplus/cplus.h"
#include <stdio.h>

#define MAX_ITEMS 16

typedef struct {
    const char *name;
    int weight;
    double score;
} Item;

class Bag {
    Item items[MAX_ITEMS];
    int count;

    Bag() {
        this->count = 0;
    }

    int add(const char *name, int weight) {
        if (this->count >= MAX_ITEMS) return -1;
        int i = this->count;
        this->items[i].name = name;
        this->items[i].weight = weight;
        this->items[i].score = (double)weight * 1.5;
        this->count++;
        return i;
    }

    double total() {
        double sum = 0.0;
        for (int i = 0; i < this->count; i++) {
            sum += this->items[i].score;
        }
        return sum;
    }
};

int main(void) {
    Bag bag = Bag();
    bag.add("rope", 4);
    bag.add("lamp", 2);
    bag.add("water", 6);
    printf("items=%d total=%.1f\n", bag.count, bag.total());
    return bag.total() > 10.0 ? 0 : 1;
}
