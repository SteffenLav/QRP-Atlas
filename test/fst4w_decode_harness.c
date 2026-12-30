/* Host test for the FST4W-120 decoder.
 *
 * Build and run (from the repo root):
 *   gcc -O2 -I main -I components/ft8_lib -o fst4w_decode_harness test/fst4w_decode_harness.c main/fst4w_decode.c main/wspr_decode.c main/wspr_proto.c main/wspr_fano.c main/wspr_subtract.c components/ft8_lib/fft/kiss_fft.c components/ft8_lib/fft/kiss_fftr.c -lm && ./fst4w_decode_harness
 *
 * No argument: the self-test. The transmit side here is written from the
 * published format (encoder and tones), not taken from the decoder's tables of
 * tones, and the message bits are ones that WSJT-X's fst4sim printed.
 * With WAV files as arguments: decode each one and print what it holds, for
 * comparison with `jt9 -W -p 120`. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wspr_decode.h"
#include "fst4w_tables.h"

#define N (120 * 12000)
static int16_t pcm[N];
static float sig[N];
static uint32_t seed = 12345;
static double rnd(void)
{
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return (seed + 0.5) / 4294967296.0;
}
static double gauss(void) { return sqrt(-2 * log(rnd())) * cos(2 * M_PI * rnd()); }

static int run(fst4w_result_t *r, int max, fst4w_stats_t *st)
{
    wspr_decode_capture_changed();
    return wspr_decode_fst4w(pcm, N, 1400.0, 1600.0, NULL, r, max, st);
}

static int wav(const char *name)
{
    FILE *f = fopen(name, "rb");
    if (!f) { printf("%s: cannot open\n", name); return 1; }
    memset(pcm, 0, sizeof pcm);
    fseek(f, 44, SEEK_SET);
    size_t got = fread(pcm, 2, N, f);
    fclose(f);
    (void)got;
    fst4w_result_t r[20];
    fst4w_stats_t st;
    clock_t t = clock();
    int k = run(r, 20, &st);
    printf("%s: %d  (cand %d sync %d tried %d, %.2f s)\n", name, k, st.candidates,
           st.synced, st.tried, (double)(clock() - t) / CLOCKS_PER_SEC);
    for (int i = 0; i < k; i++)
        printf("  %4d %5.1f %7.1f  %s %s %d  nh %d\n", r[i].snr_db, r[i].dt_s, r[i].freq_hz,
               r[i].call, r[i].grid, r[i].power_dbm, r[i].hard_errors);
    return 0;
}

static uint32_t crc(const uint8_t *b)
{
    uint32_t r = 0;
    for (int i = 0; i < 74; i++) {
        r = r << 1 | (i < 50 ? b[i] : 0);
        if (r & 0x1000000) r ^= 0x100065b;
    }
    return r;
}

static void tones_of(const char *bits50, uint8_t tone[160])
{
    static const int s1[8] = {0, 1, 3, 2, 1, 0, 2, 3}, s2[8] = {2, 3, 1, 0, 3, 2, 0, 1};
    uint8_t cw[240];
    for (int i = 0; i < 50; i++) cw[i] = (uint8_t)(bits50[i] - '0');
    const uint32_t c = crc(cw);
    for (int i = 0; i < 24; i++) cw[50 + i] = c >> (23 - i) & 1;
    for (int i = 0; i < 166; i++) {
        int p = 0;
        for (int j = 0; j < 74; j++) p ^= cw[j] & (FST4W_GEN[i][j >> 5] >> (j & 31) & 1);
        cw[74 + i] = (uint8_t)p;
    }
    int b = 0;
    for (int k = 0; k < 160; k++) {
        const int blk = k / 38, at = k % 38;
        if (at < 8) { tone[k] = (blk % 2 ? s2 : s1)[at]; continue; }
        const int d = cw[b] * 2 + cw[b + 1];
        b += 2;
        tone[k] = d == 0 ? 0 : d == 1 ? 1 : d == 3 ? 2 : 3;
    }
}

/* 160 tones -> audio added to sig[] */
static void send_tones(const uint8_t *tone, double f, double dt, double amp)
{
    double ph = 0;
    for (long i = 0; i < 160L * 8200; i++) {
        const long at = i + lrint((1.0 + dt) * 12000);
        if (at >= 0 && at < N) sig[at] += (float)(amp * sin(ph));
        ph += 2 * M_PI * (f + tone[i / 8200] * 12000.0 / 8200.0) / 12000.0;
    }
}

static void send(const char *bits50, double f, double dt, double amp)
{
    uint8_t tone[160];
    tones_of(bits50, tone);
    send_tones(tone, f, dt, amp);
}

static int fails;
static void ok(const char *what, int cond)
{
    printf("%-58s %s\n", what, cond ? "PASS" : "*** FAIL ***");
    if (!cond) fails++;
}

static void mixdown(double noise)
{
    for (int i = 0; i < N; i++) {
        double v = sig[i] + noise * gauss();
        pcm[i] = (int16_t)lrint(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    memset(sig, 0, sizeof sig);
}
/* `-write file.wav CALL GRID DBM`: what the transmitter would send, tones
 * changed without a glide as the radio does it, to feed jt9 -W -p 120. */
static int write_wav(const char *name, const char *call, const char *grid, int dbm, double amp)
{
    uint8_t tone[160];
    if (!fst4w_encode(call, grid, dbm, tone)) { printf("%s: refused\n", call); return 1; }
    send_tones(tone, 1500.0, 0.0, amp);
    mixdown(1000);
    FILE *f = fopen(name, "wb");
    if (!f) return 1;
    const uint32_t d = sizeof pcm, h[11] = {0x46464952, 36 + d, 0x45564157, 0x20746d66, 16,
        0x00010001, 12000, 24000, 0x00100002, 0x61746164, d};
    fwrite(h, 4, 11, f);
    fwrite(pcm, 2, N, f);
    return fclose(f) != 0;
}

/* amplitude of a tone at `snr` dB in 2500 Hz against noise of rms 1000 */
static double amp_of(double snr)
{
    return 1000.0 * sqrt(2.0 * pow(10, snr / 10) * 2500.0 / 6000.0);
}

static const struct { const char *text, *bits; } VEC[] = {      /* from fst4sim */
    {"K1ABC FN42 37",      "00001001101111011110001101010101000011001100101100"},
    {"OZ0RF JO65 13",      "10110101011111011011100111101000101000000010010000"},
    {"<...> FK52UD",       "01010110101110001000100010111111101111011111011010"},
    {"PJ4/K1ABC 37",       "00001001101111011110001101011000000101000000010111"},
    {"<PJ4/K1ABC> FK52UD", "01010110101110001000100010111111101111011111011010"},
    {"K1ABC/P 37",         "00001001101111011110001101011011011001011001010111"},
};

int main(int argc, char **argv)
{
    if (!wspr_decode_scratch_init(N)) { printf("no memory\n"); return 1; }
    if (argc == 6 && !strcmp(argv[1], "-write"))
        return write_wav(argv[2], argv[3], argv[4], atoi(argv[5]), amp_of(-20));
    if (argc > 1) {
        int e = 0;
        for (int i = 1; i < argc; i++) e |= wav(argv[i]);
        return e;
    }
    fst4w_result_t r[20];
    fst4w_stats_t st;
    char t[1024], what[128];

    ok("scratch fits the stage-2 block of the WSPR arena",
       fst4w_scratch_bytes() <= 2 * (size_t)(N / 32) * sizeof(float));

    const int nv = (int)(sizeof VEC / sizeof VEC[0]);
    for (int v = 0; v < nv; v++) {                /* each message form, clean */
        send(VEC[v].bits, 1500.0, 0.0, amp_of(-15));
        mixdown(1000);
        const int k = run(r, 20, &st);
        if (k == 1 && r[0].grid[0] && r[0].power_dbm >= 0 && strchr(VEC[v].text, '<') == NULL)
            snprintf(t, sizeof t, "%s %s %d", r[0].call, r[0].grid, r[0].power_dbm);
        else if (k == 1 && !r[0].grid[0]) snprintf(t, sizeof t, "%s %d", r[0].call, r[0].power_dbm);
        else if (k == 1) snprintf(t, sizeof t, r[0].call[0] == '<' ? "%s %s" : "<%s> %s", r[0].call, r[0].grid);
        else snprintf(t, sizeof t, "%d results", k);
        snprintf(what, sizeof what, "%s", VEC[v].text);
        ok(what, strcmp(t, VEC[v].text) == 0);
        if (strcmp(t, VEC[v].text)) printf("    got: %s\n", t);
    }

    /* The transmit side of the firmware. */
    {
        static const char REF[] =                 /* printed by fst4sim */
            "0132102300313221230211110020203201302123103201112313232323030132223312132210013210230003121120"
            "221323203311231211022310320110330000022101001223313221230101321023";
        static const struct { const char *call, *grid; int dbm, vec; } TX[] = {
            {"K1ABC", "FN42", 37, 0}, {"oz0rf", "jo65AB", 13, 1},
            {"PJ4/K1ABC", "", 37, 3}, {"K1ABC/P", "FN42", 37, 5},
        };
        uint8_t a[160], b[160];
        int same = fst4w_encode("K1ABC", "FN42", 37, a);
        for (int i = 0; i < 160; i++) same &= a[i] == REF[i] - '0';
        ok("encoder: the tones of fst4sim", same && strlen(REF) == 160);
        for (int i = 0; i < 4; i++) {
            tones_of(VEC[TX[i].vec].bits, b);
            snprintf(what, sizeof what, "encoder: %s", VEC[TX[i].vec].text);
            ok(what, fst4w_encode(TX[i].call, TX[i].grid, TX[i].dbm, a) && !memcmp(a, b, 160));
        }
        static const char *const CALLS[] = {"OZ1LAV", "N4OPI", "W1A", "9A1AA", "E73ABC", "3DA0XYZ",
            "3XA1BC", "K1ABC/QR7", "K1ABC/25", "HB9/OZ1LAV", "Z/K1ABC", "4X1AB", "3D2AG"};
        int good = 0;
        for (size_t i = 0; i < sizeof CALLS / sizeof CALLS[0]; i++) {
            fst4w_reset();
            if (!fst4w_encode(CALLS[i], "AR09", 60, a)) { printf("    refused %s\n", CALLS[i]); continue; }
            send_tones(a, 1500.0, 0.0, amp_of(-10));
            mixdown(1000);
            const int k = run(r, 20, &st);
            if (k == 1 && !strcmp(r[0].call, CALLS[i]) && r[0].power_dbm == 60 &&
                !strcmp(r[0].grid, strchr(CALLS[i], '/') ? "" : "AR09")) good++;
            else printf("    %s: %d results, %s %s %d\n", CALLS[i], k, k > 0 ? r[0].call : "",
                        k > 0 ? r[0].grid : "", k > 0 ? r[0].power_dbm : 0);
        }
        ok("encoder: 13 other calls read back", good == 13);
        static const char *const BAD[] = {"", "A", "ABC", "123", "11AAA", "K1ABCD", "OZ11LAV", "K1ABC/QRP",
            "K1ABC/", "/K1ABC", "ABCD/K1ABC", "K1ABC/P/M", "K1", "Q1ABC", "K1A-C", "LONGCALL1234"};
        int taken = 0;
        for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++)
            if (fst4w_encode(BAD[i], "FN42", 37, a)) { taken++; printf("    took %s\n", BAD[i]); }
        ok("encoder: 16 impossible calls refused", taken == 0);
        ok("encoder: bad grids refused", !fst4w_encode("K1ABC", "FN4", 37, a) &&
           !fst4w_encode("K1ABC", "SN42", 37, a) && !fst4w_encode("K1ABC", "FNA2", 37, a) &&
           !fst4w_encode("K1ABC", NULL, 37, a));
    }

    fst4w_reset();
    send(VEC[0].bits, 1431.7, -0.6, amp_of(-20));
    send(VEC[1].bits, 1552.3, 1.1, amp_of(-10));
    mixdown(1000);
    int k = run(r, 20, &st);
    ok("two stations in one slot", k == 2);
    for (int i = 0; i < k; i++) {
        const int weak = fabs(r[i].freq_hz - 1431.7) < 5;
        printf("    %s %.2f Hz dt %.2f %d dB\n", r[i].call, r[i].freq_hz, r[i].dt_s, r[i].snr_db);
        ok("  frequency", fabs(r[i].freq_hz - (weak ? 1431.7 : 1552.3)) < 0.3);
        ok("  start time", fabs(r[i].dt_s - (weak ? -0.6 : 1.1)) < 0.06);
        ok("  SNR", abs(r[i].snr_db - (weak ? -20 : -10)) <= 2);
    }

    fst4w_reset();
    int hits = 0, wrong = 0;
    for (int i = 0; i < 10; i++) {
        send(VEC[0].bits, 1500.0 + i, 0.0, amp_of(-29));
        mixdown(1000);
        k = run(r, 20, &st);
        for (int j = 0; j < k; j++) {
            snprintf(t, sizeof t, "%s %s %d", r[j].call, r[j].grid, r[j].power_dbm);
            if (!strcmp(t, VEC[0].text)) hits++; else wrong++;
        }
    }
    printf("    -29 dB: %d of 10, wrong %d\n", hits, wrong);
    ok("-29 dB: 9 or more of 10", hits >= 9);
    fst4w_reset();
    for (int i = 0; i < 10; i++) { mixdown(1000); wrong += run(r, 20, &st) > 0; }
    ok("nothing found in 10 slots of noise", wrong == 0);

    printf(fails ? "%d FAIL\n" : "ALL PASS\n", fails);
    return fails != 0;
}
