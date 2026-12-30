#pragma once
/* FST4W-120, both directions: the second two-minute beacon mode of the WSPR
 * sub-band. Same slot, same 200 Hz, about 6 Hz wide, so on the waterfall it
 * looks like WSPR and never decodes as WSPR.
 *
 * A C port of the FST4W path of WSJT-X (K1JT, K9AN, G4WJS; GPL-3):
 * lib/fst4_decode.f90, lib/fst4/{get_fst4_bitmetrics,decode240_74,
 * fastosd240_74,encode240_74,get_crc24}.f90 and 77bit/packjt77.f90. The front
 * end is not theirs: they FFT the whole 120 s at once (1.44 M points), here the
 * input is the WSPR decoder's shared 1500 Hz stream.
 *
 * No ESP dependency and no allocation: the caller gives the scratch memory. */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FST4W_POWER_UNKNOWN (-1)

typedef struct {
    char  call[12];     /* "OZ0RF", "PJ4/K1ABC", or "<...>" (hash not known) */
    char  grid[7];      /* 4 characters, "" (type 2) or 6 (type 3) */
    int   power_dbm;    /* FST4W_POWER_UNKNOWN: type 3, other message not heard */
    float freq_hz;      /* audio frequency of tone 0, as WSJT-X reports it */
    float dt_s;         /* start relative to the nominal second 1 */
    int   snr_db;       /* 2500 Hz reference bandwidth */
    int   hard_errors;  /* of 240 */
} fst4w_result_t;

typedef struct {
    int candidates;     /* spectral peaks found */
    int synced;         /* left after the duplicate check */
    int tried;          /* passed both sync checks and went to the LDPC decoder */
    int stopped;        /* 1 = the time ran out before the list was done */
} fst4w_stats_t;

#define FST4W_RATE_HZ 1500.0

size_t fst4w_scratch_bytes(void);

/* si/sq: complex stream, FST4W_RATE_HZ, mixed down by centre_hz. t0_s: time in
 * the slot of sample 0. lo_hz..hi_hz: where to look (centre of the signal).
 * scratch: fst4w_scratch_bytes(), 16-byte aligned. may_continue: called between
 * steps, returns 0 to stop; NULL = no limit. Returns the number of results, or
 * -1 when the scratch is too small. One caller at a time. */
int fst4w_decode(const float *si, const float *sq, long n, double centre_hz,
                 double t0_s, double lo_hz, double hi_hz,
                 void *scratch, size_t scratch_len, int (*may_continue)(void),
                 fst4w_result_t *out, int max_out, fst4w_stats_t *stats);

#define FST4W_NSYM 160

/* The transmit side: call, 4-character grid (more is cut off) and power to the
 * 160 tones 0..3. Tone spacing 12000/8200 Hz, 8200/12000 s per tone. A call
 * with a prefix or suffix ("PJ4/K1ABC", "K1ABC/P") goes out without the grid,
 * the format has no room for both. Returns 0 when the format cannot carry the
 * call or the grid. */
int fst4w_encode(const char *call, const char *grid, int power_dbm,
                 uint8_t tones[FST4W_NSYM]);

/* Forget the stations heard (tests). */
void fst4w_reset(void);

#ifdef __cplusplus
}
#endif
