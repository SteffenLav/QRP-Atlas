#pragma once
/* "Receiver at maximum": the I/Q from the radio sits at full scale for a long
 * time, so nothing can be decoded.
 *
 * Randy N4OPI, 2026-12-31: a QMX+ went from I/Q peaks of about 280 to 32767 in
 * one moment and stayed there, its own S-meter pegged too. The waterfall still
 * moved, the decode list was empty, no message was shown, and the robot sent
 * five more overs to a station it could not hear. The cause is not known (radio
 * or antenna input), so the message states the symptom and not a cause.
 *
 * rx_max_step() is pure and has a host test: test/rx_max_harness.c. */
#include <stdbool.h>
#include <stdint.h>

/* An I or Q sample at or past this is clipped. Full scale flattens at +/-32767;
 * 32700 is the threshold line_in.c uses, for the same reason. */
#define RX_MAX_CLIP_LEVEL   32700
/* A second counts as "at maximum" when this share of its pairs is clipped
 * (per mille). 5 = 240 pairs of 48000. A static crash clips far fewer.
 * The share in the real fault was not recorded, only the peak, hence a low
 * limit; the RX log line now prints it. */
#define RX_MAX_PERMILLE     5
/* Seconds in a row, own transmissions left out. Longer than one FT8 over of a
 * second station next door (12.6 s). */
#define RX_MAX_SET_S        30
/* Clean seconds in a row that clear it. */
#define RX_MAX_CLEAR_S      3

typedef struct { int bad_s, good_s; bool active; } rx_max_t;

/* One second of reception. `keyed` = we transmit: that second says nothing
 * about the receiver, so it neither counts nor resets. No samples (radio gone)
 * clears everything. Returns the new state. */
bool rx_max_step(rx_max_t *m, uint32_t pairs, uint32_t clipped, bool keyed);

/* The live receiver. Fed once per second by audio.c; read from any task. */
void rx_max_feed(uint32_t pairs, uint32_t clipped, bool keyed);
bool rx_max_active(void);
/* Bench only ({"action":"rx_max_test"}): pretend the receiver is at maximum for
 * `seconds`, through the same detector. 0 ends it. Ends by itself. */
void rx_max_test(int seconds);

/* The reason every refused automatic transmission gives. */
#define RX_MAX_REFUSAL "Receiver at maximum - it cannot hear anyone"
