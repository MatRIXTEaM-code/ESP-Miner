#include "automation.h"

#include <time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "alerts/alert_rules.h"
#include "automation_rules.h"
#include "events/event_log.h"
#include "nvs_config.h"

static const char *TAG = "automation";

#define TICK_MS 5000
#define GOV_EVERY_TICKS 3        /* governor looks every 15 s */
#define GOV_STEP_MHZ 25.0f
#define GOV_FLOOR_RATIO 0.6f     /* never cut below 60 % of the frequency you set */
#define CLOCK_VALID_AFTER 1735689600

static GlobalState *s_gs;
static auto_hang_t s_hang;
static int s_gov_hot;

bool automation_eco_active(void) { return nvs_config_get_bool(NVS_CONFIG_AUTO_ECO_ACTIVE); }
bool automation_governor_active(void) { return nvs_config_get_float(NVS_CONFIG_AUTO_GOV_BF) > 0.0f; }

static void hang_tick(void)
{
    if (!nvs_config_get_bool(NVS_CONFIG_AUTO_HANG_EN)) {
        s_hang.primed = false;
        return;
    }
    SystemModule *sys = &s_gs->SYSTEM_MODULE;
    int minutes = nvs_config_get_u16(NVS_CONFIG_AUTO_HANG_MIN);
    if (minutes < 5) { minutes = 5; }
    if (minutes > 240) { minutes = 240; }
    int64_t now_s = esp_timer_get_time() / 1000000;
    bool should_work = sys->is_connected && !sys->mining_paused;
    if (auto_hang_check(&s_hang, sys->shares_accepted, now_s, should_work, minutes)) {
        event_log_add(EVENT_ERROR, "No new shares for %d minutes. Restarting to recover.", minutes);
        vTaskDelay(pdMS_TO_TICKS(8000)); /* give alerts a chance to send first */
        esp_restart();
    }
}

static void eco_tick(void)
{
    bool enabled = nvs_config_get_bool(NVS_CONFIG_AUTO_ECO_EN);
    bool active = nvs_config_get_bool(NVS_CONFIG_AUTO_ECO_ACTIVE);
    bool clock_ok = time(NULL) >= CLOCK_VALID_AFTER;

    bool in_window = false;
    if (enabled && clock_ok) {
        struct tm t;
        time_t now = time(NULL);
        localtime_r(&now, &t);
        in_window = alert_rule_in_quiet(t.tm_hour * 60 + t.tm_min,
                                        nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_START),
                                        nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_END));
    }

    if (in_window && !active) {
        float ef = nvs_config_get_float(NVS_CONFIG_AUTO_ECO_FREQ);
        uint16_t ev = nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_VOLT);
        float bf = nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY);
        uint16_t bv = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
        if ((ef <= 0.0f && ev == 0) || bf <= 0.0f || bv == 0) {
            return;
        }
        float tf = ef > 0.0f ? auto_eco_freq(bf, ef) : bf;
        uint16_t tv = ev > 0 ? auto_eco_volt(bv, ev) : bv;
        /* Remember the normal values first, so a restart in the middle can still restore them. */
        nvs_config_set_float(NVS_CONFIG_AUTO_ECO_BF, bf);
        nvs_config_set_u16(NVS_CONFIG_AUTO_ECO_BV, bv);
        nvs_config_set_bool(NVS_CONFIG_AUTO_ECO_ACTIVE, true);
        if (tf != bf) { nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, tf); }
        if (tv != bv) { nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, tv); }
        event_log_add(EVENT_INFO, "Eco window started: %.0f MHz, %u mV", tf, tv);
    } else if (!in_window && active && (!enabled || clock_ok)) {
        float bf = nvs_config_get_float(NVS_CONFIG_AUTO_ECO_BF);
        uint16_t bv = nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_BV);
        if (bf > 0.0f) { nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, bf); }
        if (bv > 0) { nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, bv); }
        nvs_config_set_bool(NVS_CONFIG_AUTO_ECO_ACTIVE, false);
        event_log_add(EVENT_INFO, "Eco window ended: back to %.0f MHz, %u mV", bf, bv);
    }
}

static void governor_tick(void)
{
    float saved = nvs_config_get_float(NVS_CONFIG_AUTO_GOV_BF);
    float cur = nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY);
    bool gov_en = nvs_config_get_bool(NVS_CONFIG_AUTO_GOV_EN);
    bool cap_en = nvs_config_get_bool(NVS_CONFIG_AUTO_CAP_EN);
    float cap_w = (float) nvs_config_get_u16(NVS_CONFIG_AUTO_CAP_W);
    if (cap_w < 5.0f) { cap_en = false; }
    bool enabled = gov_en || cap_en;

    if (!enabled || nvs_config_get_bool(NVS_CONFIG_AUTO_ECO_ACTIVE)) {
        if (!enabled && saved > 0.0f) {
            nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, saved);
            nvs_config_set_float(NVS_CONFIG_AUTO_GOV_BF, 0.0f);
            event_log_add(EVENT_INFO, "Thermal governor / power cap off: back to %.0f MHz", saved);
        }
        s_gov_hot = 0;
        return;
    }
    float temp = s_gs->POWER_MANAGEMENT_MODULE.chip_temp_avg;
    float power = s_gs->POWER_MANAGEMENT_MODULE.power;
    if (cur <= 0.0f || (gov_en && temp <= 0.0f && !cap_en)) {
        return;
    }
    float limit = (float) nvs_config_get_u16(NVS_CONFIG_AUTO_GOV_TEMP);
    if (limit < 55.0f) { limit = 55.0f; }
    if (limit > 80.0f) { limit = 80.0f; }

    bool hot = gov_en && temp > limit;
    bool over_cap = cap_en && power > cap_w;
    bool temp_ok = !gov_en || temp < limit - 6.0f;
    bool cap_ok = !cap_en || power < cap_w * 0.93f;

    float base = saved > 0.0f ? saved : cur;
    if (cur > base) {   /* you raised it yourself: that is the new normal */
        base = cur;
        if (saved > 0.0f) { nvs_config_set_float(NVS_CONFIG_AUTO_GOV_BF, 0.0f); }
    }
    float next = auto_limit_next(cur, base, hot || over_cap, temp_ok && cap_ok, GOV_STEP_MHZ, base * GOV_FLOOR_RATIO, &s_gov_hot);
    if (next < cur) {
        if (nvs_config_get_float(NVS_CONFIG_AUTO_GOV_BF) != base) {
            nvs_config_set_float(NVS_CONFIG_AUTO_GOV_BF, base);
        }
        nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, next);
        if (over_cap && !hot) {
            event_log_add(EVENT_WARN, "Power cap: %.1f W is over %.0f W, lowered to %.0f MHz", power, cap_w, next);
        } else {
            event_log_add(EVENT_WARN, "Thermal governor: chip at %.1f C, lowered to %.0f MHz", temp, next);
        }
    } else if (next > cur) {
        nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, next);
        if (next >= base) {
            nvs_config_set_float(NVS_CONFIG_AUTO_GOV_BF, 0.0f);
            event_log_add(EVENT_INFO, "Back to %.0f MHz (temperature and power are fine)", next);
        }
    }
}

static void automation_task(void *arg)
{
    int tick = 0;
    vTaskDelay(pdMS_TO_TICKS(30000)); /* let the miner settle after boot */
    while (1) {
        hang_tick();
        eco_tick();
        if (++tick % GOV_EVERY_TICKS == 0) {
            governor_tick();
        }
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

void automation_start(GlobalState *global_state)
{
    s_gs = global_state;
    if (xTaskCreate(automation_task, "automation", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not start automation task");
    }
}
