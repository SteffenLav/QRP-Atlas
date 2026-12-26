// Host test for main/feat/psk31_qdx_seg.c: the segments the firmware sends to a
// QDX are rendered with phase continuity, optionally passed through a model of
// the QDX tone measurement, and decoded by our own receiver.
// gcc -O2 -Wall -Imain/feat test/psk31_qdx_seg_harness.c main/feat/psk31_qdx_seg.c main/feat/psk31_tx_core.c main/feat/psk31.c -lm
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "psk31.h"
#include "psk31_qdx_seg.h"
#define FS 48000
#define PI 3.14159265358979323846
#define MAXN (FS * 40)
static float x[MAXN], y[MAXN];
static char got[512]; static int ngot;
static void on_rx(char c, void *u) { (void)u; if (ngot < 500) got[ngot++] = c; }

static int render(int fast, const char *text, float tone, double *spanmax)
{
    static psk31_txc_t tx; static psk31_qdx_seg_t g;
    psk31_txc_init(&tx, FS, tone); psk31_txc_set_fast(&tx, fast, FS, tone);
    psk31_txc_push(&tx, text); psk31_txc_end(&tx);
    psk31_qdx_seg_init(&g, &tx, tone, 40, 180);
    int n = 0; double ph = 0, fmax = 0; float hz; uint32_t ns;
    while (psk31_qdx_seg_next(&g, NULL, NULL, &hz, &ns)) {
        if (hz - tone > fmax) fmax = hz - tone;
        for (uint32_t i = 0; i < ns && n < MAXN; i++) { x[n++] = (float)sin(ph); ph += 2 * PI * hz / FS; }
    }
    *spanmax = fmax; return n;
}
static void qdx_model(int n, int min_samples)
{
    double f = 1500; int start = -1, prev_neg = 0, cyc = 0; double ph = 0;
    for (int i = 0; i < n; i++) {
        int neg = x[i] < 0;
        if (prev_neg && !neg) {
            if (start < 0) { start = i; cyc = 0; }
            else { cyc++; if (i - start >= min_samples) { f = (double)cyc * FS / (double)(i - start); start = i; cyc = 0; } }
        }
        prev_neg = neg; ph += 2 * PI * f / FS; y[i] = (float)sin(ph);
    }
}
static int lcs(const char *a, const char *b)
{
    int n = strlen(a), m = strlen(b); static int d[400][400];
    for (int i = 0; i <= n; i++) for (int j = 0; j <= m; j++)
        d[i][j] = (!i || !j) ? 0 : (a[i-1] == b[j-1] ? d[i-1][j-1] + 1 : (d[i-1][j] > d[i][j-1] ? d[i-1][j] : d[i][j-1]));
    return d[n][m];
}
static int decode(const float *s, int n, int fast, float tone)
{
    static psk31_t rx; static float z[480];
    psk31_init_baud(&rx, FS, tone, fast ? PSK63_BAUD : PSK31_BAUD);
    ngot = 0; memset(got, 0, sizeof got);
    for (int i = 0; i < n; i += 480) { int m = n - i < 480 ? n - i : 480; psk31_feed(&rx, s + i, z, m, on_rx, NULL); }
    return ngot;
}
int main(void)
{
    const char *t = "CQ CQ de OZ1LAV pse k\n"; int bad = 0;
    for (int fast = 0; fast < 2; fast++) for (int ti = 0; ti < 3; ti++) {
        float tone = ti == 0 ? 800 : ti == 1 ? 1500 : 2300; double fmax;
        int n = render(fast, t, tone, &fmax);
        decode(x, n, fast, tone);
        int ideal = lcs(t, got) * 1000 / (int)strlen(t);
        int peak = psk31_qdx_peak_hz(fast);
        int ms[] = { 480, 240 }; int q[2];
        for (int k = 0; k < 2; k++) { qdx_model(n, ms[k]); decode(y, n, fast, tone); q[k] = lcs(t, got) * 1000 / (int)strlen(t); }
        printf("%s tone %4.0f: %d samples, peak +%.1f Hz (limit %d), exact segments %d, QDX model 480: %d, 240: %d\n",
               fast ? "PSK63" : "PSK31", tone, n, fmax, peak, ideal, q[0], q[1]);
        if (ideal != 1000 || fmax > peak) bad++;
        if (!fast && q[0] != 1000) bad++;
        if (fast && q[1] != 1000) bad++;
    }
    printf(bad ? "FAIL\n" : "PASS\n");
    return bad != 0;
}
