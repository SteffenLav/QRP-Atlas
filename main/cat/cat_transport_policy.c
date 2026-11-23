#include "cat_transport_policy.h"
#include <string.h>

/* QDX send allowlist - RECEIVE AND TUNING ONLY.
 *
 * Exact byte strings, one command per write: nothing can ride along after the
 * ';'. Anything else is refused by cat_tx() and never reaches the radio.
 *
 *   VN; ID;            identification
 *   Q9; Q9 1; Q9 0;    IQ-mode query / raw I/Q on / native audio on
 *   Q3 0; Q3;          VOX off and its read-back (lowers TX risk, never raises it)
 *   RX;                force receive - un-keys, never keys
 *   FA; MD; IF; FW;    read frequency / mode / status / filter width
 *   FAnnnnnnnnnnn;     dial write: "FA", exactly 11 digits, ";"
 *
 * ⛔ TRANSMIT IS ABSENT ON PURPOSE. No TX;, TQ, TA, KY, Q3 1; and no FR/FT
 * (Mark's port selects VFO A only for its transmit path). QDX transmit is a
 * later slice and will come with its own table, the band guard at the keying
 * site and a row in docs/unattended-tx-inventory.md. The harness asserts the
 * keying commands are refused. */
static const char *const k_qdx_rx_exact[] = {
    "VN;", "ID;",
    "Q9;", "Q9 1;", "Q9 0;",
    "Q3 0;", "Q3;",
    "RX;",
    "FA;", "MD;", "IF;", "FW;",
};

static bool is_fa_set(const unsigned char *s, size_t len)
{
    if (len != 14 || s[0] != 'F' || s[1] != 'A' || s[13] != ';') return false;
    for (size_t i = 2; i < 13; i++)
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

bool cat_transport_policy_qdx_allows(const void *data, size_t len)
{
    if (!data || len == 0) return false;
    for (size_t i = 0; i < sizeof k_qdx_rx_exact / sizeof k_qdx_rx_exact[0]; i++) {
        size_t cl = strlen(k_qdx_rx_exact[i]);
        if (len == cl && memcmp(data, k_qdx_rx_exact[i], cl) == 0) return true;
    }
    return is_fa_set((const unsigned char *)data, len);
}
