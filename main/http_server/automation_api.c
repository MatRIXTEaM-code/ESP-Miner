#include "automation_api.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_log.h"

#include "automation/automation.h"
#include "events/event_log.h"
#include "http_server.h"
#include "nvs_config.h"
#include "otp_api.h"

static const char *TAG = "automation_api";
static int automation_prebuffer_len = 768;

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *root)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &automation_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddStringToObject(root, "message", message);
    return send_json(req, status, root);
}

static esp_err_t GET_automation(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "hangEnabled", nvs_config_get_bool(NVS_CONFIG_AUTO_HANG_EN));
    cJSON_AddNumberToObject(root, "hangMinutes", nvs_config_get_u16(NVS_CONFIG_AUTO_HANG_MIN));
    cJSON_AddBoolToObject(root, "ecoEnabled", nvs_config_get_bool(NVS_CONFIG_AUTO_ECO_EN));
    cJSON_AddNumberToObject(root, "ecoStart", nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_START));
    cJSON_AddNumberToObject(root, "ecoEnd", nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_END));
    cJSON_AddNumberToObject(root, "ecoFrequency", nvs_config_get_float(NVS_CONFIG_AUTO_ECO_FREQ));
    cJSON_AddNumberToObject(root, "ecoVoltage", nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_VOLT));
    cJSON_AddBoolToObject(root, "ecoActive", automation_eco_active());
    cJSON_AddBoolToObject(root, "govEnabled", nvs_config_get_bool(NVS_CONFIG_AUTO_GOV_EN));
    cJSON_AddNumberToObject(root, "govTemp", nvs_config_get_u16(NVS_CONFIG_AUTO_GOV_TEMP));
    cJSON_AddBoolToObject(root, "govActive", automation_governor_active());
    cJSON_AddBoolToObject(root, "capEnabled", nvs_config_get_bool(NVS_CONFIG_AUTO_CAP_EN));
    cJSON_AddNumberToObject(root, "capWatts", nvs_config_get_u16(NVS_CONFIG_AUTO_CAP_W));
    cJSON_AddBoolToObject(root, "clockValid", time(NULL) >= 1735689600);
    return send_json(req, "200 OK", root);
}

static bool num_in(const cJSON *j, double lo, double hi)
{
    return cJSON_IsNumber(j) && j->valuedouble >= lo && j->valuedouble <= hi;
}

static esp_err_t PATCH_automation(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (otp_guard(req) != ESP_OK) {
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 512) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    char body[513];
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    body[received] = '\0';
    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(req, "400 Bad Request", "Invalid JSON");
    }

    const cJSON *hang_en = cJSON_GetObjectItem(json, "hangEnabled");
    const cJSON *hang_min = cJSON_GetObjectItem(json, "hangMinutes");
    const cJSON *eco_en = cJSON_GetObjectItem(json, "ecoEnabled");
    const cJSON *eco_s = cJSON_GetObjectItem(json, "ecoStart");
    const cJSON *eco_e = cJSON_GetObjectItem(json, "ecoEnd");
    const cJSON *eco_f = cJSON_GetObjectItem(json, "ecoFrequency");
    const cJSON *eco_v = cJSON_GetObjectItem(json, "ecoVoltage");
    const cJSON *gov_en = cJSON_GetObjectItem(json, "govEnabled");
    const cJSON *gov_t = cJSON_GetObjectItem(json, "govTemp");
    const cJSON *cap_en = cJSON_GetObjectItem(json, "capEnabled");
    const cJSON *cap_w = cJSON_GetObjectItem(json, "capWatts");

    const char *err = NULL;
    if ((hang_en && !cJSON_IsBool(hang_en)) || (eco_en && !cJSON_IsBool(eco_en)) || (gov_en && !cJSON_IsBool(gov_en)) || (cap_en && !cJSON_IsBool(cap_en))) {
        err = "Expected true or false";
    } else if (hang_min && !num_in(hang_min, 5, 240)) {
        err = "Restart time must be between 5 and 240 minutes";
    } else if ((eco_s && !num_in(eco_s, 0, 1439)) || (eco_e && !num_in(eco_e, 0, 1439))) {
        err = "Eco window times must be between 00:00 and 23:59";
    } else if (eco_f && !(num_in(eco_f, 0, 0) || num_in(eco_f, 100, 1200))) {
        err = "Eco frequency must be 0 (unchanged) or between 100 and 1200 MHz";
    } else if (eco_v && !(num_in(eco_v, 0, 0) || num_in(eco_v, 800, 1500))) {
        err = "Eco voltage must be 0 (unchanged) or between 800 and 1500 mV";
    } else if (gov_t && !num_in(gov_t, 55, 80)) {
        err = "Temperature limit must be between 55 and 80 C";
    } else if (cap_w && !(num_in(cap_w, 0, 0) || num_in(cap_w, 5, 60))) {
        err = "Power cap must be between 5 and 60 W";
    } else if (cJSON_IsTrue(cap_en) && !cap_w && nvs_config_get_u16(NVS_CONFIG_AUTO_CAP_W) < 5) {
        err = "Set a power cap in watts first";
    } else if (cJSON_IsTrue(cap_en) && cap_w && cap_w->valuedouble < 5) {
        err = "Set a power cap in watts first";
    } else if (cJSON_IsTrue(eco_en)) {
        /* Needs either a lower frequency or a lower voltage, otherwise it would do nothing. */
        float f = eco_f ? (float) eco_f->valuedouble : nvs_config_get_float(NVS_CONFIG_AUTO_ECO_FREQ);
        uint16_t v = eco_v ? (uint16_t) eco_v->valuedouble : nvs_config_get_u16(NVS_CONFIG_AUTO_ECO_VOLT);
        if (f <= 0.0f && v == 0) {
            err = "Set an eco frequency or voltage first";
        }
    }
    if (err) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", err);
    }

    if (hang_min) { nvs_config_set_u16(NVS_CONFIG_AUTO_HANG_MIN, (uint16_t) hang_min->valuedouble); }
    if (eco_s) { nvs_config_set_u16(NVS_CONFIG_AUTO_ECO_START, (uint16_t) eco_s->valuedouble); }
    if (eco_e) { nvs_config_set_u16(NVS_CONFIG_AUTO_ECO_END, (uint16_t) eco_e->valuedouble); }
    if (eco_f) { nvs_config_set_float(NVS_CONFIG_AUTO_ECO_FREQ, (float) eco_f->valuedouble); }
    if (eco_v) { nvs_config_set_u16(NVS_CONFIG_AUTO_ECO_VOLT, (uint16_t) eco_v->valuedouble); }
    if (cap_w) { nvs_config_set_u16(NVS_CONFIG_AUTO_CAP_W, (uint16_t) cap_w->valuedouble); }
    if (cap_en) { nvs_config_set_bool(NVS_CONFIG_AUTO_CAP_EN, cJSON_IsTrue(cap_en)); }
    if (gov_t) { nvs_config_set_u16(NVS_CONFIG_AUTO_GOV_TEMP, (uint16_t) gov_t->valuedouble); }
    if (hang_en) { nvs_config_set_bool(NVS_CONFIG_AUTO_HANG_EN, cJSON_IsTrue(hang_en)); }
    if (eco_en) { nvs_config_set_bool(NVS_CONFIG_AUTO_ECO_EN, cJSON_IsTrue(eco_en)); }
    if (gov_en) { nvs_config_set_bool(NVS_CONFIG_AUTO_GOV_EN, cJSON_IsTrue(gov_en)); }
    event_log_add(EVENT_INFO, "Automation settings changed");
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, "200 OK", root);
}

esp_err_t register_automation_api_endpoints(httpd_handle_t server, void *ctx)
{
    const httpd_uri_t uris[] = {
        {.uri = "/api/automation", .method = HTTP_GET,   .handler = GET_automation,   .user_ctx = ctx},
        {.uri = "/api/automation", .method = HTTP_PATCH, .handler = PATCH_automation, .user_ctx = ctx},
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
