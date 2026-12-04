#include "otp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "nvs_config.h"

static const char *TAG = "otp";

/* 2025-01-01T00:00:00Z. Anything earlier means the clock was never set. */
#define OTP_MIN_VALID_TIME 1735689600

#define RL_FAIL_LIMIT 5
#define RL_WINDOW_US  (60LL * 1000000LL)
#define RL_BLOCK_US   (300LL * 1000000LL)

typedef struct {
    bool enabled;

    uint8_t secret[OTP_SECRET_BYTES];
    bool has_secret;

    uint8_t sess_key[OTP_SESSION_KEY_BYTES];
    bool has_sess_key;
    uint32_t boot_id;

    int64_t last_step;

    /* enrollment in progress (RAM only until committed) */
    bool pending;
    uint8_t pending_secret[OTP_SECRET_BYTES];
    uint8_t pending_sess_key[OTP_SESSION_KEY_BYTES];
    uint32_t pending_boot_id;
    int64_t pending_last_step;

    /* rate limiting (monotonic microseconds) */
    int64_t fail_times[RL_FAIL_LIMIT];
    int fail_count;
    int64_t blocked_until;
} otp_state_t;

static otp_state_t s;
static SemaphoreHandle_t s_mutex;

static void lock(void)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_mutex);
}

static void ensure_sntp(void)
{
    if (esp_sntp_enabled()) {
        return;
    }
    ESP_LOGI(TAG, "starting SNTP");
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
}

bool otp_clock_ok(void)
{
    return time(NULL) >= OTP_MIN_VALID_TIME;
}

static bool load_b32_key(NvsConfigKey key, uint8_t *out, size_t out_len)
{
    char *str = nvs_config_get_string(key);
    bool ok = false;
    if (str) {
        ok = strlen(str) > 0 && otp_base32_decode(str, strlen(str), out, out_len) == out_len;
        free(str);
    }
    return ok;
}

static bool store_b32_key(NvsConfigKey key, const uint8_t *in, size_t in_len)
{
    char b32[OTP_SESSION_KEY_B32_LEN + 1];
    if (otp_base32_encode(in, in_len, b32, sizeof(b32)) == 0) {
        return false;
    }
    nvs_config_set_string(key, b32);
    return true;
}

static void fill_random_nonzero_u32(uint32_t *v)
{
    do {
        esp_fill_random(v, sizeof(*v));
    } while (*v == 0);
}

void otp_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    memset(&s, 0, sizeof(s));

    bool enabled = nvs_config_get_bool(NVS_CONFIG_OTP_ENABLED);
    if (!enabled) {
        return;
    }

    s.has_secret = load_b32_key(NVS_CONFIG_OTP_SECRET, s.secret, OTP_SECRET_BYTES);
    s.has_sess_key = load_b32_key(NVS_CONFIG_OTP_SESSION_KEY, s.sess_key, OTP_SESSION_KEY_BYTES);
    s.boot_id = (uint32_t) nvs_config_get_u64(NVS_CONFIG_OTP_BOOT_ID);
    s.last_step = (int64_t) nvs_config_get_u64(NVS_CONFIG_OTP_LAST_STEP);

    if (!s.has_secret || !s.has_sess_key || s.boot_id == 0) {
        /* Stored data is unusable: nobody could ever log in. Leave OTP off
         * (and say so loudly) rather than brick the web UI. */
        ESP_LOGE(TAG, "OTP is enabled but its stored secret is invalid - OTP disabled until re-enrolled");
        memset(&s, 0, sizeof(s));
        return;
    }

    s.enabled = true;
    ESP_LOGI(TAG, "OTP enabled");
    ensure_sntp();
}

bool otp_is_enabled(void)
{
    lock();
    bool e = s.enabled;
    unlock();
    return e;
}

/* ---- rate limiting ------------------------------------------------------- */

bool otp_rate_blocked(void)
{
    int64_t now = esp_timer_get_time();
    lock();
    bool blocked = false;
    if (s.blocked_until != 0) {
        if (now < s.blocked_until) {
            blocked = true;
        } else {
            s.blocked_until = 0;
            s.fail_count = 0;
        }
    }
    unlock();
    return blocked;
}

void otp_rate_record_failure(void)
{
    int64_t now = esp_timer_get_time();
    lock();
    if (s.blocked_until == 0) {
        /* keep the most recent RL_FAIL_LIMIT failure times */
        if (s.fail_count == RL_FAIL_LIMIT) {
            memmove(&s.fail_times[0], &s.fail_times[1], sizeof(s.fail_times[0]) * (RL_FAIL_LIMIT - 1));
            s.fail_count--;
        }
        s.fail_times[s.fail_count++] = now;

        if (s.fail_count == RL_FAIL_LIMIT && (now - s.fail_times[0]) <= RL_WINDOW_US) {
            ESP_LOGE(TAG, "too many OTP failures, blocking for 5 minutes");
            s.blocked_until = now + RL_BLOCK_US;
        }
    }
    unlock();
}

/* ---- validation ---------------------------------------------------------- */

bool otp_validate_totp(const char *code)
{
    if (!code || !otp_clock_ok()) {
        return false;
    }

    lock();
    bool ok = false;
    if (s.enabled && s.has_secret) {
        int64_t last = s.last_step;
        ok = otp_totp_check(s.secret, OTP_SECRET_BYTES, (int64_t) time(NULL), code, &last);
        if (ok) {
            s.last_step = last;
            nvs_config_set_u64(NVS_CONFIG_OTP_LAST_STEP, (uint64_t) last);
        }
    }
    unlock();
    return ok;
}

esp_err_t otp_mint_session(char *out, size_t out_cap, uint32_t *ttl_sec)
{
    if (!otp_clock_ok()) {
        return ESP_ERR_INVALID_STATE;
    }

    lock();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s.enabled && s.has_sess_key) {
        if (otp_token_mint(s.sess_key, s.boot_id, (int64_t) time(NULL), OTP_SESSION_TTL_SEC, out, out_cap)) {
            if (ttl_sec) {
                *ttl_sec = OTP_SESSION_TTL_SEC;
            }
            err = ESP_OK;
        } else {
            err = ESP_FAIL;
        }
    }
    unlock();
    return err;
}

bool otp_verify_session(const char *token)
{
    if (!token || !otp_clock_ok()) {
        return false;
    }

    lock();
    bool ok = s.enabled && s.has_sess_key &&
              otp_token_verify(s.sess_key, s.boot_id, (int64_t) time(NULL), token);
    unlock();
    return ok;
}

/* ---- enrollment ---------------------------------------------------------- */

esp_err_t otp_enroll_begin(char *secret_b32, size_t secret_cap, char *uri, size_t uri_cap)
{
    if (secret_cap < OTP_SECRET_B32_LEN + 1) {
        return ESP_ERR_INVALID_SIZE;
    }

    ensure_sntp();

    lock();
    if (s.enabled) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }

    esp_fill_random(s.pending_secret, sizeof(s.pending_secret));
    esp_fill_random(s.pending_sess_key, sizeof(s.pending_sess_key));
    fill_random_nonzero_u32(&s.pending_boot_id);
    s.pending_last_step = 0;
    s.pending = true;

    esp_err_t err = ESP_OK;
    if (otp_base32_encode(s.pending_secret, sizeof(s.pending_secret), secret_b32, secret_cap) == 0) {
        err = ESP_FAIL;
    }
    unlock();
    if (err != ESP_OK) {
        return err;
    }

    char *hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    const char *label = (hostname && hostname[0]) ? hostname : "miner";
    bool uri_ok = otp_build_uri(OTP_ISSUER, label, secret_b32, uri, uri_cap);
    free(hostname);
    return uri_ok ? ESP_OK : ESP_FAIL;
}

esp_err_t otp_enroll_commit(const char *code)
{
    if (!code) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!otp_clock_ok()) {
        return ESP_ERR_INVALID_STATE;
    }

    lock();
    if (s.enabled || !s.pending) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }

    int64_t last = s.pending_last_step;
    if (!otp_totp_check(s.pending_secret, OTP_SECRET_BYTES, (int64_t) time(NULL), code, &last)) {
        unlock();
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* promote the pending credentials */
    memcpy(s.secret, s.pending_secret, sizeof(s.secret));
    memcpy(s.sess_key, s.pending_sess_key, sizeof(s.sess_key));
    s.boot_id = s.pending_boot_id;
    s.last_step = last;
    s.has_secret = true;
    s.has_sess_key = true;
    s.enabled = true;

    memset(s.pending_secret, 0, sizeof(s.pending_secret));
    memset(s.pending_sess_key, 0, sizeof(s.pending_sess_key));
    s.pending = false;

    /* persist: credentials first, the enabled flag last */
    bool stored = store_b32_key(NVS_CONFIG_OTP_SECRET, s.secret, OTP_SECRET_BYTES) &&
                  store_b32_key(NVS_CONFIG_OTP_SESSION_KEY, s.sess_key, OTP_SESSION_KEY_BYTES);
    nvs_config_set_u64(NVS_CONFIG_OTP_BOOT_ID, s.boot_id);
    nvs_config_set_u64(NVS_CONFIG_OTP_LAST_STEP, (uint64_t) s.last_step);
    if (stored) {
        nvs_config_set_bool(NVS_CONFIG_OTP_ENABLED, true);
    } else {
        ESP_LOGE(TAG, "failed to persist OTP credentials");
    }
    unlock();

    ESP_LOGI(TAG, "OTP enrollment completed");
    return stored ? ESP_OK : ESP_FAIL;
}

esp_err_t otp_disable(const char *code)
{
    if (!otp_validate_totp(code)) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    lock();
    s.enabled = false;
    s.has_secret = false;
    s.has_sess_key = false;
    s.pending = false;
    memset(s.secret, 0, sizeof(s.secret));
    memset(s.sess_key, 0, sizeof(s.sess_key));
    s.boot_id = 0;

    nvs_config_set_bool(NVS_CONFIG_OTP_ENABLED, false);
    nvs_config_set_string(NVS_CONFIG_OTP_SECRET, "");
    nvs_config_set_string(NVS_CONFIG_OTP_SESSION_KEY, "");
    nvs_config_set_u64(NVS_CONFIG_OTP_BOOT_ID, 0);
    nvs_config_set_u64(NVS_CONFIG_OTP_LAST_STEP, 0);
    unlock();

    ESP_LOGI(TAG, "OTP disabled");
    return ESP_OK;
}
