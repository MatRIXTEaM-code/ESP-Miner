#include "reboot_log.h"

#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"

#include "nvs_config.h"

#define NS "rebootlog"
#define KEY "log"
#define CLOCK_VALID_AFTER 1735689600 /* 2025-01-01 */

static const char *TAG = "reboot_log";

static size_t load(reboot_record_t *recs)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return 0;
    }
    size_t len = sizeof(reboot_record_t) * REBOOT_LOG_MAX;
    esp_err_t e = nvs_get_blob(h, KEY, recs, &len);
    nvs_close(h);
    if (e != ESP_OK || len % sizeof(reboot_record_t) != 0) {
        return 0;
    }
    return len / sizeof(reboot_record_t);
}

size_t reboot_log_read(reboot_record_t *out, size_t max)
{
    reboot_record_t recs[REBOOT_LOG_MAX];
    size_t n = load(recs);
    if (n > max) {
        memmove(recs, recs + (n - max), max * sizeof(reboot_record_t));
        n = max;
    }
    memcpy(out, recs, n * sizeof(reboot_record_t));
    return n;
}

void reboot_log_record_boot(void)
{
    reboot_record_t recs[REBOOT_LOG_MAX + 1];
    size_t n = load(recs);

    reboot_record_t r = {0};
    r.seq = n ? recs[n - 1].seq + 1 : 1;
    time_t now = time(NULL);
    r.time = now > CLOCK_VALID_AFTER ? (int64_t) now : 0;
    r.total_uptime_s = nvs_config_get_u64(NVS_CONFIG_TOTAL_UPTIME);
    r.reason = (uint8_t) esp_reset_reason();

    if (n >= REBOOT_LOG_MAX) {
        memmove(recs, recs + (n - REBOOT_LOG_MAX + 1), (REBOOT_LOG_MAX - 1) * sizeof(reboot_record_t));
        n = REBOOT_LOG_MAX - 1;
    }
    recs[n++] = r;

    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, KEY, recs, n * sizeof(reboot_record_t));
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "could not save boot record: %s", esp_err_to_name(e));
    }
}
