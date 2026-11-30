#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    const int64_t n = 20000000;
    int64_t* flags = malloc((size_t)(n + 1) * sizeof *flags);
    for (int64_t i = 0; i <= n; ++i) flags[i] = 1;

    int64_t count = 0;
    for (int64_t i = 2; i < n + 1; ++i) {
        if (flags[i] == 1) {
            ++count;
            for (int64_t j = i * i; j <= n; j += i) flags[j] = 0;
        }
    }
    printf("primes: %lld\n", (long long)count);
    return 0;
}
