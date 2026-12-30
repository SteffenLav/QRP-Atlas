/* FST4W-120 receive decoder. See fst4w_decode.h. Each function names the
 * WSJT-X routine it follows; differences are written where they are. */
#include "fst4w_decode.h"
#include "fst4w_tables.h"
#include "fft/kiss_fft.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---- the signal: 160 symbols, 4 tones, 8200 samples at 12 kHz ----------- */
#define NN        160
#define BAUD      (12000.0 / 8200.0)              /* 1.4634 Hz, tone spacing too */
#define DECIM     25                              /* 1500 -> 60 Hz */
#define FS2       (FST4W_RATE_HZ / DECIM)
#define NSS       41                              /* samples per symbol, exact */
#define NC        7200                            /* 120 s at FS2 */
#define NOMINAL   60                              /* signal starts at second 1 */
#define NCODE     240
#define NMSG      74
#define NCHK      166
#define NW        8                               /* 32-bit words per codeword */

static const uint8_t SYNC1[8] = {0, 1, 3, 2, 1, 0, 2, 3};
static const uint8_t SYNC2[8] = {2, 3, 1, 0, 3, 2, 0, 1};

/* ---- decimation filter -------------------------------------------------- */
#define TAPS      97
#define TAP_MID   48

/* ---- candidate spectrum ------------------------------------------------- */
#define SPEC_N    4096                            /* 0.366 Hz bins */
#define SPEC_HOP  2048
#define SPEC_KEEP 640                             /* +/-234 Hz of the centre */
#define NBASE     (SPEC_KEEP / 2)                 /* steps of baud/2 */
#define MAXCAND   100
#define MINSYNC   1.20f

typedef struct { float r, i; } cpx;

typedef struct {
    float fc;           /* centre frequency, Hz */
    float base;         /* noise level in s2 units */
    int   start;        /* first sample of the frame at FS2 */
    int   dead;
} cand_t;

typedef struct {
    uint32_t w[NW];
} cw_t;

typedef struct {
    union {
        struct {                                  /* find the candidates */
            uint8_t cfg[(SPEC_N * 2 + 512) * sizeof(float)];
            kiss_fft_cpx in[SPEC_N], out[SPEC_N];
            float win[SPEC_N];
        } sp;
        struct {                                  /* decode one candidate */
            cpx  c[NC];
            cpx  cs[NN][4];
            float s4[NN][4];
            float bm[4][2 * NN];
            float llrs[4][NCODE];
            cpx  c1[8][4], c2[4][16], c4[2][256];
            float mhi[256], mlo[256];
            /* LDPC */
            float zn[NCODE], zsum[NCODE], zsave[2][NCODE];
            float tov[NCODE][3], toc[NCHK][5], th[NCHK][5];
            /* ordered statistics */
            cw_t  gen[2][NMSG];                   /* Keff 66, Keff 50 */
            cw_t  row[NMSG], prow[NMSG];
            uint32_t psyn[NMSG];
            float ar[NCODE];
            int16_t idx[NCODE], idx2[NCODE], ord[NCODE], pos[NCODE];
        } de;
    } u;
    float  s[NBASE], s2[NBASE], sb[NBASE];
    float  pw[SPEC_KEEP];
    cand_t cand[MAXCAND];
    cpx    tone[4][NSS];                          /* conj of the ideal tones */
    cpx    sync[2][8 * NSS];                      /* the two sync words */
    float  lpf[TAPS];
} work_t;

size_t fst4w_scratch_bytes(void) { return sizeof(work_t); }

/* ---- stations heard ------------------------------------------------------
 * WSJT-X keeps the same two lists: fst4w_calls.txt (call + grid of plain
 * messages, the only ones accepted without a CRC) and the hash table. Here in
 * memory only. */
#define HEARD_MAX 100
typedef struct { char call[12], grid[7]; uint32_t n22; int power_dbm; } heard_t;
static EXT_RAM_BSS_ATTR heard_t s_heard[HEARD_MAX];
static int s_nheard, s_heard_at;

void fst4w_reset(void) { s_nheard = s_heard_at = 0; }

/* packjt77 ihashcall(c0, 22) */
static uint32_t hash22(const char *call)
{
    static const char a[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
    uint64_t n8 = 0;
    int ended = 0;
    for (int i = 0; i < 11; i++) {
        if (!call[i]) ended = 1;
        const char *p = ended ? a : strchr(a, call[i]);
        n8 = 38 * n8 + (uint64_t)(p ? p - a : 0);
    }
    return (uint32_t)((47055833459ull * n8) >> 42);
}

static void heard_add(const char *call, const char *grid, int power_dbm)
{
    const uint32_t h = hash22(call);
    for (int i = 0; i < s_nheard; i++)
        if (!strcmp(s_heard[i].call, call)) {
            if (grid[0]) snprintf(s_heard[i].grid, sizeof s_heard[i].grid, "%s", grid);
            s_heard[i].power_dbm = power_dbm;
            return;
        }
    heard_t *e = &s_heard[s_heard_at];
    s_heard_at = (s_heard_at + 1) % HEARD_MAX;
    if (s_nheard < HEARD_MAX) s_nheard++;
    snprintf(e->call, sizeof e->call, "%s", call);
    snprintf(e->grid, sizeof e->grid, "%s", grid);
    e->n22 = h;
    e->power_dbm = power_dbm;
}

/* ---- message: packjt77 unpack77, i3=0 n3=6 ------------------------------ */
static inline int bit(const uint32_t *w, int i) { return (int)(w[i >> 5] >> (i & 31)) & 1; }

static uint32_t field(const cw_t *m, int at, int len)
{
    uint32_t v = 0;
    for (int i = 0; i < len; i++) v = v << 1 | (uint32_t)bit(m->w, at + i);
    return v;
}

/* callok(): call area digit second or third, a letter before it, letters after */
static int call_ok(const char *c)
{
    const int n = (int)strlen(c);
    if (n < 3 || c[0] == 'Q' || strchr(c, ' ')) return 0;
    int d = n - 1;
    while (d >= 0 && !isdigit((unsigned char)c[d])) d--;
    if (d != 1 && d != 2) return 0;
    int letters = 0;
    for (int i = 0; i < d; i++) letters += isalpha((unsigned char)c[i]) != 0;
    return letters > 0;
}

/* unpack28(), standard calls only: a token (CQ) or a hash is no beacon */
static int unpack_call(uint32_t n28, char out[8])
{
    static const char a1[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const char a4[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if (n28 < 2063592u + 4194304u) return 0;
    uint32_t n = n28 - 2063592u - 4194304u;
    char c[7];
    c[5] = a4[n % 27]; n /= 27;
    c[4] = a4[n % 27]; n /= 27;
    c[3] = a4[n % 27]; n /= 27;
    c[2] = (char)('0' + n % 10); n /= 10;
    c[1] = a1[1 + n % 36]; n /= 36;
    if (n > 36) return 0;
    c[0] = a1[n];
    c[6] = 0;
    for (int i = 5; i > 0 && c[i] == ' '; i--) c[i] = 0;
    const char *p = c[0] == ' ' ? c + 1 : c;
    /* Q + letter is how Guinea (3X) is sent, not a Q call: check the rest */
    if (p[0] == 'Q' && isalpha((unsigned char)p[1])) {
        char g[8] = "X";
        strcpy(g + 1, p + 1);
        if (!call_ok(g)) return 0;
    } else if (!call_ok(p)) return 0;
    if (!strncmp(p, "3D0", 3) && p[3]) snprintf(out, 8, "3DA0%s", p + 3);
    else if (p[0] == 'Q')              snprintf(out, 8, "3X%s", p + 1);
    else                               snprintf(out, 8, "%s", p);
    return 1;
}

static int power_of(uint32_t n5, int *dbm)
{
    *dbm = (int)lrintf((float)n5 * 10.0f / 3.0f);
    return *dbm <= 60;
}

static int unpack(const cw_t *m, fst4w_result_t *r)
{
    static const char a2[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    char base[8];
    r->call[0] = r->grid[0] = 0;
    if (bit(m->w, 49)) {                          /* type 2: prefix or suffix */
        if (!power_of(field(m, 44, 5), &r->power_dbm)) return 0;
        if (!unpack_call(field(m, 0, 28), base)) return 0;
        uint32_t x = field(m, 28, 16);
        char fx[4] = {0};
        if (x < 46656) {                          /* 36^3 */
            char t[4] = {a2[x / 1296], a2[x / 36 % 36], a2[x % 36], 0};
            const char *p = t;
            /* Their loop stops at the first zero quotient: no leading zeros. */
            while (p[0] == '0' && p[1]) p++;
            snprintf(r->call, sizeof r->call, "%s/%s", p, base);
        } else {
            x -= 46656;
            if (x <= 35)         { fx[0] = a2[x]; }
            else if (x <= 1295)  { fx[0] = a2[x / 36]; fx[1] = a2[x % 36]; }
            else if (x <= 12959) { fx[0] = a2[x / 360]; fx[1] = a2[x / 10 % 36]; fx[2] = a2[x % 10]; }
            else return 0;
            snprintf(r->call, sizeof r->call, "%s/%s", base, fx);
        }
        return 1;
    }
    if (!bit(m->w, 48)) {                         /* type 1: call grid4 power */
        if (!power_of(field(m, 43, 5), &r->power_dbm)) return 0;
        if (!unpack_call(field(m, 0, 28), base)) return 0;
        const uint32_t g = field(m, 28, 15);
        if (g >= 32400) return 0;
        snprintf(r->call, sizeof r->call, "%s", base);
        snprintf(r->grid, sizeof r->grid, "%c%c%c%c", (char)('A' + g / 1800),
                 (char)('A' + g / 100 % 18), (char)('0' + g / 10 % 10), (char)('0' + g % 10));
        return 1;
    }
    if (!bit(m->w, 47)) {                         /* type 3: <hash> grid6 */
        const uint32_t h = field(m, 0, 22);
        uint32_t g = field(m, 22, 25);
        if (g >= 18u * 18 * 100 * 625) return 0;
        const uint32_t sub = g % 625;
        g /= 625;
        snprintf(r->grid, sizeof r->grid, "%c%c%c%c", (char)('A' + g / 1800),
                 (char)('A' + g / 100 % 18), (char)('0' + g / 10 % 10), (char)('0' + g % 10));
        if (sub != 624) {
            r->grid[4] = (char)('A' + sub / 25);
            r->grid[5] = (char)('A' + sub % 25);
            r->grid[6] = 0;
        }
        /* Bits 1-22 hash, 23-47 grid: no power in this message. The station's
         * other message has it. */
        snprintf(r->call, sizeof r->call, "<...>");
        r->power_dbm = FST4W_POWER_UNKNOWN;
        for (int i = 0; i < s_nheard; i++)
            if (s_heard[i].n22 == h) {
                memcpy(r->call, s_heard[i].call, sizeof r->call);
                r->power_dbm = s_heard[i].power_dbm;
            }
        return 1;
    }
    return 0;
}

/* ---- the code ------------------------------------------------------------ */
static inline int parity(uint32_t v)
{
    v ^= v >> 16; v ^= v >> 8; v ^= v >> 4;
    return (0x6996 >> (v & 15)) & 1;
}
static inline int popc(uint32_t v)
{
    v -= (v >> 1) & 0x55555555u;
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (int)((((v + (v >> 4)) & 0x0f0f0f0fu) * 0x01010101u) >> 24);
}
static inline void setbit(uint32_t *w, int i) { w[i >> 5] |= 1u << (i & 31); }

/* get_crc24 (0x100065b): remainder of the 74 bits, 0 for a good message */
static uint32_t crc24(const cw_t *m)
{
    uint32_t r = 0;
    for (int i = 0; i < NMSG; i++) {
        r = r << 1 | (uint32_t)bit(m->w, i);
        if (r & 0x1000000u) r ^= 0x100065bu;
    }
    return r;
}

/* encode240_74: fill the parity bits 74..239 from the message bits */
static void encode(cw_t *c)
{
    c->w[2] &= 0x3ffu;
    for (int i = 3; i < NW; i++) c->w[i] = 0;
    const uint32_t a = c->w[0], b = c->w[1], d = c->w[2];
    for (int i = 0; i < NCHK; i++)
        if (parity((a & FST4W_GEN[i][0]) ^ (b & FST4W_GEN[i][1]) ^ (d & FST4W_GEN[i][2])))
            setbit(c->w, NMSG + i);
}

/* ---- transmit: the inverse of unpack(), then bits to tones ------------- */

static int an36(char c)                           /* 0-9A-Z, -1 = neither */
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

/* pack28 for a standard call: 1-2 characters with a letter in them, a digit,
 * up to 3 letters. Returns 0 when it is not one. */
static uint32_t pack_call(const char *call)
{
    char c[7] = "      ";
    size_t len = strlen(call);
    if (len < 3 || len > 7) return 0;
    if (!strncmp(call, "3DA0", 4) && len > 4) {   /* Eswatini: sent as 3D0xx */
        memcpy(c, "3D0", 3);
        memcpy(c + 3, call + 4, len - 4);
    } else if (!strncmp(call, "3X", 2) && call[2] >= 'A' && call[2] <= 'Z' && len <= 7) {
        c[0] = 'Q';                               /* Guinea: sent as Qxxx */
        memcpy(c + 1, call + 2, len - 2);
    } else {
        if (len > 6) return 0;
        const int at = call[2] >= '0' && call[2] <= '9' ? 0 : 1;
        if (len + (size_t)at > 6) return 0;
        if (call[0] == 'Q') return 0;             /* reads back as Guinea */
        memcpy(c + at, call, len);
    }
    const int c0 = c[0] == ' ' ? 0 : an36(c[0]) + 1, c1 = an36(c[1]);
    if ((c[0] != ' ' && !c0) || c1 < 0 || c[2] < '0' || c[2] > '9') return 0;
    if (c0 <= 10 && c1 < 10) return 0;            /* no letter before the digit */
    uint32_t n = (uint32_t)(c0 * 36 + c1) * 10 + (uint32_t)(c[2] - '0');
    int gap = 0;
    for (int i = 3; i < 6; i++) {
        if (c[i] == ' ') { gap = 1; n *= 27; continue; }
        if (gap || c[i] < 'A' || c[i] > 'Z') return 0;
        n = n * 27 + (uint32_t)(c[i] - 'A' + 1);
    }
    if (c[3] == ' ') return 0;
    return 2063592u + 4194304u + n;
}

/* The 16-bit prefix or suffix. Returns -1 when the format has no code for it. */
static int pack_affix(const char *a, int is_suffix)
{
    const size_t len = strlen(a);
    int v[3];
    if (len < 1 || len > 3) return -1;
    for (size_t i = 0; i < len; i++)
        if ((v[i] = an36(a[i])) < 0) return -1;
    if (!is_suffix) {
        if (a[0] == '0') return -1;               /* a leading zero is lost */
        int n = 0;
        for (size_t i = 0; i < len; i++) n = n * 36 + v[i];
        return n;
    }
    if (len == 1) return 46656 + v[0];
    if (len == 2) return v[0] ? 46656 + v[0] * 36 + v[1] : -1;
    if (v[2] > 9) return -1;
    const int n = v[0] * 360 + v[1] * 10 + v[2];
    return n >= 1296 ? 46656 + n : -1;            /* below: reads as 2 characters */
}

static void put(cw_t *m, int at, int len, uint32_t v)
{
    for (int i = 0; i < len; i++)
        if (v >> (len - 1 - i) & 1) setbit(m->w, at + i);
}

int fst4w_encode(const char *call, const char *grid, int power_dbm,
                 uint8_t tones[FST4W_NSYM])
{
    char c[12] = "", *slash;
    if (!call || !tones || strlen(call) >= sizeof c) return 0;
    for (int i = 0; call[i]; i++)
        c[i] = call[i] >= 'a' && call[i] <= 'z' ? (char)(call[i] - 32) : call[i];
    if (power_dbm < 0) power_dbm = 0;
    if (power_dbm > 60) power_dbm = 60;
    const uint32_t n5 = (uint32_t)lrintf((float)power_dbm * 0.3f);

    cw_t m = {0};
    if ((slash = strchr(c, '/')) != NULL) {       /* type 2: call + affix, power */
        *slash = 0;
        const char *right = slash + 1;
        uint32_t n28 = pack_call(c);
        int affix = n28 && strlen(right) <= 3 ? pack_affix(right, 1) : -1;
        if (affix < 0) {
            n28 = pack_call(right);
            affix = n28 ? pack_affix(c, 0) : -1;
        }
        if (affix < 0) return 0;
        put(&m, 0, 28, n28);
        put(&m, 28, 16, (uint32_t)affix);
        put(&m, 44, 5, n5);
        setbit(m.w, 49);
    } else {                                      /* type 1: call, grid, power */
        const uint32_t n28 = pack_call(c);
        if (!n28 || !grid || strlen(grid) < 4) return 0;
        const int a = (grid[0] & ~32) - 'A', b = (grid[1] & ~32) - 'A';
        if (a < 0 || a > 17 || b < 0 || b > 17 || grid[2] < '0' || grid[2] > '9' ||
            grid[3] < '0' || grid[3] > '9')
            return 0;
        put(&m, 0, 28, n28);
        put(&m, 28, 15, (uint32_t)(((a * 18 + b) * 10 + grid[2] - '0') * 10 + grid[3] - '0'));
        put(&m, 43, 5, n5);
    }
    const uint32_t crc = crc24(&m);               /* bits 50..73 still zero */
    put(&m, 50, 24, crc);
    encode(&m);
    for (int k = 0, b = 0; k < FST4W_NSYM; k++) {
        const int blk = k / 38, at = k % 38;
        if (at < 8) { tones[k] = (blk & 1 ? SYNC2 : SYNC1)[at]; continue; }
        static const uint8_t GRAY[4] = {0, 1, 3, 2};
        tones[k] = GRAY[bit(m.w, b) * 2 + bit(m.w, b + 1)];
        b += 2;
    }
    return 1;
}

/* The generator of the LDPC code cascaded with the last 74-k CRC bits
 * (fastosd240_74, first part). */
static void build_gen(cw_t *gen, int k)
{
    for (int i = 0; i < k; i++) {
        cw_t *c = &gen[i];
        memset(c, 0, sizeof *c);
        setbit(c->w, i);
        if (i < 50) {
            const uint32_t crc = crc24(c);        /* bits 50..73, MSB first */
            for (int q = k; q < NMSG; q++)
                if (crc >> (NMSG - 1 - q) & 1) setbit(c->w, q);
        }
        encode(c);
    }
}

static void sift(const float *key, int16_t *ix, int r, int n)
{
    for (int c; (c = 2 * r + 1) < n; r = c) {
        if (c + 1 < n && key[ix[c + 1]] < key[ix[c]]) c++;
        if (key[ix[c]] >= key[ix[r]]) return;
        const int16_t t = ix[r]; ix[r] = ix[c]; ix[c] = t;
    }
}
static void sort_desc(const float *key, int16_t *ix, int n)   /* heap sort */
{
    for (int i = 0; i < n; i++) ix[i] = (int16_t)i;
    for (int i = n / 2 - 1; i >= 0; i--) sift(key, ix, i, n);
    for (int m = n - 1; m > 0; m--) {
        const int16_t t = ix[0]; ix[0] = ix[m]; ix[m] = t;
        sift(key, ix, 0, m);
    }
}

static inline float weigh(const cw_t *x, const float *ar, int *nhard)
{
    float d = 0;
    int nh = 0;
    for (int w = 0; w < NW; w++)
        for (uint32_t v = x->w[w]; v; v &= v - 1, nh++)
            d += ar[w * 32 + popc((v & (0u - v)) - 1u)];
    *nhard = nh;
    return d;
}

/* fastosd240_74. Returns nhardmin: > 0 with cw set when the CRC is good. */
static int osd(work_t *W, const float *llr, const cw_t *gen, int k, int ndeep, cw_t *cw)
{
    const int nord = ndeep;                       /* only 3 and 4 are used */
    const float xlambda = ndeep == 3 ? 4.0f : 3.4f;
    const int nsyndmax = ndeep == 3 ? 11 : 12;
    int16_t *idx = W->u.de.idx, *idx2 = W->u.de.idx2, *ord = W->u.de.ord, *pos = W->u.de.pos;
    float *ar = W->u.de.ar;
    cw_t *row = W->u.de.row, *prow = W->u.de.prow;
    uint32_t *ps = W->u.de.psyn;

    for (int i = 0; i < NCODE; i++) ar[i] = fabsf(llr[i]);
    sort_desc(ar, ord, NCODE);

    int nhardmin = -1;
    for (int basis = 0; basis < 2; basis++) {
        memcpy(idx, ord, NCODE * sizeof *idx);
        if (basis)                                /* the next 20 for the last 20 */
            for (int i = k - 20; i < k; i++) {
                int16_t t = idx[i]; idx[i] = idx[i + 20]; idx[i + 20] = t;
            }
        memset(row, 0, (size_t)k * sizeof *row);
        for (int r = 0; r < k; r++)
            for (int p = 0; p < NCODE; p++)
                if (bit(gen[r].w, idx[p])) setbit(row[r].w, p);

        /* Reduce; a column with no pivot goes behind the k basis columns. */
        int col = 0, nskip = 0;
        for (int id = 0; id < k; id++) {
            for (;;) {
                int j = id;
                while (j < k && !bit(row[j].w, col)) j++;
                if (j < k) {
                    if (j != id) { cw_t t = row[id]; row[id] = row[j]; row[j] = t; }
                    break;
                }
                idx2[k + nskip++] = (int16_t)col++;
            }
            idx2[id] = (int16_t)col;
            for (int j = 0; j < k; j++)
                if (j != id && bit(row[j].w, col))
                    for (int w = 0; w < NW; w++) row[j].w[w] ^= row[id].w[w];
            col++;
        }
        for (int i = k + nskip; i < NCODE; i++) idx2[i] = (int16_t)i;

        cw_t hd, c0, best;
        memset(&hd, 0, sizeof hd);
        for (int p = 0; p < NCODE; p++) {         /* idx2 becomes position -> bit */
            const int src = idx2[p];
            idx2[p] = idx[src];
            ar[p] = fabsf(llr[idx2[p]]);
            if (llr[idx2[p]] >= 0) setbit(hd.w, p);
            pos[p] = (int16_t)src;
        }
        memset(prow, 0, (size_t)k * sizeof *prow);
        for (int r = 0; r < k; r++)
            for (int p = 0; p < NCODE; p++)
                if (bit(row[r].w, pos[p])) setbit(prow[r].w, p);

        memset(&c0, 0, sizeof c0);
        for (int r = 0; r < k; r++)
            if (bit(hd.w, r)) for (int w = 0; w < NW; w++) c0.w[w] ^= prow[r].w[w];
        cw_t e0;                                  /* order 0 errors */
        for (int w = 0; w < NW; w++) e0.w[w] = c0.w[w] ^ hd.w[w];
        float dmin = weigh(&e0, ar, &nhardmin);
        best = c0;

        /* 32 positions from the last basis bit on: the cheap first test */
        const int sw = (k - 1) >> 5, sb = (k - 1) & 31;
#define WIN(c) ((c).w[sw] >> sb | (sb ? (c).w[sw + 1] << (32 - sb) : 0))
        for (int r = 0; r < k; r++) ps[r] = WIN(prow[r]);
        const uint32_t ps0 = WIN(e0);
#undef WIN

        float s1 = 0, s2 = 0;
        for (int p = 0; p < k; p++) s1 += ar[p];
        for (int p = k; p < NCODE; p++) s2 += ar[p];
        const float rho = s1 / (s1 + xlambda * s2);
        float rhodmin = rho * dmin;

        for (int o = 1; o <= nord; o++) {
            int p[4];
            for (int i = 0; i < o; i++) p[i] = k - o + i;
            for (;;) {
                float d1 = 0;
                uint32_t s = ps0;
                for (int i = 0; i < o; i++) { d1 += ar[p[i]]; s ^= ps[p[i]]; }
                if (d1 > rhodmin) break;
                if (popc(s) <= nsyndmax) {
                    cw_t e = e0;
                    for (int i = 0; i < o; i++)
                        for (int w = 0; w < NW; w++) e.w[w] ^= prow[p[i]].w[w];
                    int nh;
                    const float dd = weigh(&e, ar, &nh);
                    if (dd < dmin) {
                        dmin = dd;
                        rhodmin = rho * dmin;
                        nhardmin = nh;
                        for (int w = 0; w < NW; w++) best.w[w] = e.w[w] ^ hd.w[w];
                    }
                }
                /* nextpat74 */
                int j = o - 1;
                while (j >= 0 && p[j] - 1 == (j ? p[j - 1] : -1)) j--;
                if (j < 0) break;
                p[j]--;
                for (int i = j + 1; i < o; i++) p[i] = k - o + i;
            }
        }
        memset(cw, 0, sizeof *cw);
        for (int p = 0; p < NCODE; p++) if (bit(best.w, p)) setbit(cw->w, idx2[p]);
        if (crc24(cw) == 0) break;
        nhardmin = -nhardmin;
    }
    return nhardmin;
}

static float platanh(float x)                     /* platanh.f90 */
{
    const float z = fabsf(x), s = x < 0 ? -1.0f : 1.0f;
    if (z <= 0.664f) return x / 0.83f;
    if (z <= 0.9217f) return s * (z - 0.4064f) / 0.322f;
    if (z <= 0.9951f) return s * (z - 0.8378f) / 0.0524f;
    if (z <= 0.9998f) return s * (z - 0.9914f) / 0.0012f;
    return s * 7.0f;
}

static int hard_errors(const float *llr, const cw_t *cw)
{
    int n = 0;
    for (int i = 0; i < NCODE; i++) n += (llr[i] >= 0) != bit(cw->w, i);
    return n;
}

/* decode240_74. Returns the hard errors, or -1. */
static int ldpc(work_t *W, const float *llr, int keff, int maxosd, int norder, cw_t *cw)
{
    float *zn = W->u.de.zn, *zsum = W->u.de.zsum;
    float (*tov)[3] = W->u.de.tov, (*toc)[5] = W->u.de.toc, (*th)[5] = W->u.de.th;
    const int iters = keff == 50 ? 1 : 30;
    memset(tov, 0, sizeof W->u.de.tov);
    memset(zsum, 0, sizeof W->u.de.zsum);
    memset(W->u.de.zsave, 0, sizeof W->u.de.zsave);
    int ncnt = 0, nclast = 0;

    for (int it = 0; it <= iters; it++) {
        memset(cw, 0, sizeof *cw);
        for (int i = 0; i < NCODE; i++) {
            zn[i] = llr[i] + tov[i][0] + tov[i][1] + tov[i][2];
            zsum[i] += zn[i];
            if (zn[i] > 0) setbit(cw->w, i);
        }
        if (it > 0 && it <= maxosd) memcpy(W->u.de.zsave[it - 1], zsum, sizeof W->u.de.zsum);

        int ncheck = 0;
        for (int j = 0; j < NCHK; j++) {
            int s = 0;
            for (int i = 0; i < FST4W_NRW[j]; i++) s ^= bit(cw->w, FST4W_NM[j][i] - 1);
            ncheck += s;
        }
        if (ncheck == 0 && crc24(cw) == 0) return hard_errors(llr, cw);
        if (it > 0) {
            if (ncheck < nclast) ncnt = 0; else ncnt++;
            if (ncnt >= 5 && it >= 10 && ncheck > 15) break;
        }
        nclast = ncheck;

        for (int j = 0; j < NCHK; j++)
            for (int i = 0; i < FST4W_NRW[j]; i++) {
                const int b = FST4W_NM[j][i] - 1;
                float t = zn[b];
                for (int q = 0; q < 3; q++) if (FST4W_MN[b][q] == j + 1) t -= tov[b][q];
                toc[j][i] = t;
                th[j][i] = tanhf(-0.5f * t);
            }
        for (int b = 0; b < NCODE; b++)
            for (int q = 0; q < 3; q++) {
                const int j = FST4W_MN[b][q] - 1;
                float t = 1.0f;
                for (int i = 0; i < FST4W_NRW[j]; i++)
                    if (FST4W_NM[j][i] != b + 1) t *= th[j][i];
                tov[b][q] = 2.0f * platanh(-t);
            }
    }
    for (int i = 0; i < maxosd; i++)
        if (osd(W, W->u.de.zsave[i], W->u.de.gen[keff == 50], keff, norder, cw) > 0)
            return hard_errors(llr, cw);
    return -1;
}

/* ---- front end ----------------------------------------------------------- */
static void setup(work_t *W)
{
    double sum = 0, h[TAPS];
    for (int k = 0; k < TAPS; k++) {              /* 28 Hz cut-off; the first */
        const int m = k - TAP_MID;                /* alias is at 60 - 5 Hz    */
        const double fc = 28.0 / FST4W_RATE_HZ;
        h[k] = (m ? sin(2 * M_PI * fc * m) / (M_PI * m) : 2 * fc) *
               (0.54 - 0.46 * cos(2 * M_PI * k / (TAPS - 1)));
        sum += h[k];
    }
    for (int k = 0; k < TAPS; k++) W->lpf[k] = (float)(h[k] / sum);
    for (int t = 0; t < 4; t++)
        for (int j = 0; j < NSS; j++) {
            const double ph = 2 * M_PI * (t - 1.5) * j / NSS;
            W->tone[t][j] = (cpx){(float)cos(ph), (float)-sin(ph)};
        }
    for (int s = 0; s < 2; s++) {
        double ph = 0;
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < NSS; j++) {
                W->sync[s][i * NSS + j] = (cpx){(float)cos(ph), (float)-sin(ph)};
                ph += 2 * M_PI * ((s ? SYNC2 : SYNC1)[i] - 1.5) / NSS;
            }
    }
}

/* fst4_downsample, as a filter: 60 Hz complex with fc at 0 Hz. Sample j is the
 * slot time j/60 s. */
static void downsample(work_t *W, const float *si, const float *sq, long n,
                       double t0_s, double foff)
{
    cpx tap[TAPS];
    const double w = 2 * M_PI * foff / FST4W_RATE_HZ;
    for (int k = 0; k < TAPS; k++) {
        const double ph = w * (k - TAP_MID);
        tap[k] = (cpx){W->lpf[k] * (float)cos(ph), -W->lpf[k] * (float)sin(ph)};
    }
    const long shift = lrint(-t0_s * FST4W_RATE_HZ);
    const float cs = (float)cos(w * DECIM), sn = (float)-sin(w * DECIM);
    float or_ = 1, oi = 0;
    for (int j = 0; j < NC; j++) {
        const long at = (long)j * DECIM + shift - TAP_MID;
        float ar = 0, ai = 0;
        const int k0 = at < 0 ? (int)-at : 0;
        const int k1 = at + TAPS > n ? (int)(n - at) : TAPS;
        for (int k = k0; k < k1; k++) {
            const float xr = si[at + k], xi = sq[at + k];
            ar += xr * tap[k].r - xi * tap[k].i;
            ai += xr * tap[k].i + xi * tap[k].r;
        }
        if ((j & 63) == 0) {                      /* exact again, no drift */
            const double ph = w * DECIM * j;
            or_ = (float)cos(ph); oi = (float)-sin(ph);
        }
        W->u.de.c[j] = (cpx){ar * or_ - ai * oi, ar * oi + ai * or_};
        const float t = or_ * cs - oi * sn;
        oi = or_ * sn + oi * cs;
        or_ = t;
    }
}

static int cmp_pct(const float *x, int n, float v, int want)  /* rank <= want */
{
    int below = 0;
    for (int i = 0; i < n; i++) below += x[i] < v;
    return below < want;
}

/* get_candidates_fst4 + fst4_baseline. Their spectrum is the 120 s FFT summed
 * over baud/2; this one is the average of 0.55 Hz spectra, which has the same
 * resolution and the same number of independent values. */
static int find_candidates(work_t *W, const float *si, const float *sq, long n,
                           double centre, double lo, double hi)
{
    size_t len = sizeof W->u.sp.cfg;
    kiss_fft_cfg cfg = kiss_fft_alloc(SPEC_N, 0, W->u.sp.cfg, &len);
    if (!cfg) return -1;
    double wsum = 0;
    for (int i = 0; i < SPEC_N; i++) {
        W->u.sp.win[i] = 0.5f - 0.5f * cosf((float)(2 * M_PI * i / SPEC_N));
        wsum += W->u.sp.win[i] * W->u.sp.win[i];
    }
    float *pw = W->pw;
    memset(pw, 0, sizeof W->pw);
    int nseg = 0;
    for (long at = 0; at + SPEC_N <= n; at += SPEC_HOP, nseg++) {
        for (int i = 0; i < SPEC_N; i++) {
            W->u.sp.in[i].r = si[at + i] * W->u.sp.win[i];
            W->u.sp.in[i].i = sq[at + i] * W->u.sp.win[i];
        }
        kiss_fft(cfg, W->u.sp.in, W->u.sp.out);
        for (int b = 0; b < SPEC_KEEP; b++) {
            const kiss_fft_cpx *z = &W->u.sp.out[(b - SPEC_KEEP / 2) & (SPEC_N - 1)];
            pw[b] += z->r * z->r + z->i * z->i;
        }
    }
    if (!nseg) return 0;

    /* Per unit of noise density at 1500 Hz, so that base * NSS / DECIM is the
     * noise in one symbol correlation (see the SNR below). */
    const float norm = (float)(1.0 / (2.0 * nseg * wsum));
    float *s = W->s, *s2 = W->s2, *sb = W->sb;
    memset(s, 0, sizeof W->s);
    memset(s2, 0, sizeof W->s2);
    for (int i = 1; i < NBASE - 1; i++)
        s[i] = norm * (0.5f * pw[2 * i - 1] + pw[2 * i] + 0.5f * pw[2 * i + 1]);
    const double df2 = 2 * FST4W_RATE_HZ / SPEC_N;       /* 0.7324, baud/2 = 0.7317 */
    const double f0 = centre - (SPEC_KEEP / 4) * df2;    /* frequency of step 0 */
    int ia = (int)lrint((lo - f0) / df2), ib = (int)lrint((hi - f0) / df2);
    int na = (int)lrint((lo - 70.0 - f0) / df2), nb = (int)lrint((hi + 70.0 - f0) / df2);
    if (na < 4) na = 4;
    if (nb > NBASE - 5) nb = NBASE - 5;
    if (ia < na) ia = na;
    if (ib > nb) ib = nb;
    if (ib - ia < 8) return 0;
    for (int i = na; i <= nb; i++) s2[i] = s[i - 3] + s[i - 1] + s[i + 1] + s[i + 3];

    const int nlen = (nb - na + 1) / 8, mid = (nb - na + 1) / 2;
    double m[3][4] = {{0}};
    for (int seg = 0; seg < 8; seg++) {
        const float *x = s2 + na + seg * nlen;
        const int want = (int)lrint(nlen * 0.30);
        for (int i = 0; i < nlen; i++) {
            if (!cmp_pct(x, nlen, x[i], want < 1 ? 1 : want)) continue;
            const double u = (seg * nlen + i - mid) / (double)mid;
            const double y = 10 * log10(x[i] > 1e-30f ? x[i] : 1e-30f);
            const double p[3] = {1, u, u * u};
            for (int a = 0; a < 3; a++) {
                for (int b = 0; b < 3; b++) m[a][b] += p[a] * p[b];
                m[a][3] += p[a] * y;
            }
        }
    }
    for (int a = 0; a < 3; a++) {
        if (fabs(m[a][a]) < 1e-9) return 0;
        for (int b = 0; b < 3; b++) {
            if (a == b) continue;
            const double q = m[b][a] / m[a][a];
            for (int c = a; c < 4; c++) m[b][c] -= q * m[a][c];
        }
    }
    for (int i = na; i <= nb; i++) {
        const double u = (i - na - mid) / (double)mid;
        const double y = m[0][3] / m[0][0] + u * m[1][3] / m[1][1] + u * u * m[2][3] / m[2][2];
        sb[i] = (float)pow(10, (y + 0.2) / 10);
        s2[i] = sb[i] > 0 ? s2[i] / sb[i] : 0;
    }

    static const float xdb[7] = {0.25f, 0.5f, 0.75f, 1.0f, 0.75f, 0.5f, 0.25f};
    int nc = 0;
    while (nc < MAXCAND) {                        /* CLEAN */
        int ip = ia;
        for (int i = ia + 1; i <= ib; i++) if (s2[i] > s2[ip]) ip = i;
        const float pval = s2[ip];
        if (pval < MINSYNC) break;
        for (int i = -3; i <= 3; i++) {
            const int k = ip + 2 * i;
            if (k < ia || k > ib) continue;
            s2[k] -= 0.9f * pval * xdb[i + 3];
            if (s2[k] < 0) s2[k] = 0;
        }
        W->cand[nc].fc = (float)(f0 + ip * df2);
        W->cand[nc].base = sb[ip];
        W->cand[nc].dead = 0;
        nc++;
    }
    return nc;
}

/* sync_fst4 with ncoh 8: the five sync words, each coherent */
static float sync_at(const work_t *W, const cpx *tw, int i0)
{
    static const int at[5] = {0, 38, 76, 114, 152};
    float s = 0;
    for (int b = 0; b < 5; b++) {
        const int p = i0 + at[b] * NSS;
        if (p < 0 || p + 8 * NSS > NC) continue;
        const cpx *c = W->u.de.c + p, *r = tw + (b & 1) * 8 * NSS;
        float zr = 0, zi = 0;
        for (int i = 0; i < 8 * NSS; i++) {
            zr += c[i].r * r[i].r - c[i].i * r[i].i;
            zi += c[i].r * r[i].i + c[i].i * r[i].r;
        }
        s += sqrtf(zr * zr + zi * zi);
    }
    return s;
}

static void shift_sync(const work_t *W, cpx *tw, double f)
{
    const double w = 2 * M_PI * f / FS2;
    for (int i = 0; i < 8 * NSS; i++) {
        const float c = cosf((float)(w * i)), s = -sinf((float)(w * i));
        for (int k = 0; k < 2; k++) {
            const cpx a = W->sync[k][i];
            tw[k * 8 * NSS + i] = (cpx){a.r * c - a.i * s, a.r * s + a.i * c};
        }
    }
}

/* fst4_sync_search: start 0..3 s, +/-1.2 baud, then finer */
static void sync_search(work_t *W, cand_t *cd)
{
    static EXT_RAM_BSS_ATTR cpx tw[2 * 8 * NSS];
    const int mid = 3 * NOMINAL / 2;
    float best = -1;
    double fb = 0;
    int ib = mid;
    for (int i = -12; i <= 12; i++) {
        const double f = 0.1 * BAUD * i;
        shift_sync(W, tw, f);
        for (int st = 0; st <= 2 * mid; st += 4) {
            const float s = sync_at(W, tw, st);
            if (s > best) { best = s; fb = f; ib = st; }
        }
    }
    const double f1 = fb;
    const int i1 = ib;
    best = -1;
    for (int i = -7; i <= 7; i++) {
        const double f = f1 + 0.02 * BAUD * i;
        shift_sync(W, tw, f);
        for (int st = i1 > 4 ? i1 - 4 : 0; st <= i1 + 4; st++) {
            const float s = sync_at(W, tw, st);
            if (s > best) { best = s; fb = f; ib = st; }
        }
    }
    cd->fc += (float)fb;
    cd->start = ib;
}

/* ---- bit metrics: get_fst4_bitmetrics ------------------------------------ */
/* max over the sequences with a bit set minus max over those with it clear */
static void bits_from(const float *mag, int nseq, int nbits, float *bm)
{
    for (int b = 0; b < nbits; b++) {
        const int mask = 1 << (nbits - 1 - b);
        float one = 0, zero = 0;
        for (int i = 0; i < nseq; i++) {
            if (i & mask) { if (mag[i] > one) one = mag[i]; }
            else          { if (mag[i] > zero) zero = mag[i]; }
        }
        bm[b] = one - zero;
    }
}

static int sync_bits(const float *bm)             /* nsync_qual, 0..80 */
{
    static const uint8_t gray[4] = {0, 1, 3, 2};  /* tone -> bit pair */
    int n = 0;
    for (int blk = 0; blk < 5; blk++) {
        const uint8_t *sw = blk & 1 ? SYNC2 : SYNC1;
        const float *b = bm + blk * 76;
        for (int i = 0; i < 8; i++) {
            const int g = gray[sw[i]];
            n += (b[2 * i] >= 0) == (g >> 1);
            n += (b[2 * i + 1] >= 0) == (g & 1);
        }
    }
    return n;
}

static int bit_metrics(work_t *W, int start)      /* 0 = bad sync */
{
    static const uint8_t graymap[4] = {0, 1, 3, 2};
    cpx (*cs)[4] = W->u.de.cs;
    float (*s4)[4] = W->u.de.s4;
    float mag[256];
    int nsync = 0;
    for (int k = 0; k < NN; k++) {
        const cpx *c = W->u.de.c + start + k * NSS;
        int top = 0;
        for (int t = 0; t < 4; t++) {
            const cpx *r = W->tone[t];
            float zr = 0, zi = 0;
            for (int j = 0; j < NSS; j++) {
                zr += c[j].r * r[j].r - c[j].i * r[j].i;
                zi += c[j].r * r[j].i + c[j].i * r[j].r;
            }
            cs[k][t] = (cpx){zr, zi};
            s4[k][t] = zr * zr + zi * zi;
            if (s4[k][t] > s4[k][top]) top = t;
        }
        if (k % 38 < 8) nsync += top == (k / 38 & 1 ? SYNC2 : SYNC1)[k % 38];
    }
    if (nsync < 16) return 0;

    float (*bm)[2 * NN] = W->u.de.bm;
    for (int k = 0; k < NN; k++) {
        for (int i = 0; i < 4; i++) mag[i] = sqrtf(s4[k][graymap[i]]);
        bits_from(mag, 4, 2, bm[0] + 2 * k);
    }
    if (sync_bits(bm[0]) < 46) return 0;

    cpx (*c1)[4] = W->u.de.c1, (*c2)[16] = W->u.de.c2, (*c4)[256] = W->u.de.c4;
    for (int k = 0; k < NN; k += 8) {
        for (int m = 0; m < 8; m++)
            for (int i = 0; i < 4; i++) c1[m][i] = cs[k + m][graymap[i]];
        for (int m = 0; m < 4; m++) {
            for (int i = 0; i < 16; i++) {
                const cpx a = c1[2 * m][i >> 2], b = c1[2 * m + 1][i & 3];
                c2[m][i] = (cpx){a.r - b.r, a.i - b.i};
                mag[i] = sqrtf(c2[m][i].r * c2[m][i].r + c2[m][i].i * c2[m][i].i);
            }
            bits_from(mag, 16, 4, bm[1] + 2 * k + 4 * m);
        }
        for (int m = 0; m < 2; m++) {
            for (int i = 0; i < 256; i++) {
                const cpx a = c2[2 * m][i >> 4], b = c2[2 * m + 1][i & 15];
                c4[m][i] = (cpx){a.r + b.r, a.i + b.i};
                mag[i] = sqrtf(c4[m][i].r * c4[m][i].r + c4[m][i].i * c4[m][i].i);
            }
            bits_from(mag, 256, 8, bm[2] + 2 * k + 8 * m);
        }
        /* All 65536 sequences, but only the best one for each half is kept:
         * a bit lives in one half, so its maximum is over that half's list. */
        float *mhi = W->u.de.mhi, *mlo = W->u.de.mlo;
        for (int i = 0; i < 256; i++) mlo[i] = 0;
        for (int i = 0; i < 256; i++) {
            const float ar = c4[0][i].r, ai = c4[0][i].i;
            float top = 0;
            for (int j = 0; j < 256; j++) {
                const float r = ar + c4[1][j].r, q = ai + c4[1][j].i;
                const float p = r * r + q * q;
                if (p > top) top = p;
                if (p > mlo[j]) mlo[j] = p;
            }
            mhi[i] = sqrtf(top);
        }
        for (int i = 0; i < 256; i++) mlo[i] = sqrtf(mlo[i]);
        bits_from(mhi, 256, 8, bm[3] + 2 * k);
        bits_from(mlo, 256, 8, bm[3] + 2 * k + 8);
    }
    for (int il = 0; il < 4; il++) {              /* normalizebmet, 2.83 */
        float a = 0, b = 0;
        for (int i = 0; i < 2 * NN; i++) { a += bm[il][i]; b += bm[il][i] * bm[il][i]; }
        a /= 2 * NN; b /= 2 * NN;
        const float var = b - a * a, sig = sqrtf(var > 0 ? var : b);
        if (!(sig > 0)) return 0;
        for (int seg = 0; seg < 4; seg++)
            for (int i = 0; i < 60; i++)
                W->u.de.llrs[il][seg * 60 + i] = bm[il][16 + 76 * seg + i] * 2.83f / sig;
    }
    return 1;
}

/* get_fst4_tones_from_bits, then the signal power on those tones */
static float signal_power(const work_t *W, const cw_t *cw)
{
    static const uint8_t tone_of[4] = {0, 1, 3, 2};      /* 00 01 10 11 */
    float s = 0;
    for (int k = 0, b = 0; k < NN; k++) {
        int t;
        if (k % 38 < 8) t = (k / 38 & 1 ? SYNC2 : SYNC1)[k % 38];
        else { t = tone_of[bit(cw->w, b) * 2 + bit(cw->w, b + 1)]; b += 2; }
        s += W->u.de.s4[k][t];
    }
    return s;
}

static int is_zero(const cw_t *c)
{
    uint32_t v = 0;
    for (int i = 0; i < NW; i++) v |= c->w[i];
    return v == 0;
}

int fst4w_decode(const float *si, const float *sq, long n, double centre_hz,
                 double t0_s, double lo_hz, double hi_hz,
                 void *scratch, size_t scratch_len, int (*may_continue)(void),
                 fst4w_result_t *out, int max_out, fst4w_stats_t *stats)
{
    work_t *W = (work_t *)scratch;
    fst4w_stats_t dummy;
    if (!stats) stats = &dummy;
    memset(stats, 0, sizeof *stats);
    if (!W || scratch_len < sizeof *W) return -1;
    setup(W);
    const int nc = find_candidates(W, si, sq, n, centre_hz, lo_hz, hi_hz);
    if (nc < 0) return -1;
    stats->candidates = nc;

    for (int i = 0; i < nc; i++) {
        if (may_continue && !may_continue()) { stats->stopped = 1; return 0; }
        downsample(W, si, sq, n, t0_s, W->cand[i].fc - centre_hz);
        sync_search(W, &W->cand[i]);
    }
    for (int i = 0; i < nc; i++) {
        if (W->cand[i].dead) continue;
        stats->synced++;
        for (int j = i + 1; j < nc; j++)
            if (fabsf(W->cand[j].fc - W->cand[i].fc) < 0.10f * (float)BAUD &&
                W->cand[j].start - W->cand[i].start <= 2 &&
                W->cand[i].start - W->cand[j].start <= 2) W->cand[j].dead = 1;
    }
    build_gen(W->u.de.gen[0], 66);
    build_gen(W->u.de.gen[1], 50);

    int nout = 0;
    for (int i = 0; i < nc && nout < max_out; i++) {
        const cand_t *cd = &W->cand[i];
        if (cd->dead) continue;
        downsample(W, si, sq, n, t0_s, cd->fc - centre_hz);
        int done = 0, tried = 0;
        for (int jit = 0; jit < 3 && !done; jit++) {
            const int st = cd->start + (jit == 2 ? -1 : jit);
            if (st < 0 || st + NN * NSS > NC) continue;
            if (may_continue && !may_continue()) { stats->stopped = 1; return nout; }
            if (!bit_metrics(W, st)) continue;
            tried = 1;
            for (int il = 0; il < 4 && !done; il++) {
                const float *llr = W->u.de.llrs[il];
                fst4w_result_t r;
                memset(&r, 0, sizeof r);
                cw_t cw;
                int nh = ldpc(W, llr, 66, 2, 3, &cw), ok = 0;
                if (nh >= 0) {
                    if (is_zero(&cw)) continue;
                    ok = unpack(&cw, &r);
                    if (ok && r.call[0] != '<') heard_add(r.call, r.grid, r.power_dbm);
                }
                if (!ok && s_nheard) {
                    /* All 24 CRC bits spent on decoding: only a station already
                     * heard with this grid is accepted. */
                    nh = ldpc(W, llr, 50, 1, 4, &cw);
                    if (is_zero(&cw)) continue;
                    if (nh >= 0 && unpack(&cw, &r) && r.grid[0] && r.call[0] != '<')
                        for (int h = 0; h < s_nheard; h++)
                            if (!strcmp(s_heard[h].call, r.call) &&
                                !strcmp(s_heard[h].grid, r.grid)) ok = 1;
                }
                if (!ok) continue;
                done = 1;
                for (int d = 0; d < nout; d++)
                    if (!strcmp(out[d].call, r.call) && !strcmp(out[d].grid, r.grid) &&
                        out[d].power_dbm == r.power_dbm) ok = 0;
                if (!ok) break;
                /* Their 390 with their scaling: noise in one symbol is
                 * base * 40/7024 / (4 * 87) there, base/4 * 41/25 here. */
                const float q = (float)((40.0 / 7024.0 / (4 * 87)) / (NSS / (double)DECIM / 4));
                const float arg = 390.0f * signal_power(W, &cw) / cd->base * q - 1.0f;
                r.snr_db = arg > 0 ? (int)lrintf(10 * log10f(arg) - 32.34f) : -99;
                r.freq_hz = cd->fc - 1.5f * (float)BAUD;
                r.dt_s = (float)(cd->start - NOMINAL) / (float)FS2;
                r.hard_errors = nh;
                out[nout++] = r;
            }
        }
        stats->tried += tried;
    }
    return nout;
}
