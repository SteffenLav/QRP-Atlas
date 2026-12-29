#pragma once
/* F49: the short record that goes out as WSJT-X UDP message 12, made from a
 * record of the QSO log. A log record can be 1 KB, a datagram takes less than
 * 640 characters of it. Pure C: test/adif_worked_cache_harness.c checks it.
 * Returns the length, 0 when there is no CALL or it does not fit. */
#include <stddef.h>

size_t wsjtx_adif_short(char *out, size_t cap, const char *rec);
