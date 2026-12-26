/* sorting.c — classic sorting algorithms with a shared compare callback. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*CompareFn)(int a, int b);

static int compare_ascending(int a, int b) {
    return (a > b) - (a < b);
}

static int compare_descending(int a, int b) {
    return (b > a) - (b < a);
}

static void swap_ints(int *a, int *b) {
    int t = *a;
    *a = *b;
    *b = t;
}

static int partition(int *values, int low, int high, CompareFn cmp) {
    int pivot = values[high];
    int i = low - 1;
    int j;
    for (j = low; j < high; j++) {
        if (cmp(values[j], pivot) <= 0) {
            i++;
            swap_ints(&values[i], &values[j]);
        }
    }
    swap_ints(&values[i + 1], &values[high]);
    return i + 1;
}

void quicksort(int *values, int low, int high, CompareFn cmp) {
    if (low >= high)
        return;
    {
        int pivot = partition(values, low, high, cmp);
        quicksort(values, low, pivot - 1, cmp);
        quicksort(values, pivot + 1, high, cmp);
    }
}

static void merge_runs(int *values, int *scratch, int left, int mid, int right, CompareFn cmp) {
    int i = left;
    int j = mid + 1;
    int k = left;
    while (i <= mid && j <= right) {
        if (cmp(values[i], values[j]) <= 0)
            scratch[k++] = values[i++];
        else
            scratch[k++] = values[j++];
    }
    while (i <= mid)
        scratch[k++] = values[i++];
    while (j <= right)
        scratch[k++] = values[j++];
    for (i = left; i <= right; i++)
        values[i] = scratch[i];
}

void merge_sort(int *values, int *scratch, int left, int right, CompareFn cmp) {
    int mid;
    if (left >= right)
        return;
    mid = left + (right - left) / 2;
    merge_sort(values, scratch, left, mid, cmp);
    merge_sort(values, scratch, mid + 1, right, cmp);
    merge_runs(values, scratch, left, mid, right, cmp);
}

static void sift_down(int *values, int start, int end, CompareFn cmp) {
    int root = start;
    while (root * 2 + 1 <= end) {
        int child = root * 2 + 1;
        int swap_index = root;
        if (cmp(values[swap_index], values[child]) < 0)
            swap_index = child;
        if (child + 1 <= end && cmp(values[swap_index], values[child + 1]) < 0)
            swap_index = child + 1;
        if (swap_index == root)
            return;
        swap_ints(&values[root], &values[swap_index]);
        root = swap_index;
    }
}

void heap_sort(int *values, int count, CompareFn cmp) {
    int start;
    int end;
    for (start = (count - 2) / 2; start >= 0; start--)
        sift_down(values, start, count - 1, cmp);
    for (end = count - 1; end > 0; end--) {
        swap_ints(&values[end], &values[0]);
        sift_down(values, 0, end - 1, cmp);
    }
}

static int insertion_sort(int *values, int count, CompareFn cmp) {
    int i;
    int moves = 0;
    for (i = 1; i < count; i++) {
        int key = values[i];
        int j = i - 1;
        while (j >= 0 && cmp(values[j], key) > 0) {
            values[j + 1] = values[j];
            j--;
            moves++;
        }
        values[j + 1] = key;
    }
    return moves;
}

static int is_sorted(const int *values, int count, CompareFn cmp) {
    int i;
    for (i = 1; i < count; i++) {
        if (cmp(values[i - 1], values[i]) > 0)
            return 0;
    }
    return 1;
}

static void print_values(const char *label, const int *values, int count) {
    int i;
    printf("%s:", label);
    for (i = 0; i < count; i++)
        printf(" %d", values[i]);
    printf("\n");
}

static unsigned int next_random(unsigned int state) {
    state = state * 1103515245u + 12345u;
    return (state >> 16) & 0x7fffu;
}

int main(void) {
    int data[24];
    int scratch[24];
    int i;
    unsigned int seed = 42u;
    for (i = 0; i < 24; i++) {
        seed = next_random(seed);
        data[i] = (int)(seed % 200u) - 100;
    }
    print_values("input     ", data, 24);

    memcpy(scratch, data, sizeof(data));
    quicksort(scratch, 0, 23, compare_ascending);
    printf("quicksort sorted=%d\n", is_sorted(scratch, 24, compare_ascending));

    {
        int work[24];
        int extra[24];
        memcpy(work, data, sizeof(data));
        merge_sort(work, extra, 0, 23, compare_descending);
        print_values("merge-desc", work, 24);
        printf("merge_sort sorted=%d\n", is_sorted(work, 24, compare_descending));
    }

    {
        int work[24];
        memcpy(work, data, sizeof(data));
        heap_sort(work, 24, compare_ascending);
        printf("heap_sort sorted=%d equal_quicksort=%d\n", is_sorted(work, 24, compare_ascending),
               memcmp(work, scratch, sizeof(work)) == 0);
    }

    {
        int work[24];
        int moves;
        memcpy(work, data, sizeof(data));
        moves = insertion_sort(work, 24, compare_ascending);
        printf("insertion sorted=%d moves=%d\n", is_sorted(work, 24, compare_ascending), moves);
    }

    {
        int single[1] = {7};
        int empty[3] = {0, 0, 0};
        quicksort(single, 0, 0, compare_ascending);
        heap_sort(empty, 0, compare_ascending);
        printf("edge single=%d empty_ok=%d\n", single[0], is_sorted(empty, 0, compare_ascending));
    }
    return 0;
}
