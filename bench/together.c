#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { LIMIT = 6000000, CHUNKS = 256 };

static atomic_long next_chunk;
static atomic_long primes;

static int64_t is_prime(int64_t n) {
    if (n < 2) return 0;
    for (int64_t d = 2; d * d <= n; ++d)
        if (n % d == 0) return 0;
    return 1;
}

static void* work(void* unused) {
    (void)unused;
    int64_t found = 0;
    long chunk;
    while ((chunk = atomic_fetch_add(&next_chunk, 1)) < CHUNKS) {
        const int64_t begin = (int64_t)LIMIT * chunk / CHUNKS;
        const int64_t end = (int64_t)LIMIT * (chunk + 1) / CHUNKS;
        for (int64_t n = begin; n < end; ++n) found += is_prime(n);
    }
    atomic_fetch_add(&primes, found);
    return NULL;
}

int main(void) {
    const long count = sysconf(_SC_NPROCESSORS_ONLN);
    pthread_t* threads = malloc((size_t)count * sizeof *threads);
    for (long i = 0; i < count; ++i) pthread_create(&threads[i], NULL, work, NULL);
    for (long i = 0; i < count; ++i) pthread_join(threads[i], NULL);
    printf("primes: %ld\n", atomic_load(&primes));
    free(threads);
    return 0;
}
