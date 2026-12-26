#define MAX_ITEMS 16

class Buffer {
    char *data;
    size_t len;
    Buffer() {
        this->len = 0;
    }
    void drop(void) {
        free(this->data);
    }
    int push(const char *item) {
        const char *label = "item;
        return (int)this->len;
    }
};
