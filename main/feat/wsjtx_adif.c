/* F49: see wsjtx_adif.h. */
#include "wsjtx_adif.h"
#include "adif_log.h"
#include <stdio.h>
#include <string.h>

size_t wsjtx_adif_short(char *out, size_t cap, const char *rec)
{
    static const char *const F[] = {
        "CALL", "GRIDSQUARE", "MODE", "SUBMODE", "BAND", "FREQ", "QSO_DATE", "TIME_ON",
        "QSO_DATE_OFF", "TIME_OFF",               /* F50: only when a start was given */
        "RST_SENT", "RST_RCVD", "STATION_CALLSIGN", "MY_GRIDSQUARE",
    };
    size_t n = 0;
    char v[24];
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++) {
        if (!adif_log_extract_field(rec, F[i], v, sizeof v) || !v[0]) {
            if (i == 0) return 0;               /* no CALL: not a contact */
            continue;
        }
        int w = snprintf(out + n, cap - n, "<%s:%u>%s", F[i], (unsigned)strlen(v), v);
        if (w < 0 || (size_t)w >= cap - n) return 0;
        n += (size_t)w;
    }
    int w = snprintf(out + n, cap - n, "<EOR>\n");
    if (w < 0 || (size_t)w >= cap - n) return 0;
    return n + (size_t)w;
}
