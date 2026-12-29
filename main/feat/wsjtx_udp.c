/* F01, F49: see wsjtx_udp.h. Two tasks, stacks and queue in PSRAM. They read
 * the log but write no flash (a PSRAM stack must not): the settings setters
 * they use only mark a value for the settings task. Phantom stations never go
 * out: nothing is sent while the FT8 simulation is on, and a contact of the
 * simulation stays marked in the log (ADIF_SIM_FIELD). */
#include "wsjtx_udp.h"
#include "wsjtx_msg.h"
#include "wsjtx_adif.h"
#include "adif_log.h"
#include "wifi.h"
#include "cat.h"
#include "ft8_test.h"
#include "settings.h"
#include "psram_task.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "lwip/sockets.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/ip4.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *TAG = "wsjtx_udp";

#define NVS_PART "user_nvs"
#define NVS_NS   "wsjtx"
#define QLEN     64              /* one busy FT8 slot */
#define LATE_MS  5000            /* look for waiting contacts this often */
#define PACE_MS  500             /* between two contacts: the receiver writes each one */

typedef struct {
    bool is_qso;
    int snr, df, dt_ms;
    uint32_t ms_of_day;
    char mode[2];
    char text[384];              /* decode text, or the ADIF record */
} item_t;

static QueueHandle_t s_q;
static volatile uint32_t s_ip;   /* network order; 0 = off */
static volatile uint16_t s_port = 2237;
static TaskHandle_t s_log_task;
static volatile wsjtx_wait_t s_wait;   /* why contacts wait; for the screens */

static bool live(void) { return s_q && s_ip && !settings_get_sim_mode_en(); }

void wsjtx_udp_decode(const char *text, int snr_db, int df_hz,
                      int64_t utc_sec, int dt_ms)
{
    ft8_op_mode_t m = ft8_op_mode_get();
    if (!live() || !text || m == FT8_OP_MODE_JS8) return;   /* WSJT-X has no JS8 */
    item_t it = { .snr = snr_db, .df = df_hz, .dt_ms = dt_ms,
                  .ms_of_day = (uint32_t)(utc_sec % 86400) * 1000u };
    strcpy(it.mode, m == FT8_OP_MODE_FT4 ? "+" : "~");
    snprintf(it.text, sizeof it.text, "%s", text);
    xQueueSend(s_q, &it, 0);
}

static bool send_to(int sock, const uint8_t *b, size_t n)
{
    if (!n) return false;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(s_port),
                             .sin_addr.s_addr = s_ip };
    return sendto(sock, b, n, 0, (struct sockaddr *)&a, sizeof a) == (int)n;
}

static void task(void *arg)
{
    static EXT_RAM_BSS_ATTR item_t it;
    static EXT_RAM_BSS_ATTR uint8_t dg[1024];
    int sock = -1;
    int64_t last_status = 0;
    uint32_t last_dial = 0;
    for (;;) {
        bool have = xQueueReceive(s_q, &it, pdMS_TO_TICKS(1000)) == pdTRUE;
        if (!s_ip) continue;
        if (sock < 0 && (sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) < 0) continue;

        /* Heartbeat and status every 15 s, and at once on a new dial: the
         * receiver takes the band of a decode from the last status. */
        uint32_t dial = cat_get_frequency();
        int64_t now = esp_timer_get_time();
        if (now - last_status >= 15000000 || dial != last_dial) {
            char call[16], grid[8];
            settings_get_my_callsign(call, sizeof call);
            settings_get_my_grid(grid, sizeof grid);
            send_to(sock, dg, wsjtx_msg_heartbeat(dg, sizeof dg, esp_app_get_description()->version));
            send_to(sock, dg, wsjtx_msg_status(dg, sizeof dg, dial,
                    ft8_op_mode_get() == FT8_OP_MODE_FT4 ? "FT4" : "FT8", call, grid));
            last_status = now;
            last_dial = dial;
        }
        if (!have) continue;
        send_to(sock, dg, it.is_qso
                ? wsjtx_msg_logged_adif(dg, sizeof dg, it.text)
                : wsjtx_msg_decode(dg, sizeof dg, it.ms_of_day, it.snr,
                                   it.dt_ms / 1000.0, (uint32_t)it.df, it.mode, it.text));
    }
}

/* One echo request, up to a second for the answer. */
static bool ping_once(uint32_t ip)
{
    static uint16_t seq;
    const uint16_t id = 0x5141;
    int s = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (s < 0) return false;
    struct timeval tv = { .tv_sec = 1 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct { struct icmp_echo_hdr h; char data[16]; } p = { 0 };
    ICMPH_TYPE_SET(&p.h, ICMP_ECHO);
    p.h.id = htons(id);
    p.h.seqno = htons(++seq);
    memcpy(p.data, "QRP-Atlas ping", 14);
    p.h.chksum = inet_chksum(&p, sizeof p);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = ip };
    bool ok = false;
    if (sendto(s, &p, sizeof p, 0, (struct sockaddr *)&a, sizeof a) == (int)sizeof p) {
        const int64_t end = esp_timer_get_time() + 1000000;
        uint8_t r[96];
        while (!ok && esp_timer_get_time() < end) {   /* other ICMP may arrive first */
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int n = recvfrom(s, r, sizeof r, 0, (struct sockaddr *)&from, &fl);
            if (n < 0) break;
            int hl = (r[0] & 0x0f) * 4;               /* the IP header comes first */
            if (from.sin_addr.s_addr != ip || n < hl + (int)sizeof(struct icmp_echo_hdr)) continue;
            struct icmp_echo_hdr e;
            memcpy(&e, r + hl, sizeof e);
            ok = ICMPH_TYPE(&e) == ICMP_ER && e.id == htons(id) && e.seqno == htons(seq);
        }
    }
    close(s);
    return ok;
}

/* UDP gives no receipt, so a contact sent to a PC that is off is gone. A ping
 * tells us that the PC is up. Many PCs never answer one (the Windows firewall),
 * so it only counts after this host has answered at least once. */
static bool host_is_up(uint32_t ip)
{
    uint8_t f = settings_get_wsjtx_flags();
    if (f & WSJTX_FLAG_NO_PING) return true;
    if (ping_once(ip) || ping_once(ip)) {
        if (!(f & WSJTX_FLAG_PING_SEEN) && ip == s_ip) {
            settings_set_wsjtx_flags(settings_get_wsjtx_flags() | WSJTX_FLAG_PING_SEEN);
            ESP_LOGI(TAG, "the host answers ping: contacts wait when it does not");
        }
        return true;
    }
    return !(f & WSJTX_FLAG_PING_SEEN);
}

void wsjtx_udp_contact_logged(void)
{
    if (s_log_task) xTaskNotifyGive(s_log_task);
}

/* F49: every contact goes out from the log, a new one and one that waited for
 * the WiFi alike. The log keeps a cursor, so this survives a restart. */
static void log_task(void *arg)
{
    (void)arg;
    static EXT_RAM_BSS_ATTR char rec[1024], adif[512];
    static EXT_RAM_BSS_ATTR uint8_t dg[1024];
    int sock = -1, sent = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LATE_MS));
        for (;;) {
            const uint32_t ip = s_ip;
            wsjtx_wait_t why = !ip ? WSJTX_WAIT_OFF
                             : adif_log_udp_waiting() == 0 ? WSJTX_WAIT_NONE
                             : settings_get_sim_mode_en() ? WSJTX_WAIT_SIM
                             : !wifi_is_connected() ? WSJTX_WAIT_WIFI
                             : !host_is_up(ip) ? WSJTX_WAIT_PING : WSJTX_WAIT_SENDING;
            if (why != s_wait && why != WSJTX_WAIT_SENDING && why > WSJTX_WAIT_NONE)
                ESP_LOGI(TAG, "%d contact(s) wait: %s", adif_log_udp_waiting(), wsjtx_udp_wait_text(why));
            s_wait = why;
            if (why != WSJTX_WAIT_SENDING) break;
            if (sock < 0 && (sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) < 0) break;
            /* A changed host has a new cursor: do not take for the old one. */
            if (ip != s_ip || !adif_log_udp_take(rec, sizeof rec)) break;
            if (adif_log_is_practice(rec) || !wsjtx_adif_short(adif, sizeof adif, rec)) continue;
            size_t n = wsjtx_msg_logged_adif(dg, sizeof dg, adif);
            /* The cursor is past this one, so it stays here until the network
             * takes it. An error means that it did not go out. */
            bool ok = false;
            while (s_ip == ip && !(ok = send_to(sock, dg, n))) vTaskDelay(pdMS_TO_TICKS(2000));
            char call[16] = "";
            adif_log_extract_field(rec, "CALL", call, sizeof call);
            if (ok) ESP_LOGI(TAG, "contact %s sent (%d since start, %d wait)", call, ++sent, adif_log_udp_waiting());
            else    ESP_LOGW(TAG, "contact %s not sent: the host was changed", call);
            vTaskDelay(pdMS_TO_TICKS(PACE_MS));
        }
    }
}

const char *wsjtx_udp_wait_text(wsjtx_wait_t w)
{
    switch (w) {
    case WSJTX_WAIT_OFF:  return "off";
    case WSJTX_WAIT_SIM:  return "FT8 simulation is on";
    case WSJTX_WAIT_WIFI: return "no WiFi";
    case WSJTX_WAIT_PING: return "PC does not answer ping";
    case WSJTX_WAIT_SENDING: return "sending";
    default:              return "";
    }
}

int wsjtx_udp_waiting(wsjtx_wait_t *why)
{
    int n = s_ip ? adif_log_udp_waiting() : 0;
    if (why) *why = !s_ip ? WSJTX_WAIT_OFF : n ? s_wait : WSJTX_WAIT_NONE;
    return n;
}

bool wsjtx_udp_ping_check(void) { return !(settings_get_wsjtx_flags() & WSJTX_FLAG_NO_PING); }

void wsjtx_udp_set_ping_check(bool on)
{
    uint8_t f = settings_get_wsjtx_flags();
    settings_set_wsjtx_flags(on ? f & ~WSJTX_FLAG_NO_PING : f | WSJTX_FLAG_NO_PING);
    wsjtx_udp_contact_logged();      /* look now, not in 5 s */
}

const char *wsjtx_udp_send_record(const char *raw)
{
    if (!s_ip) return "No address set for WSJT-X UDP";
    if (!wifi_is_connected()) return "No WiFi";
    if (settings_get_sim_mode_en()) return "The FT8 simulation is on";
    if (adif_log_is_practice(raw)) return "This is a practice contact";
    item_t it = { .is_qso = true };
    if (!wsjtx_adif_short(it.text, sizeof it.text, raw)) return "This record cannot be sent";
    if (!s_q || xQueueSend(s_q, &it, 0) != pdTRUE) return "Busy - try again";
    return NULL;
}

static bool apply(const char *host, int port, bool boot)
{
    uint32_t ip = 0;
    if (host && host[0]) {
        ip = inet_addr(host);
        if (ip == INADDR_NONE || port < 1 || port > 65535) return false;
        s_port = (uint16_t)port;
    }
    if (ip != s_ip && !boot) {
        /* A new address gets the contacts from now on, not the whole log, and
         * its answers to ping are its own. Off while that changes: the sender
         * must not take an old contact for the new address. */
        s_ip = 0;
        settings_set_wsjtx_sent_n((uint32_t)adif_log_count());
        settings_set_wsjtx_flags(settings_get_wsjtx_flags() & ~WSJTX_FLAG_PING_SEEN);
    }
    s_ip = ip;
    return true;
}

void wsjtx_udp_get(char *host, size_t host_sz, int *port)
{
    struct in_addr a = { .s_addr = s_ip };
    snprintf(host, host_sz, "%s", s_ip ? inet_ntoa(a) : "");
    *port = s_port;
}

bool wsjtx_udp_set(const char *host, int port)
{
    if (!apply(host, port, false)) return false;
    nvs_handle_t h;
    if (nvs_open_from_partition(NVS_PART, NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "host", host ? host : "");
        nvs_set_u16(h, "port", s_port);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "%s %s:%d", s_ip ? "sending to" : "off", s_ip ? host : "-", s_port);
    return true;
}

void wsjtx_udp_init(void)
{
    nvs_handle_t h;
    if (nvs_open_from_partition(NVS_PART, NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        char host[16] = "";
        size_t len = sizeof host;
        uint16_t port = 2237;
        nvs_get_u16(h, "port", &port);
        if (nvs_get_str(h, "host", host, &len) == ESP_OK) apply(host, port, true);
        nvs_close(h);
    }
    /* F49: never set (an update), or past the end of the log: only what is
     * logged from now on. */
    uint32_t n = (uint32_t)adif_log_count();
    if (settings_get_wsjtx_sent_n() > n) settings_set_wsjtx_sent_n(n);
    /* ⛔ The first ft8_op_mode_get() of a boot loads the whole qmx_settings_t
     * on the CALLER'S stack. The task here was that caller and overflowed
     * 4 KB in a boot loop (bench1, 2026-12-12). Load it from app init. */
    (void)ft8_op_mode_get();
    s_q = xQueueCreateWithCaps(QLEN, sizeof(item_t), MALLOC_CAP_SPIRAM);
    if (!s_q || !psram_task_create(task, "wsjtx_udp", 8192, NULL, 2, tskNO_AFFINITY))
        ESP_LOGE(TAG, "not started");
    s_log_task = psram_task_create(log_task, "wsjtx_log", 8192, NULL, 2, tskNO_AFFINITY);
    if (!s_log_task) ESP_LOGE(TAG, "contact sender not started");
}
