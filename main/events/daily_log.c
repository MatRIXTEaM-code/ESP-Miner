#include "daily_log.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"

#include "global_state.h"

#define NS "dailylog"
#define KEY "days"
#define CLOCK_VALID_AFTER 1735689600 /* 2025-01-01 */
#define FLUSH_EVERY_MIN 180

static const char *TAG = "daily_log";

static daily_record_t *s_recs; /* PSRAM: keeps about 2.5 KB of internal RAM free */
static size_t s_n;
static bool s_loaded;
static double s_hash_sum, s_power_sum;
static uint64_t s_prev_acc, s_prev_rej;
static bool s_have_prev;
static int s_since_flush;

static uint32_t local_day(void)
{
    time_t now = time(NULL);
    if (now < CLOCK_VALID_AFTER) {
        return 0;
    }
    struct tm tm;
    localtime_r(&now, &tm);
    /* days since 1970-01-01 of the local calendar date (no tm_gmtoff in this libc) */
    int64_t y = tm.tm_year + 1900 - (tm.tm_mon < 2);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t mp = (tm.tm_mon + 10) % 12;
    int64_t doy = (153 * mp + 2) / 5 + tm.tm_mday - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint32_t) (era * 146097 + doe - 719468);
}

static void load(void)
{
    s_loaded = true;
    s_recs = heap_caps_calloc(DAILY_LOG_MAX, sizeof(daily_record_t), MALLOC_CAP_SPIRAM);
    if (!s_recs) {
        s_recs = calloc(DAILY_LOG_MAX, sizeof(daily_record_t));
    }
    if (!s_recs) {
        ESP_LOGW(TAG, "no memory for the daily log");
        return;
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = DAILY_LOG_MAX * sizeof(daily_record_t);
    esp_err_t e = nvs_get_blob(h, KEY, s_recs, &len);
    nvs_close(h);
    if (e == ESP_OK && len % sizeof(daily_record_t) == 0) {
        s_n = len / sizeof(daily_record_t);
        /* continue today's totals: the stored averages become sums again */
        if (s_n) {
            daily_record_t *t = &s_recs[s_n - 1];
            s_hash_sum = (double) t->hash_avg * t->samples;
            s_power_sum = (double) t->power_avg * t->samples;
        }
    }
}

static void flush(void)
{
    s_since_flush = 0;
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, KEY, s_recs, s_n * sizeof(daily_record_t));
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "could not save daily log: %s", esp_err_to_name(e));
    }
}

void daily_log_tick(GlobalState *gs)
{
    uint32_t day = local_day();
    if (day == 0) {
        return;
    }
    if (!s_loaded) {
        load();
    }
    if (!s_recs) {
        return;
    }

    SystemModule *sys = &gs->SYSTEM_MODULE;
    PowerManagementModule *pm = &gs->POWER_MANAGEMENT_MODULE;

    bool new_day = (s_n == 0 || s_recs[s_n - 1].day != day);
    if (new_day) {
        if (s_n >= DAILY_LOG_MAX) {
            memmove(s_recs, s_recs + 1, (DAILY_LOG_MAX - 1) * sizeof(daily_record_t));
            s_n = DAILY_LOG_MAX - 1;
        }
        memset(&s_recs[s_n], 0, sizeof(daily_record_t));
        s_recs[s_n].day = day;
        s_n++;
        s_hash_sum = s_power_sum = 0;
    }
    daily_record_t *t = &s_recs[s_n - 1];

    /* shares: counters restart at 0 after a reboot, so a drop means "count from zero" */
    uint64_t acc = sys->shares_accepted, rej = sys->shares_rejected;
    if (s_have_prev) {
        t->accepted += (uint32_t) (acc >= s_prev_acc ? acc - s_prev_acc : acc);
        t->rejected += (uint32_t) (rej >= s_prev_rej ? rej - s_prev_rej : rej);
    }
    s_prev_acc = acc;
    s_prev_rej = rej;
    s_have_prev = true;

    s_hash_sum += sys->current_hashrate;
    s_power_sum += pm->power;
    if (t->samples < UINT16_MAX) {
        t->samples++;
    }
    t->hash_avg = (float) (s_hash_sum / t->samples);
    t->power_avg = (float) (s_power_sum / t->samples);
    if (pm->chip_temp_avg > t->temp_max) {
        t->temp_max = pm->chip_temp_avg;
    }
    if (t->up_min < 1440) {
        t->up_min++;
    }

    if (new_day || ++s_since_flush >= FLUSH_EVERY_MIN) {
        flush();
    }
}

size_t daily_log_read(daily_record_t *out, size_t max)
{
    if (!s_loaded) {
        load();
    }
    if (!s_recs) {
        return 0;
    }
    size_t n = s_n > max ? max : s_n;
    memcpy(out, s_recs + (s_n - n), n * sizeof(daily_record_t));
    return n;
}
