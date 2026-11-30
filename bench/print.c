#include <stdio.h>

int main(void) {
    for (long long i = 0; i < 1000000; ++i)
        printf("line %lld value %lld\n", i, i * 3);
    return 0;
}
