#include "alerts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "lwip/netdb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "alert_rules.h"
#include "events/event_log.h"
#include "global_state.h"
#include "nvs_config.h"

static const char *TAG = "alerts";

#define POLL_MS 5000
#define BATCH 16
#define CLOCK_VALID_AFTER 1735689600
#define SEND_GAP_MS 1500   /* stay under chat services' rate limits */
#define MAX_PER_POLL 6     /* a burst is folded into one summary message */

static GlobalState *s_gs;
static SemaphoreHandle_t s_send_lock;
static volatile int s_last_status = 0;
static volatile int64_t s_last_send_us = 0;
static volatile bool s_ever_sent = false;

void alerts_last_result(int *status, long *seconds_ago, bool *ever_sent)
{
    if (status) { *status = s_last_status; }
    if (seconds_ago) {
        *seconds_ago = s_ever_sent ? (long) ((esp_timer_get_time() - s_last_send_us) / 1000000) : -1;
    }
    if (ever_sent) { *ever_sent = s_ever_sent; }
}

void alerts_apply_timezone(void)
{
    char *tz = nvs_config_get_string(NVS_CONFIG_ALERT_TZ);
    setenv("TZ", (tz && tz[0]) ? tz : "UTC0", 1);
    tzset();
    free(tz);
}

static bool url_is_discord(const char *u) { return strstr(u, "discord.com/api/webhooks") || strstr(u, "discordapp.com/api/webhooks"); }
static bool url_is_slack(const char *u)   { return strstr(u, "hooks.slack.com/"); }

extern const char google_roots_pem_start[] asm("_binary_google_roots_pem_start");

static esp_err_t s_last_err = ESP_OK;
static bool s_url_empty = false;
static char s_diag[80] = "";

/* Returns the HTTP status, or 0 when the request could not be made. */
static int post_text(const char *url, const char *level, const char *text)
{
    char *host = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    char line[256];
    snprintf(line, sizeof(line), "%s: %s", (host && host[0]) ? host : "Bitaxe", text);

    cJSON *j = cJSON_CreateObject();
    if (!j) {
        free(host);
        return 0;
    }
    if (url_is_discord(url)) {
        cJSON_AddStringToObject(j, "content", line);
    } else if (url_is_slack(url)) {
        cJSON_AddStringToObject(j, "text", line);
    } else {
        /* generic: carries both common names plus plain fields for scripts and automation tools */
        cJSON_AddStringToObject(j, "text", line);
        cJSON_AddStringToObject(j, "content", line);
        cJSON_AddStringToObject(j, "miner", (host && host[0]) ? host : "Bitaxe");
        cJSON_AddStringToObject(j, "level", level);
        cJSON_AddStringToObject(j, "message", text);
    }
    char *body = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    free(host);
    if (!body) {
        return 0;
    }

    int status = 0;
    /* Discord sits behind Cloudflare, which serves Google Trust Services chains that include a cross-signed root
     * the pinned bundle does not hold. For Discord, trust Google's own roots first, then fall back to the bundle. */
    for (int attempt = 0; attempt < 2 && status == 0; attempt++) {
        bool pinned = (attempt == 0) && url_is_discord(url);
        if (attempt == 1 && !url_is_discord(url)) {
            break;
        }
        esp_http_client_config_t cfg = {
            .url = url,
            .method = HTTP_METHOD_POST,
            .timeout_ms = 8000,
            .buffer_size = 1024,
            .buffer_size_tx = 1024,
        };
        if (pinned) {
            cfg.cert_pem = (const char *) google_roots_pem_start;
        } else {
            cfg.crt_bundle_attach = esp_crt_bundle_attach;
        }
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (c) {
            esp_http_client_set_header(c, "Content-Type", "application/json");
            esp_http_client_set_post_field(c, body, (int) strlen(body));
            s_diag[0] = '\0';
            s_last_err = esp_http_client_perform(c);
            if (s_last_err == ESP_OK) {
                status = esp_http_client_get_status_code(c);
            } else {
                int tls_code = 0, tls_flags = 0;
                esp_http_client_get_and_clear_last_tls_error(c, &tls_code, &tls_flags);
                int dns_ok = 0;
                struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
                if (getaddrinfo("discord.com", "443", &hints, &res) == 0) { dns_ok = 1; }
                if (res) { freeaddrinfo(res); }
                snprintf(s_diag, sizeof(s_diag), "%s, dns %s, tls 0x%x, flags 0x%x",
                         pinned ? "google roots" : "bundle", dns_ok ? "ok" : "failed",
                         (unsigned) (tls_code < 0 ? -tls_code : tls_code), (unsigned) tls_flags);
            }
            esp_http_client_cleanup(c);
        }
    }
    free(body);
    return status;
}

/* After a failed send, later sends wait 30 s, 1 min, 2 min ... up to 15 min, so an outage costs one note, not hundreds.
 * The Test button always tries. */
static int s_fail_streak = 0;
static int s_skipped = 0;
static int64_t s_next_try_us = 0;
static bool s_force = false;

static bool send_now(const char *level, const char *text, int *status_out)
{
    char *url = nvs_config_get_string(NVS_CONFIG_ALERT_URL);
    int status = 0;
    s_url_empty = !(url && url[0]);
    if (!s_force && s_fail_streak > 0 && esp_timer_get_time() < s_next_try_us) {
        s_skipped++;
        free(url);
        if (status_out) { *status_out = 0; }
        return false;
    }
    if (url && url[0] && s_send_lock && xSemaphoreTake(s_send_lock, pdMS_TO_TICKS(15000)) == pdTRUE) {
        status = post_text(url, level, text);
        s_last_status = status;
        s_last_send_us = esp_timer_get_time();
        s_ever_sent = true;
        xSemaphoreGive(s_send_lock);
    }
    free(url);
    if (status_out) { *status_out = status; }
    bool ok = status >= 200 && status < 300;
    if (ok) {
        if (s_fail_streak > 0) {
            event_log_add(EVENT_INFO, "Alerts are reaching Discord again (%d skipped meanwhile)", s_skipped);
        }
        s_fail_streak = 0;
        s_skipped = 0;
    } else {
        ESP_LOGW(TAG, "alert not delivered (status %d)", status);
        if (s_fail_streak < 30) { s_fail_streak++; }
        int shift = s_fail_streak > 6 ? 5 : s_fail_streak - 1;
        int delay_s = 30 << shift;
        if (delay_s > 900) { delay_s = 900; }
        s_next_try_us = esp_timer_get_time() + (int64_t) delay_s * 1000000LL;
        if (s_fail_streak == 1 || s_force) {
            if (status == 0) {
                event_log_add(EVENT_WARN, "Alert not sent: %s (%s), free block %u B. Will retry in %d s",
                              (s_url_empty ? "no web address saved" : esp_err_to_name(s_last_err)), s_diag,
                              (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), delay_s);
            } else {
                event_log_add(EVENT_WARN, "Alert not delivered (HTTP %d). Will retry in %d s", status, delay_s);
            }
        }
    }
    return ok;
}

bool alerts_send_test(int *status_out)
{
    s_force = true;
    bool ok = send_now("info", "Test alert. If you can read this, alerts work.", status_out);
    s_force = false;
    return ok;
}

static const char *level_name(uint8_t l) { return l == EVENT_ERROR ? "error" : l == EVENT_WARN ? "warning" : "info"; }

static bool now_in_quiet(void)
{
    if (!nvs_config_get_bool(NVS_CONFIG_ALERT_QUIET)) {
        return false;
    }
    time_t t = time(NULL);
    if (t < CLOCK_VALID_AFTER) {
        return false; /* clock not set: never hide alerts because of a guess */
    }
    struct tm lt;
    localtime_r(&t, &lt);
    return alert_rule_in_quiet(lt.tm_hour * 60 + lt.tm_min,
                               nvs_config_get_u16(NVS_CONFIG_ALERT_QSTART),
                               nvs_config_get_u16(NVS_CONFIG_ALERT_QEND));
}


/* ---- daily digest (off by default; needs alerts on and a valid clock) ---- */
static double s_temp_sum = 0;
static uint32_t s_temp_n = 0;
static uint64_t s_base_acc = 0, s_base_rej = 0;
static int s_digest_yday = -1;
static double s_wtemp_sum = 0;
static uint32_t s_wtemp_n = 0;
static uint64_t s_wbase_acc = 0, s_wbase_rej = 0;

static void fmt_diff(double d, char *out, size_t n)
{
    const char *u = "";
    if (d >= 1e12) { d /= 1e12; u = "T"; }
    else if (d >= 1e9) { d /= 1e9; u = "G"; }
    else if (d >= 1e6) { d /= 1e6; u = "M"; }
    else if (d >= 1e3) { d /= 1e3; u = "K"; }
    snprintf(out, n, "%.2f%s", d, u);
}

static int64_t s_wifi_lost_us = 0;

static void digest_sample(void)
{
    if (!s_gs) { return; }
    float t = s_gs->POWER_MANAGEMENT_MODULE.chip_temp_avg;
    if (t > 0 && t < 150) { s_temp_sum += t; s_temp_n++; s_wtemp_sum += t; s_wtemp_n++; }
}

static void digest_send(void)
{
    uint64_t acc = s_gs->SYSTEM_MODULE.shares_accepted;
    uint64_t rej = s_gs->SYSTEM_MODULE.shares_rejected;
    uint64_t dacc = acc >= s_base_acc ? acc - s_base_acc : acc;
    uint64_t drej = rej >= s_base_rej ? rej - s_base_rej : rej;
    char best[24];
    fmt_diff((double) s_gs->SYSTEM_MODULE.best_session_nonce_diff, best, sizeof(best));

    /* count restarts the event log still holds */
    int restarts = 0;
    uint32_t id = 0, newest = 0;
    static event_entry_t b[BATCH];
    size_t n;
    while ((n = event_log_read(id, b, BATCH, &newest)) > 0) {
        for (size_t i = 0; i < n; i++) {
            id = b[i].id;
            if (strncmp(b[i].msg, "Miner started", 13) == 0) { restarts++; }
        }
    }
    uint32_t up = (uint32_t) s_gs->SYSTEM_MODULE.uptime_seconds;
    char eff[40] = "";
    float hr = s_gs->SYSTEM_MODULE.hashrate_1h;
    if (hr > 1.0f && s_gs->POWER_MANAGEMENT_MODULE.power > 0) {
        snprintf(eff, sizeof(eff), ", %.1f J/TH", s_gs->POWER_MANAGEMENT_MODULE.power / (hr / 1000.0f));
    }
    char msg[280];
    snprintf(msg, sizeof(msg),
             "Daily digest: %llu shares accepted, %llu rejected. Best share this run %s. "
             "Average chip temperature %.1f C. Hashrate (1h) %.0f GH/s%s. Uptime %uh %um. Restarts logged: %d.",
             (unsigned long long) dacc, (unsigned long long) drej, best,
             s_temp_n ? s_temp_sum / s_temp_n : 0.0, (double) s_gs->SYSTEM_MODULE.hashrate_1h, eff,
             (unsigned) (up / 3600), (unsigned) ((up % 3600) / 60), restarts);
    send_now("info", msg, NULL);
    s_base_acc = acc;
    s_base_rej = rej;
    s_temp_sum = 0;
    s_temp_n = 0;
}


static void weekly_send(void)
{
    uint64_t acc = s_gs->SYSTEM_MODULE.shares_accepted;
    uint64_t rej = s_gs->SYSTEM_MODULE.shares_rejected;
    uint64_t dacc = acc >= s_wbase_acc ? acc - s_wbase_acc : acc;
    uint64_t drej = rej >= s_wbase_rej ? rej - s_wbase_rej : rej;
    char best[24];
    fmt_diff((double) s_gs->SYSTEM_MODULE.best_session_nonce_diff, best, sizeof(best));
    uint32_t up = (uint32_t) s_gs->SYSTEM_MODULE.uptime_seconds;
    char msg[256];
    snprintf(msg, sizeof(msg),
             "Weekly summary (since the miner last restarted, up to 7 days): %llu shares accepted, %llu rejected. "
             "Best share this run %s. Average chip temperature %.1f C. Running for %ud %uh.",
             (unsigned long long) dacc, (unsigned long long) drej, best,
             s_wtemp_n ? s_wtemp_sum / s_wtemp_n : 0.0, (unsigned) (up / 86400), (unsigned) ((up % 86400) / 3600));
    send_now("info", msg, NULL);
    s_wbase_acc = acc;
    s_wbase_rej = rej;
    s_wtemp_sum = 0;
    s_wtemp_n = 0;
}

static void digest_tick(void)
{
    digest_sample();
    if (!s_gs || !nvs_config_get_bool(NVS_CONFIG_ALERT_DIGEST)) { return; }
    time_t t = time(NULL);
    if (t < CLOCK_VALID_AFTER) { return; }
    struct tm lt;
    localtime_r(&t, &lt);
    int minute = lt.tm_hour * 60 + lt.tm_min;
    bool past = minute >= (int) nvs_config_get_u16(NVS_CONFIG_ALERT_DIGEST_MIN);
    if (s_digest_yday < 0) {
        /* first look after boot: if today's time has already passed, do not send straight away */
        s_digest_yday = past ? lt.tm_yday : -2;
        return;
    }
    if (past && s_digest_yday != lt.tm_yday) {
        s_digest_yday = lt.tm_yday;
        digest_send();
        if (lt.tm_wday == 0 && nvs_config_get_bool(NVS_CONFIG_ALERT_WEEKLY)) {
            vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
            weekly_send();
        }
    } else if (!past && s_digest_yday != -2 && s_digest_yday == lt.tm_yday) {
        s_digest_yday = -2; /* a new day started; wait for the time */
    }
}

static void alerts_task(void *arg)
{
    uint32_t last_id = 0;
    uint32_t newest = 0;
    int held = 0;
    char held_first[EVENT_MSG_MAX] = "";
    bool was_quiet = false;
    static event_entry_t buf[BATCH];

    /* start after whatever is already in the log, so a restart does not replay old events */
    event_log_read(0xFFFFFFFFu, buf, 1, &newest);
    last_id = newest;
    bool boot_pending = true;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));

        if (!nvs_config_get_bool(NVS_CONFIG_ALERT_ENABLED)) {
            event_log_read(0xFFFFFFFFu, buf, 1, &newest);
            last_id = newest;     /* while off, skip events instead of queueing them up */
            boot_pending = false;
            held = 0;
            continue;
        }

        int mode = nvs_config_get_u16(NVS_CONFIG_ALERT_MODE) == 2 ? 2 : 1;
        bool quiet = now_in_quiet();

        /* the boot event is logged before this task starts, so look for it once */
        if (boot_pending) {
            boot_pending = false;
            size_t n = event_log_read(0, buf, BATCH, &newest);
            for (size_t i = 0; i < n; i++) {
                if (strncmp(buf[i].msg, "Miner started", 13) == 0 && !quiet) {
                    send_now("info", buf[i].msg, NULL);
                    break;
                }
            }
            if (newest > last_id) { last_id = newest; }
        }

        if (was_quiet && !quiet && held > 0) {
            char s[200];
            snprintf(s, sizeof(s), "Quiet hours ended. %d alert%s held back overnight; the first was: %s",
                     held, held == 1 ? " was" : "s were", held_first);
            send_now("info", s, NULL);
            held = 0;
            held_first[0] = '\0';
        }
        was_quiet = quiet;
        digest_tick();

        size_t n;
        int sent = 0, folded = 0;
        while ((n = event_log_read(last_id, buf, BATCH, &newest)) > 0) {
            for (size_t i = 0; i < n; i++) {
                last_id = buf[i].id;
                if (strncmp(buf[i].msg, "Alert not ", 10) == 0) {
                    continue;     /* our own failure notes: never alert on them, or a failure repeats forever */
                }
                if (strncmp(buf[i].msg, "Wi-Fi connection lost", 21) == 0) {
                    s_wifi_lost_us = esp_timer_get_time();
                } else if (strncmp(buf[i].msg, "Wi-Fi connected", 15) == 0 && s_wifi_lost_us > 0) {
                    long secs = (long) ((esp_timer_get_time() - s_wifi_lost_us) / 1000000);
                    s_wifi_lost_us = 0;
                    if (secs >= 20 && !quiet && sent < MAX_PER_POLL) {
                        char w[96];
                        snprintf(w, sizeof(w), "Wi-Fi is back. It was down for about %ldm %lds.", secs / 60, secs % 60);
                        send_now("info", w, NULL);
                        sent++;
                        vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
                    }
                    continue;
                }
                if (!alert_rule_wanted((event_level_t) buf[i].level, buf[i].msg, mode)) {
                    continue;
                }
                if (quiet && !alert_rule_urgent((event_level_t) buf[i].level)) {
                    if (held == 0) { strlcpy(held_first, buf[i].msg, sizeof(held_first)); }
                    held++;
                    continue;
                }
                if (sent >= MAX_PER_POLL) {
                    folded++;
                    continue;
                }
                send_now(level_name(buf[i].level), buf[i].msg, NULL);
                sent++;
                vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
            }
        }
        if (folded > 0) {
            char s[96];
            snprintf(s, sizeof(s), "%d more events happened. See the Events page.", folded);
            send_now("info", s, NULL);
        }
    }
}

void alerts_start(GlobalState *global_state)
{
    s_gs = global_state;
    s_send_lock = xSemaphoreCreateMutex();
    alerts_apply_timezone();
    /* 6 KB: TLS handshakes need stack */
    if (xTaskCreate(alerts_task, "alerts", 6144, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not start alerts task");
    }
}
