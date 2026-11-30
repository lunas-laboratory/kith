#include <stdint.h>
#include <stdio.h>

int main(void) {
    const int64_t size = 1600;
    int64_t inside = 0;
    for (int64_t py = 0; py < size; ++py) {
        for (int64_t px = 0; px < size; ++px) {
            const double cr = 3.0 * px / size - 2.0;
            const double ci = 2.0 * py / size - 1.0;
            double zr = 0.0, zi = 0.0;
            int64_t k = 0;
            while (k < 100 && zr * zr + zi * zi < 4.0) {
                const double t = zr * zr - zi * zi + cr;
                zi = 2.0 * zr * zi + ci;
                zr = t;
                ++k;
            }
            if (k == 100) ++inside;
        }
    }
    printf("inside: %lld\n", (long long)inside);
    return 0;
}
