#pragma once

#include <ctype.h>
#include <stdbool.h>

/* Is this a report an operator can have exchanged? Used by the log editor.
 *
 * Two families, and BOTH are accepted for every mode:
 *   dB    -07, +03            FT8, FT4, JS8, WSPR
 *   RS(T) 59, 559, 599        phone, CW, RTTY, PSK31, Olivia
 *         59+20               phone, dB over S9
 *
 * Until 2026-12-30 only the dB form passed, so a CW contact logged as 599
 * could be changed to -18 but not to 559 (Ralph DL1HR). The editor had been
 * written when FT8 was the only mode that logged.
 *
 * Not tied to the record's mode on purpose: which report belongs to a contact
 * is the operator's to say. This only refuses what is no report at all. */
static inline bool adif_rst_valid(const char *v)
{
    if (v[0] == '+' || v[0] == '-')
        return isdigit((unsigned char)v[1]) && isdigit((unsigned char)v[2]) && !v[3];
    if (v[0] < '1' || v[0] > '5' || v[1] < '1' || v[1] > '9') return false;
    if (!v[2]) return true;                                  /* 59 */
    if (v[2] >= '1' && v[2] <= '9') return !v[3];            /* 599 */
    return v[2] == '+' && isdigit((unsigned char)v[3]) &&    /* 59+20 */
           isdigit((unsigned char)v[4]) && !v[5];
}
