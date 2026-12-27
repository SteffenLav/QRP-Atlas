// ssb_image_harness.c - image rejection of the FT8/WSPR capture, on the host.
//
// Build + run (from the repo root):
//   gcc -O2 -Wall -Wextra -I main -o test/ssb_image_harness.exe test/ssb_image_harness.c -lm
//   ./test/ssb_image_harness.exe
//
// Links main/dsp/ssb_image.h itself, not a copy. A tone above the dial must
// pass at the old level (real part only = amplitude 1, here x 1), the same tone
// below the dial must vanish. A sign error swaps the two and every decoder
// goes deaf without an error, so the sign is checked first.
#include <stdio.h>
#include <stdlib.h>
#include "dsp/ssb_image.h"

static double level_db(double hz, int chunk)
{
    static ssb_image_t s;
    ssb_image_reset(&s);
    double sum = 0; int cnt = 0, t = 0;
    float i[256], q[256];
    while (t < 24000) {
        for (int k = 0; k < chunk; k++) {
            double a = 2.0 * 3.14159265358979 * hz * (t + k) / 12000.0;
            i[k] = (float)cos(a); q[k] = (float)sin(a);
        }
        ssb_image_process(&s, i, q, chunk);
        for (int k = 0; k < chunk; k++, t++) if (t > 500) { sum += i[k] * i[k]; cnt++; }
    }
    return 10.0 * log10(2.0 * sum / cnt + 1e-20);
}

int main(void)
{
    int bad = 0;
    const double f[] = { 200, 300, 500, 1000, 1500, 2000, 2500, 3000, 3500 };
    printf("   Hz   above dial   below dial (dB)\n");
    for (unsigned k = 0; k < sizeof f / sizeof *f; k++) {
        double u = level_db(f[k], 256), l = level_db(-f[k], 256);
        int ok = fabs(u) < (f[k] < 300 ? 1.0 : 0.2) && l < (f[k] < 300 ? -20 : -45);
        printf("%5.0f   %8.2f   %8.1f   %s\n", f[k], u, l, ok ? "ok" : "FAIL");
        bad += !ok;
    }
    double d = fabs(level_db(1500, 256) - level_db(1500, 7));      /* chunking */
    printf("chunk size changes level by %.4f dB %s\n", d, d < 0.01 ? "ok" : "FAIL");
    bad += !(d < 0.01);
    printf(bad ? "FAILED: %d\n" : "all passed\n", bad);
    return bad != 0;
}
