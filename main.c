#include <stdio.h>

int main(void) {
    for (int a = 1; a <= 9; a += 2) {
        for (int b = 1; b <= 10; b++) {
            printf("%2dx%-2d = %-3d    %2dx%-2d = %-3d\n",
                   a, b, a * b,
                   a + 1, b, (a + 1) * b);
        }
        printf("\n");
    }

    return 0;
}