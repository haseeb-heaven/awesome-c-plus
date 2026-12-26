#include <stdio.h>

struct point { int x; int y; };

int add(int a, int b) { return a + b; }

int main(void) {
  struct point p;
  int total = 0;
  for (int i = 0; i < 10; i++) {
    if (i % 2 == 0) total = total + i * 2; else total -= 1;
  }
  while (total > 100) { total = total / 2; }
  printf("%d\n", add(total, p.x));
  return 0;
}
