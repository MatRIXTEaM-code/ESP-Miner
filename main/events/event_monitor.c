#include "event_monitor.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "event_log.h"
#include "daily_log.h"
#include "global_state.h"
#include "nvs_config.h"
#include "vcore.h"

static const char *TAG = "event_mon";

#define SAMPLE_MS 5000
#define SAMPLES_PER_MIN 12

/* Efficiency drift tuning */
#define EFF_WARMUP_S 1800        /* learn nothing until the miner has settled for 30 minutes */
#define EFF_ALPHA 0.0083f        /* one sample a minute, about a 2 hour memory */
#define EFF_WARN_RATIO 1.10f     /* 10% worse than usual ... */
#define EFF_CLEAR_RATIO 1.05f    /* ... until back within 5% */
#define EFF_WARN_SAMPLES 3       /* ... for 3 minutes in a row */
#define EFF_REBASE_MIN 30        /* still different after 30 minutes: that is the new normal */

static GlobalState *GS;
static volatile bool s_reset_baseline;

void event_monitor_reset_baseline(void) { s_reset_baseline = true; }

static const char *reset_reason_text(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "crash (panic)";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:       return "watchdog";
        case ESP_RST_BROWNOUT:  return "brownout (power dip)";
        case ESP_RST_EXT:       return "reset button";
        default:                return "other";
    }
}

/* A condition that must hold for a number of samples before it is reported, and is reported once. */
typedef struct {
    int count;
    bool active;
} watch_t;

/* Returns +1 when it just turned active, -1 when it just cleared, 0 otherwise. */
static int watch_update(watch_t *w, bool condition, int samples_needed)
{
    if (condition) {
        if (w->count < 1000000) {
            w->count++;
        }
        if (!w->active && w->count >= samples_needed) {
            w->active = true;
            return 1;
        }
    } else {
        w->count = 0;
        if (w->active) {
            w->active = false;
            return -1;
        }
    }
    return 0;
}

static void monitor_task(void *arg)
{
    (void) arg;
    SystemModule *sys = &GS->SYSTEM_MODULE;
    PowerManagementModule *pm = &GS->POWER_MANAGEMENT_MODULE;

    event_log_add(EVENT_INFO, "Miner started (%s)", reset_reason_text(esp_reset_reason()));
    daily_log_report_storage();
    {
        char *sha = nvs_config_get_string(NVS_CONFIG_LAST_FW_SHA256);
        if (sha && sha[0]) {
            event_log_add(EVENT_INFO, "Last uploaded firmware SHA-256 %s", sha);
        }
        free(sha);
    }

    /* previous states: start from the current ones so nothing is reported at boot */
    bool prev_connected = sys->is_connected;
    bool prev_pool_down = sys->pools_unavailable;
    bool prev_fallback = sys->is_using_fallback;
    bool prev_wifi_backup = sys->wifi_on_backup;
    bool prev_overheat = sys->overheat_mode;
    bool prev_hw_fault = sys->hardware_fault;
    bool prev_paused = sys->mining_paused;
    uint16_t prev_power_fault = sys->power_fault;

    watch_t w_pool_slow = {0};
    watch_t w_temp = {0}, w_vr = {0}, w_fan = {0}, w_power_zero = {0}, w_power_high = {0}, w_hash_zero = {0};

    /* efficiency */
    float eff_ema = 0;
    bool eff_have_baseline = false;
    int eff_bad_samples = 0;
    bool eff_drift_active = false;
    int eff_drift_minutes = 0;
    int tick = 0;

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
        tick++;
        uint32_t uptime = (uint32_t) sys->uptime_seconds;

        /* ---- state changes ---- */
        if (sys->is_connected != prev_connected) {
            prev_connected = sys->is_connected;
            event_log_add(prev_connected ? EVENT_INFO : EVENT_WARN, prev_connected ? "Wi-Fi connected" : "Wi-Fi connection lost");
        }
        if (sys->pools_unavailable != prev_pool_down) {
            prev_pool_down = sys->pools_unavailable;
            if (prev_pool_down) {
                event_log_add(EVENT_WARN, "No pool reachable");
            } else {
                event_log_add(EVENT_INFO, "Pool connected: %s", sys->pool_connection_info);
            }
        }
        if (sys->wifi_on_backup != prev_wifi_backup) {
            prev_wifi_backup = sys->wifi_on_backup;
            event_log_add(EVENT_WARN, prev_wifi_backup ? "Main Wi-Fi not reachable: trying the backup network" : "Trying the main Wi-Fi network again");
        }

        if (sys->is_using_fallback != prev_fallback) {
            prev_fallback = sys->is_using_fallback;
            event_log_add(prev_fallback ? EVENT_WARN : EVENT_INFO, prev_fallback ? "Switched to the fallback pool" : "Back on the primary pool");
        }
        if (sys->overheat_mode != prev_overheat) {
            prev_overheat = sys->overheat_mode;
            event_log_add(prev_overheat ? EVENT_ERROR : EVENT_INFO, prev_overheat ? "Overheat protection triggered" : "Overheat protection cleared");
        }
        if (sys->hardware_fault != prev_hw_fault) {
            prev_hw_fault = sys->hardware_fault;
            if (prev_hw_fault) {
                event_log_add(EVENT_ERROR, "Hardware fault: %s", sys->hardware_fault_msg);
            } else {
                event_log_add(EVENT_INFO, "Hardware fault cleared");
            }
        }
        if (sys->power_fault != prev_power_fault) {
            prev_power_fault = sys->power_fault;
            if (prev_power_fault > 0) {
                event_log_add(EVENT_ERROR, "Power fault: %s", VCORE_get_fault_string(GS));
            } else {
                event_log_add(EVENT_INFO, "Power fault cleared");
            }
        }
        if (sys->mining_paused != prev_paused) {
            prev_paused = sys->mining_paused;
            event_log_add(EVENT_INFO, prev_paused ? "Mining paused" : "Mining resumed");
        }

        if (uptime < 60) {
            continue; /* let sensors settle before judging them */
        }

        /* ---- sensor sanity ---- */
        int r;
        r = watch_update(&w_temp, pm->chip_temp_avg <= 0.0f || pm->chip_temp_avg > 120.0f, 3);
        if (r > 0) event_log_add(EVENT_ERROR, "ASIC temperature reading looks wrong (%.1f C)", (double) pm->chip_temp_avg);
        if (r < 0) event_log_add(EVENT_INFO, "ASIC temperature reading is plausible again");

        r = watch_update(&w_vr, pm->vr_temp > 130.0f, 3);
        if (r > 0) event_log_add(EVENT_ERROR, "Regulator temperature reading looks wrong (%.1f C)", (double) pm->vr_temp);
        if (r < 0) event_log_add(EVENT_INFO, "Regulator temperature reading is plausible again");

        r = watch_update(&w_fan, pm->fan_perc >= 30.0f && pm->fan_rpm == 0, SAMPLES_PER_MIN);
        if (r > 0) event_log_add(EVENT_WARN, "Fan 1 reports 0 rpm while set to %.0f%%", (double) pm->fan_perc);
        if (r < 0) event_log_add(EVENT_INFO, "Fan 1 is turning again");

        r = watch_update(&w_pool_slow, !sys->pools_unavailable && sys->response_time > 800.0f, SAMPLES_PER_MIN * 5);
        if (r > 0) event_log_add(EVENT_WARN, "Pool responses are slow (%.0f ms for 5 minutes)", (double) sys->response_time);
        if (r < 0) event_log_add(EVENT_INFO, "Pool responses are normal again");

        bool hashing = sys->hashrate_1m > 100.0f && !sys->mining_paused;
        r = watch_update(&w_power_zero, hashing && uptime > 300 && pm->power < 0.5f, SAMPLES_PER_MIN);
        if (r > 0) event_log_add(EVENT_WARN, "Power reading is zero while hashing (sensor problem?)");
        if (r < 0) event_log_add(EVENT_INFO, "Power reading is back");

        float max_w = (float) GS->DEVICE_CONFIG.family.max_power;
        r = watch_update(&w_power_high, max_w > 0 && pm->power > max_w * 1.5f, 3);
        if (r > 0) event_log_add(EVENT_WARN, "Power reading %.1f W is far above the rated %.0f W", (double) pm->power, (double) max_w);
        if (r < 0) event_log_add(EVENT_INFO, "Power reading is back in range");

        r = watch_update(&w_hash_zero, uptime > 600 && !sys->mining_paused && !sys->pools_unavailable && sys->hashrate_1m < 1.0f,
                         SAMPLES_PER_MIN * 5);
        if (r > 0) event_log_add(EVENT_WARN, "Hashrate has been zero for 5 minutes");
        if (r < 0) event_log_add(EVENT_INFO, "Hashing again");

        /* ---- efficiency drift (one sample a minute) ---- */
        if (s_reset_baseline) {
            s_reset_baseline = false;
            eff_have_baseline = false;
            eff_bad_samples = 0;
            eff_drift_active = false;
            eff_drift_minutes = 0;
        }
        if (tick % SAMPLES_PER_MIN == 0) {
            daily_log_tick(GS);
            bool steady = !sys->mining_paused && !sys->overheat_mode && sys->hashrate_10m > 100.0f && pm->power > 1.0f;
            if (steady && uptime > EFF_WARMUP_S) {
                float eff = pm->power / (sys->hashrate_10m / 1000.0f); /* J/TH */
                if (!eff_have_baseline) {
                    eff_ema = eff;
                    eff_have_baseline = true;
                    ESP_LOGI(TAG, "efficiency baseline %.2f J/TH", (double) eff_ema);
                } else if (eff > eff_ema * EFF_WARN_RATIO) {
                    eff_bad_samples++;
                    if (!eff_drift_active && eff_bad_samples >= EFF_WARN_SAMPLES) {
                        eff_drift_active = true;
                        eff_drift_minutes = 0;
                        event_log_add(EVENT_WARN, "Efficiency is %.0f%% worse than usual (%.1f J/TH, usual %.1f)",
                                      (double) ((eff / eff_ema - 1.0f) * 100.0f), (double) eff, (double) eff_ema);
                    }
                    if (eff_drift_active && ++eff_drift_minutes >= EFF_REBASE_MIN) {
                        event_log_add(EVENT_INFO, "Efficiency now %.1f J/TH, treating that as the new normal", (double) eff);
                        eff_ema = eff;
                        eff_drift_active = false;
                        eff_bad_samples = 0;
                    }
                } else {
                    eff_bad_samples = 0;
                    if (eff_drift_active && eff < eff_ema * EFF_CLEAR_RATIO) {
                        eff_drift_active = false;
                        event_log_add(EVENT_INFO, "Efficiency back to normal (%.1f J/TH)", (double) eff);
                    }
                    if (!eff_drift_active) {
                        eff_ema += EFF_ALPHA * (eff - eff_ema); /* only learn while things look normal */
                    }
                }
            }
        }
    }
}

void event_monitor_start(GlobalState *global_state)
{
    GS = global_state;
    event_log_init();
    if (xTaskCreate(monitor_task, "event_mon", 4096, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not start task");
    }
}
