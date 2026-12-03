#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    double x, y, vx, vy;
} Body;

static void print_trimmed(double value) {
    char text[64];
    snprintf(text, sizeof text, "%.9f", value);
    char* dot = strchr(text, '.');
    char* end = text + strlen(text) - 1;
    while (end > dot + 1 && *end == '0') {
        *end = '\0';
        --end;
    }
    printf("%s", text);
}

int main(void) {
    Body* b = malloc(sizeof *b);
    b->x = 0.0; b->y = 0.0; b->vx = 1.0; b->vy = 0.5;
    for (int64_t i = 0; i < 200000000; ++i) {
        b->x = b->x + b->vx * 0.001;
        b->y = b->y + b->vy * 0.001;
        b->vy = b->vy - 0.0000001;
    }
    printf("pos: ");
    print_trimmed(b->x);
    printf(" ");
    print_trimmed(b->y);
    printf("\n");
    return 0;
}
