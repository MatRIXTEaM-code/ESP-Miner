#include "event_log.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define EVENT_RING 80
#define CLOCK_VALID_AFTER 1735689600 /* 2025-01-01, same rule as the OTP module */

static const char *TAG = "events";

/* RAM only: the log restarts empty at every boot, so it never wears the flash. */
static event_entry_t s_ring[EVENT_RING];
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;

void event_log_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
}

void event_log_add(event_level_t level, const char *fmt, ...)
{
    if (!s_lock) {
        return;
    }
    char msg[EVENT_MSG_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    time_t now = time(NULL);
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        return;
    }
    event_entry_t *e = &s_ring[s_next_id % EVENT_RING];
    e->id = s_next_id++;
    e->time = now >= CLOCK_VALID_AFTER ? (int64_t) now : 0;
    e->uptime_s = (uint32_t) (esp_timer_get_time() / 1000000);
    e->level = (uint8_t) level;
    strlcpy(e->msg, msg, sizeof(e->msg));
    xSemaphoreGive(s_lock);

    ESP_LOGI(TAG, "[%d] %s", (int) level, msg);
}

size_t event_log_read(uint32_t after_id, event_entry_t *out, size_t max, uint32_t *newest_id)
{
    size_t n = 0;
    if (newest_id) {
        *newest_id = 0;
    }
    if (!s_lock || !out || max == 0) {
        return 0;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        return 0;
    }
    uint32_t newest = s_next_id - 1;
    uint32_t oldest = newest >= EVENT_RING ? newest - EVENT_RING + 1 : 1;
    if (newest_id) {
        *newest_id = newest;
    }
    uint32_t first = after_id + 1 > oldest ? after_id + 1 : oldest;
    for (uint32_t id = first; id <= newest && n < max; id++) {
        out[n++] = s_ring[id % EVENT_RING];
    }
    xSemaphoreGive(s_lock);
    return n;
}
