// Host test for the "receiver at maximum" detector (main/rx_max.c), compiled
// from the same file the firmware builds:
//
//   gcc -std=c11 -Wall -Wextra -I main -o rx_max_harness test/rx_max_harness.c main/rx_max.c && ./rx_max_harness
//
// It stops automatic transmitting, so both errors matter: missing a dead
// receiver, and stopping a healthy station.

#include "rx_max.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(cond, what) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", what, __LINE__); fails++; } \
    else          printf("ok:   %s\n", what); } while (0)

#define P 48000u
static bool run(rx_max_t *m, int secs, uint32_t clipped, bool keyed)
{
    bool a = m->active;
    for (int i = 0; i < secs; i++) a = rx_max_step(m, P, clipped, keyed);
    return a;
}

int main(void)
{
    rx_max_t m;

    memset(&m, 0, sizeof m);
    CHECK(!run(&m, 3600, 0, false), "an hour of normal reception");
    CHECK(!run(&m, 3600, 239, false), "an hour just under the limit");
    CHECK(!run(&m, RX_MAX_SET_S - 1, P, false), "not before the time is up");
    CHECK(run(&m, 1, P, false), "set when the time is up");
    CHECK(run(&m, RX_MAX_CLEAR_S - 1, 0, false), "one quiet moment does not clear it");
    CHECK(!run(&m, 1, 0, false), "clears when reception is back");

    // Exactly the limit counts.
    memset(&m, 0, sizeof m);
    CHECK(run(&m, RX_MAX_SET_S, 240, false), "the limit itself counts");

    // A second station next door on FT8: 13 s clipped, 17 s clean, all day.
    memset(&m, 0, sizeof m);
    bool ever = false;
    for (int i = 0; i < 500; i++) { ever |= run(&m, 13, P, false); ever |= run(&m, 17, 0, false); }
    CHECK(!ever, "a strong FT8 neighbour never sets it");

    // Our own transmission clips our own receiver: not a fault.
    memset(&m, 0, sizeof m);
    CHECK(!run(&m, 600, P, true), "our own transmission never sets it");

    // The fault as reported: it begins during an over and the robot goes on
    // transmitting every second slot. The overs must not reset the count.
    memset(&m, 0, sizeof m);
    int t = 0;
    while (t < 600 && !m.active) { rx_max_step(&m, P, P, (t % 30) < 13); t++; }
    CHECK(m.active && t <= 60, "found within a minute of robot operation");
    CHECK(run(&m, 13, 0, true), "stays set through a transmission");

    // The radio is switched off or unplugged.
    CHECK(!rx_max_step(&m, 0, 0, false), "no samples clears it");
    CHECK(!run(&m, RX_MAX_SET_S - 1, P, false), "and the count starts again");

    // The bench action goes through the same detector and ends by itself.
    rx_max_test(RX_MAX_SET_S + 5);
    for (int i = 0; i < RX_MAX_SET_S; i++) rx_max_feed(0, 0, false);
    CHECK(rx_max_active(), "test action sets it without a radio");
    for (int i = 0; i < 6; i++) rx_max_feed(0, 0, false);
    CHECK(!rx_max_active(), "test action ends by itself");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
