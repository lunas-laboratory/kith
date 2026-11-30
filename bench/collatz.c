#include <stdint.h>
#include <stdio.h>

int main(void) {
    int64_t best = 0, bestLen = 0;
    for (int64_t start = 1; start < 3000000; ++start) {
        int64_t x = start, len = 0;
        while (x != 1) {
            if (x % 2 == 0) x = x / 2;
            else x = 3 * x + 1;
            ++len;
        }
        if (len > bestLen) {
            bestLen = len;
            best = start;
        }
    }
    printf("best: %lld len: %lld\n", (long long)best, (long long)bestLen);
    return 0;
}
