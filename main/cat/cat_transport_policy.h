#pragma once
/* What an identified QDX may be SENT over CAT. Pure and host-tested:
 * test/cat_transport_policy_harness.c
 *
 * Applies ONLY to a radio identified as a QDX (cat_is_qdx()). A QMX, and a
 * radio whose VN; did not answer or did not parse, keep the unrestricted
 * path they have always had - this file changes nothing for them.
 *
 * Ported from Mark Hammond N8MH's QDX port (cat_transport_policy.c, M3/M6),
 * receive part only. The buffer length is authoritative; no NUL is assumed. */
#include <stdbool.h>
#include <stddef.h>

bool cat_transport_policy_qdx_allows(const void *data, size_t len);
