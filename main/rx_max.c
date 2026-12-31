#include "rx_max.h"

bool rx_max_step(rx_max_t *m, uint32_t pairs, uint32_t clipped, bool keyed)
{
    if (pairs == 0) {
        m->bad_s = m->good_s = 0;
        m->active = false;
        return false;
    }
    if (keyed) return m->active;

    if ((uint64_t)clipped * 1000u >= (uint64_t)pairs * RX_MAX_PERMILLE) {
        m->good_s = 0;
        if (m->bad_s < RX_MAX_SET_S) m->bad_s++;
        if (m->bad_s >= RX_MAX_SET_S) m->active = true;
    } else {
        m->bad_s = 0;
        if (m->good_s < RX_MAX_CLEAR_S) m->good_s++;
        if (m->good_s >= RX_MAX_CLEAR_S) m->active = false;
    }
    return m->active;
}

static rx_max_t      s_rx;
static volatile bool s_active;
static volatile int  s_test_s;

void rx_max_feed(uint32_t pairs, uint32_t clipped, bool keyed)
{
    if (s_test_s > 0) {
        s_test_s--;
        pairs = 48000;
        clipped = 24000;
    }
    s_active = rx_max_step(&s_rx, pairs, clipped, keyed);
}

bool rx_max_active(void)        { return s_active; }
void rx_max_test(int seconds)   { s_test_s = seconds > 0 ? seconds : 0; }
