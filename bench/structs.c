#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    double x, y, vx, vy;
} Body;

int main(void) {
    Body* b = malloc(sizeof *b);
    b->x = 0.0; b->y = 0.0; b->vx = 1.0; b->vy = 0.5;
    for (int64_t i = 0; i < 200000000; ++i) {
        b->x = b->x + b->vx * 0.001;
        b->y = b->y + b->vy * 0.001;
        b->vy = b->vy - 0.0000001;
    }
    printf("pos: %.9f %.9f\n", b->x, b->y);
    return 0;
}
