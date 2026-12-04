#include "mqtt_pub.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#include "connect.h"
#include "events/event_log.h"
#include "global_state.h"
#include "nvs_config.h"

static const char *TAG = "mqtt_pub";

#define BASE_MAX 96
#define URI_MAX 129
#define STATE_BUF 1024
#define DISC_BUF 1024

static GlobalState *GS;
static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected;
static volatile bool s_need_discovery;
static volatile bool s_need_state_now;
static bool s_ctl_applied;

bool mqtt_pub_connected(void) { return s_connected; }

/* One reading the miner publishes: key in the JSON state, shown name, unit, HA device class, HA state class. */
typedef struct {
    const char *key, *name, *unit, *dev_class, *state_class;
} mqtt_sensor_t;

static const mqtt_sensor_t SENSORS[] = {
    {"hashrate_1m",    "Hashrate 1m",           "GH/s", NULL,              "measurement"},
    {"hashrate_10m",   "Hashrate 10m",          "GH/s", NULL,              "measurement"},
    {"hashrate_1h",    "Hashrate 1h",           "GH/s", NULL,              "measurement"},
    {"expected_hashrate", "Expected hashrate",  "GH/s", NULL,              "measurement"},
    {"error_pct",      "Hardware error rate",   "%",    NULL,              "measurement"},
    {"power",          "Power",                 "W",    "power",           "measurement"},
    {"efficiency",     "Efficiency",            "J/TH", NULL,              "measurement"},
    {"input_voltage",  "Input voltage",         "V",    "voltage",         "measurement"},
    {"input_current",  "Input current",         "A",    "current",         "measurement"},
    {"core_voltage",   "Core voltage",          "V",    "voltage",         "measurement"},
    {"frequency",      "Frequency",             "MHz",  "frequency",       "measurement"},
    {"asic_temp",      "ASIC temperature",      "\xC2\xB0" "C", "temperature", "measurement"},
    {"vr_temp",        "Regulator temperature", "\xC2\xB0" "C", "temperature", "measurement"},
    {"fan_pct",        "Fan speed",             "%",    NULL,              "measurement"},
    {"fan_rpm",        "Fan 1 speed",           "rpm",  NULL,              "measurement"},
    {"fan2_rpm",       "Fan 2 speed",           "rpm",  NULL,              "measurement"},
    {"shares_accepted","Shares accepted",       NULL,   NULL,              "total_increasing"},
    {"shares_rejected","Shares rejected",       NULL,   NULL,              "total_increasing"},
    {"best_diff",      "Best difficulty",       NULL,   NULL,              "measurement"},
    {"best_session_diff", "Best difficulty (session)", NULL, NULL,         "measurement"},
    {"uptime",         "Uptime",                "s",    "duration",        "total_increasing"},
    {"wifi_rssi",      "Wi-Fi signal",          "dBm",  "signal_strength", "measurement"},
};
#define N_SENSORS (sizeof(SENSORS) / sizeof(SENSORS[0]))

static bool topic_char_ok(char c)
{
    return isalnum((unsigned char) c) || c == '_' || c == '-' || c == '/';
}

/* Topic base: the configured one, else bitaxe/<hostname>. Only safe characters are kept. */
void mqtt_pub_get_base_topic(char *out, size_t cap)
{
    if (!out || cap < 8) {
        return;
    }
    char *t = nvs_config_get_string(NVS_CONFIG_MQTT_TOPIC);
    size_t n = 0;
    if (t && t[0]) {
        for (const char *p = t; *p && n + 1 < cap; p++) {
            if (topic_char_ok(*p)) {
                out[n++] = *p;
            }
        }
        out[n] = '\0';
    } else {
        char *h = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
        n = (size_t) snprintf(out, cap, "bitaxe/");
        for (const char *p = h ? h : "miner"; *p && n + 1 < cap; p++) {
            out[n++] = (topic_char_ok(*p) && *p != '/') ? *p : '_';
        }
        out[n] = '\0';
        free(h);
    }
    free(t);
    n = strlen(out);
    while (n > 0 && out[n - 1] == '/') {
        out[--n] = '\0';
    }
    if (n == 0) {
        strlcpy(out, "bitaxe/miner", cap);
    }
}

static void unique_id(char *out, size_t cap)
{
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(out, cap, "bitaxe_%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* Escape a string for use inside a JSON string literal. */
static void json_escape(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; in && *in && n + 7 < cap; in++) {
        unsigned char c = (unsigned char) *in;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char) c;
        } else if (c < 32) {
            out[n++] = '_';
        } else {
            out[n++] = (char) c;
        }
    }
    out[n] = '\0';
}

/* The one command the miner accepts from the broker: pause or resume mining, and only when the
 * "allow control" option is switched on. Anything else received is ignored. */
static void handle_command(const char *topic, int topic_len, const char *data, int data_len, int total_len, int offset)
{
    if (!nvs_config_get_bool(NVS_CONFIG_MQTT_CONTROL) || !GS) {
        return;
    }
    if (offset != 0 || total_len != data_len || data_len <= 0 || data_len > 12) {
        return; /* fragmented or oversized: not one of ours */
    }
    char base[BASE_MAX];
    mqtt_pub_get_base_topic(base, sizeof(base));
    char expect[BASE_MAX + 16];
    int n = snprintf(expect, sizeof(expect), "%s/mining/set", base);
    if (n <= 0 || topic_len != n || strncmp(topic, expect, (size_t) n) != 0) {
        return;
    }
    char cmd[16];
    memcpy(cmd, data, (size_t) data_len);
    cmd[data_len] = '\0';
    for (char *p = cmd; *p; p++) {
        *p = (char) tolower((unsigned char) *p);
    }
    bool want_pause;
    if (!strcmp(cmd, "off") || !strcmp(cmd, "pause")) {
        want_pause = true;
    } else if (!strcmp(cmd, "on") || !strcmp(cmd, "resume")) {
        want_pause = false;
    } else {
        return;
    }
    if (GS->SYSTEM_MODULE.mining_paused != want_pause) {
        GS->SYSTEM_MODULE.mining_paused = want_pause;
        event_log_add(EVENT_INFO, "Mining %s by MQTT command", want_pause ? "paused" : "resumed");
    }
    s_need_state_now = true;
}

static void on_event(void *arg, esp_event_base_t base_ev, int32_t id, void *data)
{
    (void) arg; (void) base_ev;
    if (id == MQTT_EVENT_CONNECTED) {
        s_connected = true;
        s_need_discovery = true;
        ESP_LOGI(TAG, "connected");
        s_ctl_applied = nvs_config_get_bool(NVS_CONFIG_MQTT_CONTROL);
        if (s_ctl_applied && s_client) {
            char base[BASE_MAX];
            char t[BASE_MAX + 16];
            mqtt_pub_get_base_topic(base, sizeof(base));
            snprintf(t, sizeof(t), "%s/mining/set", base);
            esp_mqtt_client_subscribe(s_client, t, 1);
        }
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        s_connected = false;
        ESP_LOGW(TAG, "disconnected");
    } else if (id == MQTT_EVENT_DATA && data) {
        esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t) data;
        if (ev->topic && ev->data) {
            handle_command(ev->topic, ev->topic_len, ev->data, ev->data_len, ev->total_data_len, ev->current_data_offset);
        }
    }
}

static void publish_discovery(const char *base)
{
    char uid[32];
    unique_id(uid, sizeof(uid));

    char *host_raw = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    char host[80];
    json_escape(host_raw ? host_raw : "bitaxe", host, sizeof(host));
    free(host_raw);

    char model[48];
    json_escape(GS->DEVICE_CONFIG.family.name ? GS->DEVICE_CONFIG.family.name : "Bitaxe", model, sizeof(model));

    char *buf = malloc(DISC_BUF);
    char *topic = malloc(160);
    if (!buf || !topic) {
        free(buf);
        free(topic);
        return;
    }

    for (size_t i = 0; i < N_SENSORS; i++) {
        const mqtt_sensor_t *s = &SENSORS[i];
        snprintf(topic, 160, "homeassistant/sensor/%s/%s/config", uid, s->key);
        int n = snprintf(buf, DISC_BUF,
                         "{\"name\":\"%s\",\"uniq_id\":\"%s_%s\",\"stat_t\":\"%s/state\","
                         "\"val_tpl\":\"{{ value_json.%s }}\",\"avty_t\":\"%s/status\"",
                         s->name, uid, s->key, base, s->key, base);
        if (s->unit) {
            n += snprintf(buf + n, DISC_BUF - n, ",\"unit_of_meas\":\"%s\"", s->unit);
        }
        if (s->dev_class) {
            n += snprintf(buf + n, DISC_BUF - n, ",\"dev_cla\":\"%s\"", s->dev_class);
        }
        if (s->state_class) {
            n += snprintf(buf + n, DISC_BUF - n, ",\"stat_cla\":\"%s\"", s->state_class);
        }
        n += snprintf(buf + n, DISC_BUF - n, ",\"ent_cat\":\"diagnostic\"");
        snprintf(buf + n, DISC_BUF - n,
                 ",\"dev\":{\"ids\":[\"%s\"],\"name\":\"%s\",\"mf\":\"Bitaxe\",\"mdl\":\"%s\"}}", uid, host, model);
        esp_mqtt_client_publish(s_client, topic, buf, 0, 1, 1);
        vTaskDelay(pdMS_TO_TICKS(20)); /* let the client drain; keeps memory use low */
    }

    /* Problem indicators */
    static const struct { const char *key, *name, *cla; } BIN[] = {
        {"fault", "Fault", "problem"},
        {"overheat", "Overheat mode", "problem"},
        {"paused", "Mining paused", NULL},
        {"pool_ok", "Pool connected", "connectivity"},
    };
    for (size_t i = 0; i < sizeof(BIN) / sizeof(BIN[0]); i++) {
        snprintf(topic, 160, "homeassistant/binary_sensor/%s/%s/config", uid, BIN[i].key);
        int n = snprintf(buf, DISC_BUF,
                         "{\"name\":\"%s\",\"uniq_id\":\"%s_%s\",\"stat_t\":\"%s/state\","
                         "\"val_tpl\":\"{{ value_json.%s }}\",\"payload_on\":\"1\",\"payload_off\":\"0\","
                         "\"avty_t\":\"%s/status\"",
                         BIN[i].name, uid, BIN[i].key, base, BIN[i].key, base);
        if (BIN[i].cla) {
            n += snprintf(buf + n, DISC_BUF - n, ",\"dev_cla\":\"%s\"", BIN[i].cla);
        }
        snprintf(buf + n, DISC_BUF - n,
                 ",\"dev\":{\"ids\":[\"%s\"],\"name\":\"%s\",\"mf\":\"Bitaxe\",\"mdl\":\"%s\"}}", uid, host, model);
        esp_mqtt_client_publish(s_client, topic, buf, 0, 1, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    /* Pause/resume switch, only when control is allowed; otherwise remove it from Home Assistant. */
    snprintf(topic, 160, "homeassistant/switch/%s/mining/config", uid);
    if (nvs_config_get_bool(NVS_CONFIG_MQTT_CONTROL)) {
        snprintf(buf, DISC_BUF,
                 "{\"name\":\"Mining\",\"uniq_id\":\"%s_mining\",\"stat_t\":\"%s/state\","
                 "\"val_tpl\":\"{{ 'OFF' if value_json.paused == 1 else 'ON' }}\","
                 "\"cmd_t\":\"%s/mining/set\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\","
                 "\"stat_on\":\"ON\",\"stat_off\":\"OFF\",\"avty_t\":\"%s/status\","
                 "\"dev\":{\"ids\":[\"%s\"],\"name\":\"%s\",\"mf\":\"Bitaxe\",\"mdl\":\"%s\"}}",
                 uid, base, base, base, uid, host, model);
        esp_mqtt_client_publish(s_client, topic, buf, 0, 1, 1);
    } else {
        esp_mqtt_client_publish(s_client, topic, "", 0, 1, 1);
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    free(buf);
    free(topic);
}

static void publish_state(const char *base)
{
    SystemModule *sys = &GS->SYSTEM_MODULE;
    PowerManagementModule *pm = &GS->POWER_MANAGEMENT_MODULE;

    double ghs = sys->hashrate_1m;
    double eff = ghs > 0.0 ? pm->power / (ghs / 1000.0) : 0.0;
    int8_t rssi = -90;
    get_wifi_current_rssi(&rssi);
    bool fault = sys->power_fault > 0 || sys->hardware_fault;

    char *buf = malloc(STATE_BUF);
    char *topic = malloc(160);
    if (!buf || !topic) {
        free(buf);
        free(topic);
        return;
    }
    snprintf(buf, STATE_BUF,
             "{\"hashrate_1m\":%.2f,\"hashrate_10m\":%.2f,\"hashrate_1h\":%.2f,\"expected_hashrate\":%.2f,"
             "\"error_pct\":%.2f,\"power\":%.2f,\"efficiency\":%.2f,\"input_voltage\":%.3f,\"input_current\":%.3f,"
             "\"core_voltage\":%.3f,\"frequency\":%.0f,\"asic_temp\":%.1f,\"vr_temp\":%.1f,"
             "\"fan_pct\":%u,\"fan_rpm\":%u,\"fan2_rpm\":%u,"
             "\"shares_accepted\":%llu,\"shares_rejected\":%llu,\"best_diff\":%llu,\"best_session_diff\":%llu,"
             "\"uptime\":%llu,\"wifi_rssi\":%d,"
             "\"fault\":\"%d\",\"overheat\":\"%d\",\"paused\":\"%d\",\"pool_ok\":\"%d\"}",
             ghs, (double) sys->hashrate_10m, (double) sys->hashrate_1h, (double) pm->expected_hashrate,
             (double) sys->error_percentage, (double) pm->power, eff,
             (double) pm->voltage / 1000.0, (double) pm->current / 1000.0,
             (double) pm->core_voltage / 1000.0, (double) pm->actual_frequency,
             (double) pm->chip_temp_avg, (double) pm->vr_temp,
             (unsigned) pm->fan_perc, (unsigned) pm->fan_rpm, (unsigned) pm->fan2_rpm,
             (unsigned long long) sys->shares_accepted, (unsigned long long) sys->shares_rejected,
             (unsigned long long) sys->best_nonce_diff, (unsigned long long) sys->best_session_nonce_diff,
             (unsigned long long) sys->uptime_seconds, (int) rssi,
             fault ? 1 : 0, sys->overheat_mode ? 1 : 0, sys->mining_paused ? 1 : 0, sys->pools_unavailable ? 0 : 1);
    snprintf(topic, 160, "%s/state", base);
    esp_mqtt_client_publish(s_client, topic, buf, 0, 0, 0);
    free(buf);
    free(topic);
}

static void stop_client(void)
{
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    s_connected = false;
}

static bool uri_ok(const char *u)
{
    return u && (!strncmp(u, "mqtt://", 7) || !strncmp(u, "mqtts://", 8) ||
                 !strncmp(u, "ws://", 5) || !strncmp(u, "wss://", 6));
}

static char *dupstr(const char *s) { return strdup(s ? s : ""); }

static void mqtt_pub_task(void *arg)
{
    (void) arg;
    char *cur_uri = dupstr(""), *cur_user = dupstr(""), *cur_pass = dupstr(""), *cur_base = dupstr("");
    char *status_topic = malloc(160);
    int64_t last_publish = 0;

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(2000));

        if (!nvs_config_get_bool(NVS_CONFIG_MQTT_ENABLED) || GS->SYSTEM_MODULE.ap_enabled || !GS->SYSTEM_MODULE.is_connected) {
            if (s_client) {
                stop_client();
                ESP_LOGI(TAG, "stopped");
            }
            continue;
        }

        char *uri = nvs_config_get_string(NVS_CONFIG_MQTT_URI);
        char *user = nvs_config_get_string(NVS_CONFIG_MQTT_USER);
        char *pass = nvs_config_get_string(NVS_CONFIG_MQTT_PASS);
        char base[BASE_MAX];
        mqtt_pub_get_base_topic(base, sizeof(base));

        bool bad = !uri_ok(uri);
        bool changed = strcmp(uri ? uri : "", cur_uri) || strcmp(user ? user : "", cur_user) ||
                       strcmp(pass ? pass : "", cur_pass) || strcmp(base, cur_base);

        if (bad) {
            if (s_client) {
                stop_client();
            }
        } else if (!s_client || changed) {
            stop_client();
            free(cur_uri); free(cur_user); free(cur_pass); free(cur_base);
            cur_uri = dupstr(uri); cur_user = dupstr(user); cur_pass = dupstr(pass); cur_base = dupstr(base);
            snprintf(status_topic, 160, "%s/status", base);

            esp_mqtt_client_config_t cfg = {0};
            cfg.broker.address.uri = cur_uri;
            if (!strncmp(cur_uri, "mqtts://", 8) || !strncmp(cur_uri, "wss://", 6)) {
                cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
            }
            if (cur_user[0]) {
                cfg.credentials.username = cur_user;
            }
            if (cur_pass[0]) {
                cfg.credentials.authentication.password = cur_pass;
            }
            cfg.session.last_will.topic = status_topic;
            cfg.session.last_will.msg = "offline";
            cfg.session.last_will.qos = 1;
            cfg.session.last_will.retain = 1;
            cfg.session.keepalive = 60;
            cfg.network.reconnect_timeout_ms = 15000;
            cfg.buffer.size = 1536;

            s_client = esp_mqtt_client_init(&cfg);
            if (s_client) {
                esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, on_event, NULL);
                if (esp_mqtt_client_start(s_client) != ESP_OK) {
                    ESP_LOGE(TAG, "start failed");
                    stop_client();
                } else {
                    ESP_LOGI(TAG, "started, base topic %s", base);
                }
            }
            last_publish = 0;
        }
        free(uri); free(user); free(pass);

        if (!s_client || !s_connected) {
            continue;
        }

        /* "allow control" switched on or off while connected: subscribe or unsubscribe and refresh discovery */
        bool ctl_now = nvs_config_get_bool(NVS_CONFIG_MQTT_CONTROL);
        if (ctl_now != s_ctl_applied) {
            char ct[BASE_MAX + 16];
            snprintf(ct, sizeof(ct), "%s/mining/set", cur_base);
            if (ctl_now) {
                esp_mqtt_client_subscribe(s_client, ct, 1);
            } else {
                esp_mqtt_client_unsubscribe(s_client, ct);
            }
            s_ctl_applied = ctl_now;
            s_need_discovery = true;
        }

        if (s_need_discovery) {
            s_need_discovery = false;
            snprintf(status_topic, 160, "%s/status", cur_base);
            esp_mqtt_client_publish(s_client, status_topic, "online", 0, 1, 1);
            if (nvs_config_get_bool(NVS_CONFIG_MQTT_HA)) {
                publish_discovery(cur_base);
            }
            last_publish = 0;
        }

        int64_t now = esp_timer_get_time() / 1000000;
        uint16_t every = nvs_config_get_u16(NVS_CONFIG_MQTT_SECONDS);
        if (every < 5) {
            every = 30;
        }
        if (last_publish == 0 || now - last_publish >= every || s_need_state_now) {
            s_need_state_now = false;
            publish_state(cur_base);
            last_publish = now;
        }
    }
}

void mqtt_pub_start(GlobalState *global_state)
{
    GS = global_state;
    /* 6 KB stack: JSON text lives on the heap, the stack only holds small buffers. */
    if (xTaskCreate(mqtt_pub_task, "mqtt_pub", 6144, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not start task");
    }
}
