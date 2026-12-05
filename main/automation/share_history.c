#include "share_history.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static GlobalState *s_gs;
static share_history_entry_t s_ring[SHARE_HISTORY_LEN];
static volatile size_t s_count;   /* entries stored, capped at LEN */
static volatile size_t s_head;    /* next write position */

static uint16_t clamp16(uint64_t v) { return v > 65535 ? 65535 : (uint16_t) v; }

static void history_task(void *arg)
{
    uint64_t last_acc = 0, last_rej = 0;
    bool primed = false;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(60000));
        SystemModule *sys = &s_gs->SYSTEM_MODULE;
        uint64_t acc = sys->shares_accepted, rej = sys->shares_rejected;
        if (!primed || acc < last_acc || rej < last_rej) {   /* first sample, or counters were reset */
            last_acc = acc;
            last_rej = rej;
            primed = true;
            continue;
        }
        share_history_entry_t e = {
            .accepted = clamp16(acc - last_acc),
            .rejected = clamp16(rej - last_rej),
            .ghs = clamp16((uint64_t) (sys->hashrate_1m > 0 ? sys->hashrate_1m : 0)),
        };
        last_acc = acc;
        last_rej = rej;
        s_ring[s_head] = e;
        s_head = (s_head + 1) % SHARE_HISTORY_LEN;
        if (s_count < SHARE_HISTORY_LEN) { s_count++; }
    }
}

size_t share_history_copy(share_history_entry_t *out, size_t max)
{
    size_t n = s_count, head = s_head;
    if (n > max) { n = max; }
    size_t start = (head + SHARE_HISTORY_LEN - n) % SHARE_HISTORY_LEN;
    for (size_t i = 0; i < n; i++) {
        out[i] = s_ring[(start + i) % SHARE_HISTORY_LEN];
    }
    return n;
}

void share_history_start(GlobalState *global_state)
{
    s_gs = global_state;
    if (xTaskCreate(history_task, "share_hist", 2560, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE("share_history", "could not start task");
    }
}
