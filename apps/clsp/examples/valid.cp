#define API_VERSION 3

typedef struct Point {
    int x;
    int y;
} Point;

class Counter {
    int value;

    Counter() {
        this->value = 0;
    }

    void drop(void) {
        this->value = 0;
    }

    int bump(int by) {
        this->value = this->value + by;
        return this->value;
    }
};

enum State { STATE_IDLE, STATE_ACTIVE, STATE_DONE };

static int square(int n) {
    return n * n;
}
