// Host harness for the QDX CW receive decoder. Links the REAL
// main/cw_rx_core.c, and main/cw_decode.c for the squelch the firmware puts
// after it (cw_squelch_push), so the noise test measures what reaches the
// screen.
//
//   gcc -std=c11 -O2 -Wall -Wextra -I main -I test/stub -o cw_rx_harness test/cw_rx_harness.c main/cw_rx_core.c main/cw_decode.c -lm
//   ./cw_rx_harness            # synthetic suite, exit 0 = pass
//   ./cw_rx_harness --sweep    # also print CER vs SNR at 12/20/30 WPM
//
// The generator is this file's own Morse table, NOT cw_rx_core's, so a
// shared table mistake cannot pass (both are the ITU-R M.1677 codes). SNR is
// in 2500 Hz, the WSJT convention: a signal at -10 dB is 10 dB below the
// noise in 2500 Hz, i.e. about +2 dB in the decoder's 150 Hz.
//
// Measured 2026-11-21 (CER, 20 WPM): 0.000 at -4 dB, ~0.05 at -6, ~0.45 at
// -8; 12 WPM holds to -8, 30 WPM to -4. Noise alone, 600 s: 11 characters
// reach the screen. Clean copy 5-50 WPM, AFC +/-60 Hz.
//
// What it does NOT prove: hand-sent CW (weighting, uneven spacing), QSB,
// QRM from a neighbour. The arbiter for those is a real signal on the CW page.

#include "cw_rx_core.h"
#include "cw_decode.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- generator ----------------------------------------------------------- */
static const char *gen_code(char c)
{
    static const char *az[26] = { ".-","-...","-.-.","-..",".","..-.","--.","....","..",".---",
        "-.-",".-..","--","-.","---",".--.","--.-",".-.","...","-","..-","...-",".--","-..-","-.--","--.." };
    static const char *d9[10] = { "-----",".----","..---","...--","....-",".....","-....","--...","---..","----." };
    if (c >= 'A' && c <= 'Z') return az[c - 'A'];
    if (c >= '0' && c <= '9') return d9[c - '0'];
    switch (c) { case '/': return "-..-."; case '?': return "..--.."; case '=': return "-...-";
                 case '.': return ".-.-.-"; case ',': return "--..--"; case '+': return ".-.-."; }
    return NULL;
}

/* xorshift + Box-Muller: repeatable */
static uint64_t g_rng = 88172645463325252ull;
static double urand(void)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return ((g_rng >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}
static double grand(void)
{
    double u1 = urand(), u2 = urand();
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

typedef struct { float *re, *im; int n, cap; } buf_t;

static void push(buf_t *b, float r, float i)
{
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 65536;
        b->re = realloc(b->re, b->cap * sizeof(float));
        b->im = realloc(b->im, b->cap * sizeof(float));
    }
    b->re[b->n] = r; b->im[b->n] = i; b->n++;
}

/* Keyed tone: wpm (PARIS), 5 ms raised-cosine edges, offset_hz from 0. */
static double g_phase;
static void key(buf_t *b, double secs, bool on, double amp, double off_hz)
{
    int n = (int)lround(secs * CW_RX_FS_IN);
    int edge = CW_RX_FS_IN * 5 / 1000;
    for (int k = 0; k < n; k++) {
        double g = 0.0;
        if (on) {
            g = 1.0;
            if (k < edge) g = 0.5 - 0.5 * cos(M_PI * k / edge);
            else if (k >= n - edge) g = 0.5 - 0.5 * cos(M_PI * (n - 1 - k) / edge);
        }
        g_phase += 2.0 * M_PI * off_hz / CW_RX_FS_IN;
        push(b, (float)(amp * g * cos(g_phase)), (float)(amp * g * sin(g_phase)));
    }
}

static void gen_text(buf_t *b, const char *txt, double wpm, double amp, double off_hz)
{
    double u = 1.2 / wpm;
    for (const char *p = txt; *p; p++) {
        if (*p == ' ') { key(b, 4 * u, false, amp, off_hz); continue; }  /* +3 after char = 7 */
        const char *m = gen_code(*p);
        if (!m) continue;
        for (const char *e = m; *e; e++) {
            key(b, (*e == '.') ? u : 3 * u, true, amp, off_hz);
            key(b, e[1] ? u : 3 * u, false, amp, off_hz);
        }
    }
}

/* Add complex noise for snr_db in 2500 Hz, relative to amp. */
static void add_noise(buf_t *b, double amp, double snr_db)
{
    if (snr_db > 90) return;
    double sig = amp * amp;                         /* complex tone power */
    double n2500 = sig / pow(10.0, snr_db / 10.0);
    double var = n2500 * CW_RX_FS_IN / 2500.0;      /* total complex noise power */
    double s = sqrt(var / 2.0);
    for (int i = 0; i < b->n; i++) {
        b->re[i] += (float)(s * grand());
        b->im[i] += (float)(s * grand());
    }
}

/* ---- decode + compare ---------------------------------------------------- */
static float g_snr_max, g_snr_sum; static int g_snr_n;   /* squelch measure seen */
static void snr_reset(void) { g_snr_max = -99; g_snr_sum = 0; g_snr_n = 0; }
static int decode(const buf_t *b, char *out, int out_sz, cw_rx_t *d, bool via_squelch)
{
    cw_squelch_t sq; memset(&sq, 0, sizeof(sq));
    int no = 0;
    char tmp[64];
    for (int i = 0; i < b->n; i += 1024) {
        int m = b->n - i < 1024 ? b->n - i : 1024;
        int k = cw_rx_feed(d, b->re + i, b->im + i, m, tmp, sizeof(tmp));
        if (i > 2 * CW_RX_FS_IN) {
            float r = cw_rx_snr_db(d);
            if (r > g_snr_max) g_snr_max = r;
            g_snr_sum += r; g_snr_n++;
        }
        for (int j = 0; j < k; j++) {
            if (via_squelch) {
                char rel[CW_SQUELCH_HOLD + 2];
                int r = cw_squelch_push(&sq, tmp[j], rel, sizeof(rel));
                for (int q = 0; q < r && no < out_sz - 1; q++) out[no++] = rel[q];
            } else if (no < out_sz - 1) out[no++] = tmp[j];
        }
    }
    out[no] = '\0';
    return no;
}

static void trim(char *s)
{
    int n = (int)strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = '\0';
    int i = 0; while (s[i] == ' ') i++;
    memmove(s, s + i, strlen(s + i) + 1);
}

static int lev(const char *a, const char *b)
{
    int la = (int)strlen(a), lb = (int)strlen(b);
    /* Semi-global: a = the sent text, b = what was decoded; junk BEFORE and
     * AFTER the text in b is free (the preamble settles the decoder), so
     * the score counts only errors inside the text. */
    int *row = calloc((size_t)lb + 1, sizeof(int));
    for (int i = 1; i <= la; i++) {
        int prev = row[0]; row[0] = i;
        for (int j = 1; j <= lb; j++) {
            int t = row[j];
            int c = prev + (a[i - 1] != b[j - 1]);
            if (row[j] + 1 < c) c = row[j] + 1;
            if (row[j - 1] + 1 < c) c = row[j - 1] + 1;
            row[j] = c; prev = t;
        }
    }
    int r = row[0];
    for (int j = 1; j <= lb; j++) if (row[j] < r) r = row[j];
    free(row); return r;
}

/* Decode txt (preceded by 2 s of quiet + a VVV to settle) and return the CER
 * of the part after the preamble. */
static double run(const char *txt, double wpm, double snr, double off, char *got, int got_sz)
{
    buf_t b = {0};
    g_phase = 0.0;
    const double amp = 1000.0;
    key(&b, 1.0, false, amp, off);
    gen_text(&b, "VVV ", wpm, amp, off);
    gen_text(&b, txt, wpm, amp, off);
    key(&b, 2.0, false, amp, off);
    add_noise(&b, amp, snr);
    cw_rx_t *d = malloc(sizeof(*d));
    cw_rx_init(d);
    char raw[4096];
    decode(&b, raw, sizeof(raw), d, false);
    free(d); free(b.re); free(b.im);
    snprintf(got, got_sz, "%s", raw);
    trim(got);
    return (double)lev(txt, got) / (double)strlen(txt);
}

int main(int argc, char **argv)
{
    bool sweep = argc > 1 && strcmp(argv[1], "--sweep") == 0;
    const char *qso = "CQ CQ DE KC9KKO KC9KKO K";
    char got[4096];

    /* 1. table facts */
    CHECK(cw_rx_lookup(".-") == 'A', "A");
    CHECK(cw_rx_lookup("--..") == 'Z', "Z");
    CHECK(cw_rx_lookup("-----") == '0', "0");
    CHECK(cw_rx_lookup("-...-") == '=', "BT");
    CHECK(cw_rx_lookup("......-") == 0, "unknown code");
    for (char c = 'A'; c <= 'Z'; c++) CHECK(cw_rx_lookup(gen_code(c)) == c, "letter %c", c);
    for (char c = '0'; c <= '9'; c++) CHECK(cw_rx_lookup(gen_code(c)) == c, "digit %c", c);

    /* 2. clean signal, 5..50 WPM: exact */
    const double speeds[] = { 5, 8, 12, 15, 20, 25, 30, 35, 40, 50 };
    for (size_t i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
        double cer = run(qso, speeds[i], 99, 0, got, sizeof(got));
        printf("clean %2.0f WPM: \"%s\" CER %.2f\n", speeds[i], got, cer);
        CHECK(cer == 0.0, "clean %.0f WPM decoded \"%s\"", speeds[i], got);
    }

    /* 3. tone off centre - AFC range. Since 2026-11-21 the AFC moves only on
     * Morse-like keying, 10 Hz a mark at most (it walked to -70 Hz on noise
     * on air), so 60 Hz off costs the first character while it pulls in;
     * 30 Hz off must still be exact. */
    for (double off = -60; off <= 60; off += 30) {
        double cer = run(qso, 20, 99, off, got, sizeof(got));
        printf("offset %+3.0f Hz: \"%s\"\n", off, got);
        double lim = (off > 45 || off < -45) ? 0.05 : 0.0;
        CHECK(cer <= lim, "offset %.0f Hz decoded \"%s\"", off, got);
    }

    /* 3b. the AFC must not walk on noise: 60 s of noise first (squelch
     * measure near its gate), then a station ON the dial at -4 dB. On air the
     * AFC sat at -70 Hz with the station on the dial line. */
    {
        buf_t b = {0}; g_phase = 0;
        key(&b, 60.0, false, 1000, 0);
        gen_text(&b, "VVV CQ CQ DE KC9KKO KC9KKO K", 20, 1000, 0);
        key(&b, 2.0, false, 1000, 0);
        add_noise(&b, 1000, -4);
        cw_rx_t d; cw_rx_init(&d);
        char raw[2048]; decode(&b, raw, sizeof(raw), &d, false); trim(raw);
        printf("noise then signal: AFC %+.1f Hz, \"%s\"\n", d.afc_hz, raw);
        CHECK(fabsf(d.afc_hz) < 15.0f, "AFC walked to %+.1f Hz", d.afc_hz);
        CHECK(strstr(raw, "CQ DE KC9KKO KC9KKO K") != NULL, "copy after noise \"%s\"", raw);
        free(b.re); free(b.im);
    }

    /* 3c. the trap seen on air (2026-11-21): "Copying ~71 wpm, +60 Hz" on a
     * slow station, nothing printed. Start the decoder IN that state - dit at
     * its 20 ms floor, AFC +60 Hz, squelch open - give it 20 s of noise, then
     * a 12 WPM station on the dial at -4 dB. It must climb out by itself and
     * copy the station. */
    {
        buf_t b = {0}; g_phase = 0;
        key(&b, 20.0, false, 1000, 0);
        gen_text(&b, "VVV VVV CQ CQ DE KC9KKO KC9KKO K", 12, 1000, 0);
        key(&b, 2.0, false, 1000, 0);
        add_noise(&b, 1000, -4);
        cw_rx_t d; cw_rx_init(&d);
        d.dit = 20.0f; d.dah = 40.0f; d.open = true; d.primed = false;
        d.afc_hz = 60.0f;                       /* set_afc() is internal: the */
        d.step_re = cosf(-2.0f * (float)M_PI * 60.0f / CW_RX_FS_IN);   /* mixer */
        d.step_im = sinf(-2.0f * (float)M_PI * 60.0f / CW_RX_FS_IN);   /* too  */
        char raw[2048]; decode(&b, raw, sizeof(raw), &d, false); trim(raw);
        printf("out of the trap: %d wpm, AFC %+.1f Hz, \"%s\"\n", cw_rx_wpm(&d), d.afc_hz, raw);
        CHECK(cw_rx_wpm(&d) >= 9 && cw_rx_wpm(&d) <= 15, "speed stuck at %d wpm", cw_rx_wpm(&d));
        CHECK(fabsf(d.afc_hz) < 15.0f, "AFC stuck at %+.1f Hz", d.afc_hz);
        CHECK(strstr(raw, "CQ DE KC9KKO KC9KKO K") != NULL, "copy out of the trap \"%s\"", raw);
        free(b.re); free(b.im);
    }

    /* 4. speed change mid-stream, 15 -> 30 and 30 -> 12 */
    {
        buf_t b = {0}; g_phase = 0;
        key(&b, 1.0, false, 1000, 0);
        gen_text(&b, "VVV TEST DE KC9KKO ", 15, 1000, 0);
        gen_text(&b, "VVV QRQ QRQ QRQ TEST DE KC9KKO ", 30, 1000, 0);
        gen_text(&b, "VVV QRS QRS QRS TEST DE KC9KKO K", 12, 1000, 0);
        key(&b, 2.0, false, 1000, 0);
        cw_rx_t d; cw_rx_init(&d);
        char raw[4096]; decode(&b, raw, sizeof(raw), &d, false);
        trim(raw);
        printf("speed change: \"%s\"\n", raw);
        CHECK(strstr(raw, "QRQ TEST DE KC9KKO") != NULL, "after 15->30");
        CHECK(strstr(raw, "QRS TEST DE KC9KKO K") != NULL, "after 30->12");
        free(b.re); free(b.im);
    }

    /* 5. noise: 20 WPM at SNR (2500 Hz). Pass marks are measured, with margin. */
    {
        const char *para = "CQ CQ DE KC9KKO KC9KKO K NAME IS JIM QTH IS CHICAGO RST 599 "
                           "TNX FER CALL 73 ES GUD DX SK";
        /* Marks set from the 2026-11-21 measurement (CER 0.000 / 0.057 /
         * 0.466) with margin; -8 dB is reported, not passed - it is past
         * where this decoder copies. */
        const struct { double snr, max_cer; } pts[] = { { -4, 0.03 }, { -6, 0.10 }, { -8, 9.0 } };
        for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
            snr_reset();
            double cer = run(para, 20, pts[i].snr, 0, got, sizeof(got));
            printf("SNR %+3.0f dB, 20 WPM: CER %.3f measure %.1f dB \"%s\"\n", pts[i].snr, cer, g_snr_sum / (g_snr_n ? g_snr_n : 1), got);
            CHECK(cer <= pts[i].max_cer, "SNR %.0f CER %.3f > %.2f", pts[i].snr, cer, pts[i].max_cer);
        }
        if (sweep) {
            const double w[] = { 12, 20, 30 };
            for (int wi = 0; wi < 3; wi++)
                for (double snr = 0; snr >= -16; snr -= 2) {
                    snr_reset();
                    double c = run(para, w[wi], snr, 0, got, sizeof(got));
                    printf("sweep %2.0f WPM SNR %+3.0f: CER %.3f measure %.1f dB\n", w[wi], snr, c, g_snr_sum / (g_snr_n ? g_snr_n : 1));
                }
        }
    }

    /* 6. no signal at all: 600 s of noise through the screen's squelch */
    {
        buf_t b = {0}; g_phase = 0;
        key(&b, 600.0, false, 1000, 0);
        add_noise(&b, 1000, 0);
        cw_rx_t d; cw_rx_init(&d);
        snr_reset();
        char raw[8192];
        int n = decode(&b, raw, sizeof(raw), &d, true);
        int vis = 0; for (int i = 0; i < n; i++) if (raw[i] != ' ') vis++;
        printf("noise only, 600 s: %d chars reach the screen, measure mean %.1f max %.1f dB \"%.60s\"\n", vis, g_snr_sum / (g_snr_n ? g_snr_n : 1), g_snr_max, raw);
        CHECK(vis <= 20, "noise printed %d characters", vis);   /* measured 11 */
        free(b.re); free(b.im);
    }

    /* 7b. after our own transmission: cw_rx.c does not feed the TX time and
     * calls cw_rx_resync(). The reply must print from its first word - the
     * callsign - not wait for the squelch to climb again. -4 dB, 20 WPM. */
    {
        cw_rx_t d; cw_rx_init(&d);
        buf_t a = {0}; g_phase = 0;
        key(&a, 1.0, false, 1000, 0);
        gen_text(&a, "VVV CQ CQ DE W1AW K ", 20, 1000, 0);
        add_noise(&a, 1000, -4);
        char raw[1024]; decode(&a, raw, sizeof(raw), &d, false);
        cw_rx_resync(&d);                       /* we transmitted here */
        buf_t b = {0};
        key(&b, 0.4, false, 1000, 0);           /* = cw_rx.c TX_HOLDOFF_US */
        gen_text(&b, "KC9KKO DE W1AW UR 579 K", 20, 1000, 0);
        key(&b, 2.0, false, 1000, 0);
        add_noise(&b, 1000, -4);
        decode(&b, raw, sizeof(raw), &d, false); trim(raw);
        printf("reply after TX: \"%s\"\n", raw);
        CHECK(strncmp(raw, "KC9KKO DE W1AW", 14) == 0, "reply after TX began \"%s\"", raw);
        free(a.re); free(a.im); free(b.re); free(b.im);
    }

    /* 7. a carrier (Tune) is not Morse */
    {
        buf_t b = {0}; g_phase = 0;
        key(&b, 1.0, false, 1000, 0);
        key(&b, 10.0, true, 1000, 0);
        key(&b, 2.0, false, 1000, 0);
        cw_rx_t d; cw_rx_init(&d);
        char raw[256]; decode(&b, raw, sizeof(raw), &d, false); trim(raw);
        printf("10 s carrier: \"%s\"\n", raw);
        CHECK(raw[0] == '\0', "carrier decoded as \"%s\"", raw);
        free(b.re); free(b.im);
    }

    printf(g_fail ? "\n%d FAILED\n" : "\nALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
