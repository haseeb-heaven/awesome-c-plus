/* welcome.cp — a small Modern C+ program opened by the C+ code editor demo.
 *
 * C+ adds classes with methods, references, deterministic drops and a
 * standard library on top of C. This file highlights keywords, types,
 * strings, numbers, preprocessor lines and comments in the editor.
 */
#include <stdio.h>
#include <string.h>
#include "cplus/cplus.h"

#define MAX_TASKS 16

class Task {
    char title[64];
    int priority;
    int done;

    Task(const char *name, int prio) {
        self->priority = prio;
        self->done = 0;
        snprintf(self->title, sizeof self->title, "%s", name);
    }

    void complete(void) {
        self->done = 1;
    }

    int score(void) {
        if (self->done)
            return 0;
        return self->priority * 10;
    }
};

class TaskBoard {
    Task *items[MAX_TASKS];
    int count;

    TaskBoard(void) { self->count = 0; }

    int add(Task *task) {
        if (self->count >= MAX_TASKS)
            return -1;
        self->items[self->count] = task;
        self->count++;
        return self->count;
    }

    int total_score(void) {
        int sum = 0;
        for (int i = 0; i < self->count; i++)
            sum += self->items[i]->score();
        return sum;
    }
};

int main(void) {
    TaskBoard board = TaskBoard();
    Task first = Task("write the editor", 3);
    Task second = Task("test the editor", 5);

    board.add(&first);
    board.add(&second);
    first.complete();

    printf("open tasks score: %d\n", board.total_score());
    printf("the board holds %d tasks\n", 2);
    return 0;
}
