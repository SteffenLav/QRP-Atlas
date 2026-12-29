#pragma once
/* F01: send decodes and logged QSOs as WSJT-X UDP datagrams to one host
 * (GridTracker, JTAlert, N1MM and others). Off until a host is set:
 *   {"action":"wsjtx_udp","host":"192.168.1.20","port":2237}
 * The host is an IPv4 address; "" turns it off. Nothing is received. */
#include <stdbool.h>
#include <stdint.h>
#include "adif_log.h"

void wsjtx_udp_init(void);                      /* from app init (internal stack) */
void wsjtx_udp_get(char *host, size_t host_sz, int *port);
bool wsjtx_udp_set(const char *host, int port); /* false = not an IPv4 address */

/* Only queues: cheap, never blocks, safe from the decode task. */
void wsjtx_udp_decode(const char *text, int snr_db, int df_hz,
                      int64_t utc_sec, int dt_ms);

/* F49. Contacts are sent from the QSO log, in order, when the WiFi is up and
 * the PC answers ping. Until then they wait; a restart does not lose them. */
typedef enum {
    WSJTX_WAIT_OFF, WSJTX_WAIT_NONE, WSJTX_WAIT_SIM, WSJTX_WAIT_WIFI,
    WSJTX_WAIT_PING, WSJTX_WAIT_SENDING,
} wsjtx_wait_t;
void        wsjtx_udp_contact_logged(void);          /* a record was added: look now */
int         wsjtx_udp_waiting(wsjtx_wait_t *why);    /* how many wait, and for what */
const char *wsjtx_udp_wait_text(wsjtx_wait_t w);
bool        wsjtx_udp_ping_check(void);
void        wsjtx_udp_set_ping_check(bool on);
/* Send one log record now, sent before or not. NULL = queued, else the reason. */
const char *wsjtx_udp_send_record(const char *raw);
