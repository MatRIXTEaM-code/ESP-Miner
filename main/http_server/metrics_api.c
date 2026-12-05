#include "metrics_api.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_wifi.h"

#include "automation/share_history.h"
#include "http_server.h"
#include "nvs_config.h"

static const char *TAG = "metrics_api";
static int history_prebuffer_len = 1536;

static esp_err_t GET_metrics(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    GlobalState *gs = (GlobalState *) req->user_ctx;
    SystemModule *sys = &gs->SYSTEM_MODULE;
    PowerManagementModule *pm = &gs->POWER_MANAGEMENT_MODULE;

    int rssi = 0;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        rssi = ap.rssi;
    }

    static char out[2304];
    int n = snprintf(out, sizeof(out),
        "# HELP bitaxe_hashrate_ghs Hashrate in GH/s (1m, 10m, 1h averages and instant)\n"
        "# TYPE bitaxe_hashrate_ghs gauge\n"
        "bitaxe_hashrate_ghs{window=\"instant\"} %.2f\n"
        "bitaxe_hashrate_ghs{window=\"1m\"} %.2f\n"
        "bitaxe_hashrate_ghs{window=\"10m\"} %.2f\n"
        "bitaxe_hashrate_ghs{window=\"1h\"} %.2f\n"
        "# TYPE bitaxe_hashrate_expected_ghs gauge\n"
        "bitaxe_hashrate_expected_ghs %.2f\n"
        "# TYPE bitaxe_asic_error_percent gauge\n"
        "bitaxe_asic_error_percent %.3f\n"
        "# TYPE bitaxe_shares_accepted_total counter\n"
        "bitaxe_shares_accepted_total %llu\n"
        "# TYPE bitaxe_shares_rejected_total counter\n"
        "bitaxe_shares_rejected_total %llu\n"
        "# TYPE bitaxe_temperature_celsius gauge\n"
        "bitaxe_temperature_celsius{sensor=\"asic\"} %.2f\n"
        "bitaxe_temperature_celsius{sensor=\"asic2\"} %.2f\n"
        "bitaxe_temperature_celsius{sensor=\"vr\"} %.2f\n"
        "# TYPE bitaxe_power_watts gauge\n"
        "bitaxe_power_watts %.2f\n"
        "# TYPE bitaxe_input_voltage_millivolts gauge\n"
        "bitaxe_input_voltage_millivolts %.0f\n"
        "# TYPE bitaxe_core_voltage_millivolts gauge\n"
        "bitaxe_core_voltage_millivolts %.0f\n"
        "# TYPE bitaxe_frequency_mhz gauge\n"
        "bitaxe_frequency_mhz %.0f\n"
        "# TYPE bitaxe_fan_percent gauge\n"
        "bitaxe_fan_percent %.0f\n"
        "# TYPE bitaxe_fan_rpm gauge\n"
        "bitaxe_fan_rpm %u\n"
        "# TYPE bitaxe_wifi_rssi_dbm gauge\n"
        "bitaxe_wifi_rssi_dbm %d\n"
        "# TYPE bitaxe_pool_response_milliseconds gauge\n"
        "bitaxe_pool_response_milliseconds %.1f\n"
        "# TYPE bitaxe_uptime_seconds counter\n"
        "bitaxe_uptime_seconds %llu\n"
        "# TYPE bitaxe_mining_paused gauge\n"
        "bitaxe_mining_paused %d\n",
        sys->current_hashrate, sys->hashrate_1m, sys->hashrate_10m, sys->hashrate_1h,
        pm->expected_hashrate, sys->error_percentage,
        (unsigned long long) sys->shares_accepted, (unsigned long long) sys->shares_rejected,
        pm->chip_temp_avg, pm->chip_temp2_avg, pm->vr_temp,
        pm->power, pm->voltage, pm->core_voltage, pm->frequency_value,
        pm->fan_perc, (unsigned) pm->fan_rpm, rssi, sys->response_time,
        (unsigned long long) sys->uptime_seconds, sys->mining_paused ? 1 : 0);
    if (n < 0 || n >= (int) sizeof(out)) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Metrics too large");
    }
    httpd_resp_set_type(req, "text/plain; version=0.0.4");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    return httpd_resp_send(req, out, n);
}

static esp_err_t GET_share_history(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    static share_history_entry_t buf[SHARE_HISTORY_LEN];
    size_t n = share_history_copy(buf, SHARE_HISTORY_LEN);

    cJSON *root = cJSON_CreateObject();
    cJSON *acc = cJSON_CreateArray();
    cJSON *rej = cJSON_CreateArray();
    cJSON *ghs = cJSON_CreateArray();
    if (!root || !acc || !rej || !ghs) {
        cJSON_Delete(root); cJSON_Delete(acc); cJSON_Delete(rej); cJSON_Delete(ghs);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    for (size_t i = 0; i < n; i++) {
        cJSON_AddItemToArray(acc, cJSON_CreateNumber(buf[i].accepted));
        cJSON_AddItemToArray(rej, cJSON_CreateNumber(buf[i].rejected));
        cJSON_AddItemToArray(ghs, cJSON_CreateNumber(buf[i].ghs));
    }
    cJSON_AddNumberToObject(root, "intervalSeconds", 60);
    cJSON_AddItemToObject(root, "accepted", acc);
    cJSON_AddItemToObject(root, "rejected", rej);
    cJSON_AddItemToObject(root, "hashrateGhs", ghs);

    httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &history_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

esp_err_t register_metrics_api_endpoints(httpd_handle_t server, GlobalState *global_state)
{
    const httpd_uri_t uris[] = {
        {.uri = "/metrics",            .method = HTTP_GET, .handler = GET_metrics,       .user_ctx = global_state},
        {.uri = "/api/shares/history", .method = HTTP_GET, .handler = GET_share_history, .user_ctx = global_state},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t e = httpd_register_uri_handler(server, &uris[i]);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "failed to register %s: %s", uris[i].uri, esp_err_to_name(e));
            return e;
        }
    }
    return ESP_OK;
}
