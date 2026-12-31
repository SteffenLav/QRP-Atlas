#include "spiffs_guard.h"

#include "esp_spiffs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "panic_hook.h"   // T138: a gc runs with the flash cache off

static const char *TAG = "spiffs_guard";
static SemaphoreHandle_t s_mx;

void spiffs_guard_init(void)
{
    if (!s_mx) s_mx = xSemaphoreCreateRecursiveMutex();
    if (!s_mx) ESP_LOGE(TAG, "no memory for the SPIFFS write guard");
}

// A missing mutex means init has not run: only one task exists then, so
// running unguarded cannot race anything (same reasoning as adif_log.c's s_lock).
void spiffs_guard_take(void) { if (s_mx) xSemaphoreTakeRecursive(s_mx, portMAX_DELAY); }
void spiffs_guard_give(void) { if (s_mx) xSemaphoreGiveRecursive(s_mx); }

// One esp_spiffs_gc() cleans CONFIG_SPIFFS_GC_MAX_RUNS (32) blocks at most, 480
// pages, and then reports "full" whatever is left to collect. An edit of a
// 248 KB log needs about 1060 pages, so on a partition that holds many deleted
// pages (the diag log rotates 128 KB at a time) every edit was refused with
// 500 KB really free (Gyula HA3HZ, 2026-12-30). So repeat while the space can
// be there. Host replay, tools/spiffs_host/edit.c, 240 edits per log size:
//   qso.adi 248 KB: 236 refused with one call, 0 with the repeat (max 5 calls)
//   qso.adi 298 KB: 240 refused with one call, 38 with the repeat
// The limit is there because more calls did not help the rest: 24 calls refused
// as many as 8, for three times the erases.
#define RESERVE_MAX_GC 8

// In the IDF tree, tools/patches/apply_spiffs_gc_prefer_dirty.ps1 (T265): while
// the first is set, the gc cleans the block with the most deleted pages instead
// of the oldest. Only here: every other gc keeps the stock wear levelling.
// Writers of the storage partition hold the guard, so nobody else's gc runs
// under the flag (except the pcal park, once, harmless).
extern volatile int qmx_spiffs_gc_prefer_dirty;
extern volatile int qmx_spiffs_gc_gained;   // free pages the last check gained

bool spiffs_guard_reserve(size_t need)
{
    const size_t want = need + SPIFFS_GUARD_MARGIN;
    esp_err_t r = ESP_FAIL;
    int calls = 0;
    qmx_spiffs_gc_prefer_dirty = 1;
    while (calls < RESERVE_MAX_GC) {
        panic_hook_crumb_enter("spiffs:reserve-gc");
        r = esp_spiffs_gc("storage", want);
        panic_hook_crumb_exit();
        calls++;
        if (r == ESP_OK) break;
        size_t total = 0, used = 0;
        if (esp_spiffs_info("storage", &total, &used) != ESP_OK ||
            used > total || total - used < want) break;   // really full
        // What is left is spread thin: cleaning costs as much as it gives.
        if (qmx_spiffs_gc_gained < 15) break;             // under one block
        vTaskDelay(1);
    }
    qmx_spiffs_gc_prefer_dirty = 0;
    if (r != ESP_OK)
        ESP_LOGW(TAG, "cannot guarantee %u B on storage (%s, %d gc) - write refused",
                 (unsigned)want, esp_err_to_name(r), calls);
    else if (calls > 1)
        ESP_LOGI(TAG, "%u B free after %d gc calls", (unsigned)want, calls);
    return r == ESP_OK;
}
