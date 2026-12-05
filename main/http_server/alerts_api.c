#include "alerts_api.h"

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"

#include "alerts/alerts.h"
#include "events/event_log.h"
#include "http_server.h"
#include "nvs_config.h"
#include "otp_api.h"

static const char *TAG = "alerts_api";
static int alerts_prebuffer_len = 512;

#define URL_MAX 255
#define TZ_MAX 48

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *root)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &alerts_prebuffer_len);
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

static bool url_ok(const char *u)
{
    return !strncmp(u, "https://", 8) && strlen(u) > 12;
}

/* Only the host is shown back, never the path: the path holds the secret token. */
static void host_only(const char *url, char *out, size_t cap)
{
    out[0] = '\0';
    if (strncmp(url, "https://", 8) != 0) {
        return;
    }
    const char *h = url + 8;
    size_t n = strcspn(h, "/?");
    if (n >= cap) { n = cap - 1; }
    memcpy(out, h, n);
    out[n] = '\0';
}

static const char *TZ_ALLOWED[] = {
    "GMT0BST,M3.5.0/1,M10.5.0/10",       /* UK, Ireland, Portugal */
    "CET-1CEST,M3.5.0,M10.5.0/3",        /* Central Europe */
    "EET-2EEST,M3.5.0/3,M10.5.0/4",      /* Eastern Europe */
    "EST5EDT,M3.2.0,M11.1.0",            /* US Eastern */
    "CST6CDT,M3.2.0,M11.1.0",            /* US Central */
    "MST7MDT,M3.2.0,M11.1.0",            /* US Mountain */
    "PST8PDT,M3.2.0,M11.1.0",            /* US Pacific */
    "AEST-10AEDT,M10.1.0,M4.1.0/3",      /* Sydney, Melbourne */
    "UTC0",
};

static bool tz_ok(const char *tz)
{
    for (size_t i = 0; i < sizeof(TZ_ALLOWED) / sizeof(TZ_ALLOWED[0]); i++) {
        if (strcmp(tz, TZ_ALLOWED[i]) == 0) {
            return true;
        }
    }
    return false;
}

static esp_err_t GET_alerts(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    char *url = nvs_config_get_string(NVS_CONFIG_ALERT_URL);
    char *tz = nvs_config_get_string(NVS_CONFIG_ALERT_TZ);
    char host[80];
    host_only(url ? url : "", host, sizeof(host));

    int status = 0;
    long ago = -1;
    bool ever = false;
    alerts_last_result(&status, &ago, &ever);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        free(url); free(tz);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "enabled", nvs_config_get_bool(NVS_CONFIG_ALERT_ENABLED));
    cJSON_AddBoolToObject(root, "hasUrl", url && url[0]);
    cJSON_AddStringToObject(root, "urlHost", host);
    cJSON_AddNumberToObject(root, "mode", nvs_config_get_u16(NVS_CONFIG_ALERT_MODE));
    cJSON_AddBoolToObject(root, "quietEnabled", nvs_config_get_bool(NVS_CONFIG_ALERT_QUIET));
    cJSON_AddNumberToObject(root, "quietStart", nvs_config_get_u16(NVS_CONFIG_ALERT_QSTART));
    cJSON_AddNumberToObject(root, "quietEnd", nvs_config_get_u16(NVS_CONFIG_ALERT_QEND));
    cJSON_AddBoolToObject(root, "digestEnabled", nvs_config_get_bool(NVS_CONFIG_ALERT_DIGEST));
    cJSON_AddBoolToObject(root, "weeklyEnabled", nvs_config_get_bool(NVS_CONFIG_ALERT_WEEKLY));
    cJSON_AddNumberToObject(root, "digestMinute", nvs_config_get_u16(NVS_CONFIG_ALERT_DIGEST_MIN));
    cJSON_AddStringToObject(root, "timezone", tz ? tz : "");
    cJSON_AddBoolToObject(root, "everSent", ever);
    cJSON_AddNumberToObject(root, "lastStatus", status);
    cJSON_AddNumberToObject(root, "lastSecondsAgo", (double) ago);
    free(url); free(tz);
    return send_json(req, "200 OK", root);
}

static esp_err_t PATCH_alerts(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (otp_guard(req) != ESP_OK) {
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 768) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    char body[769];
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    body[received] = '\0';
    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(req, "400 Bad Request", "Invalid JSON");
    }

    const cJSON *enabled = cJSON_GetObjectItem(json, "enabled");
    const cJSON *url = cJSON_GetObjectItem(json, "url");
    const cJSON *mode = cJSON_GetObjectItem(json, "mode");
    const cJSON *qen = cJSON_GetObjectItem(json, "quietEnabled");
    const cJSON *qs = cJSON_GetObjectItem(json, "quietStart");
    const cJSON *qe = cJSON_GetObjectItem(json, "quietEnd");
    const cJSON *tz = cJSON_GetObjectItem(json, "timezone");
    const cJSON *den = cJSON_GetObjectItem(json, "digestEnabled");
    const cJSON *dmin = cJSON_GetObjectItem(json, "digestMinute");
    const cJSON *wen = cJSON_GetObjectItem(json, "weeklyEnabled");

    const char *err = NULL;
    if (url && (!cJSON_IsString(url) || strlen(url->valuestring) > URL_MAX ||
                (url->valuestring[0] && strcmp(url->valuestring, "-") != 0 && !url_ok(url->valuestring)))) {
        err = "The web address must start with https:// (max 255 characters)";
    } else if (mode && (!cJSON_IsNumber(mode) || (mode->valuedouble != 1 && mode->valuedouble != 2))) {
        err = "Level must be 1 (warnings and errors) or 2 (errors only)";
    } else if ((qen && !cJSON_IsBool(qen)) || (enabled && !cJSON_IsBool(enabled))) {
        err = "Expected true or false";
    } else if ((qs && (!cJSON_IsNumber(qs) || qs->valuedouble < 0 || qs->valuedouble > 1439)) ||
               (qe && (!cJSON_IsNumber(qe) || qe->valuedouble < 0 || qe->valuedouble > 1439))) {
        err = "Quiet hours must be times between 00:00 and 23:59";
    } else if ((den && !cJSON_IsBool(den)) || (wen && !cJSON_IsBool(wen)) ||
               (dmin && (!cJSON_IsNumber(dmin) || dmin->valuedouble < 0 || dmin->valuedouble > 1439))) {
        err = "Digest time must be between 00:00 and 23:59";
    } else if (tz && (!cJSON_IsString(tz) || strlen(tz->valuestring) >= TZ_MAX || !tz_ok(tz->valuestring))) {
        err = "Unknown time zone";
    } else if (enabled && cJSON_IsTrue(enabled)) {
        char *cur = nvs_config_get_string(NVS_CONFIG_ALERT_URL);
        bool clearing = url && strcmp(url->valuestring, "-") == 0;
        const char *effective = (url && url->valuestring[0] && !clearing) ? url->valuestring : (clearing ? "" : (cur ? cur : ""));
        if (!effective[0]) {
            err = "Enter the web address first";
        }
        free(cur);
    }
    if (err) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", err);
    }

    /* An empty or missing address keeps the stored one. Send "-" to remove it (and switch alerts off). */
    if (url && url->valuestring[0]) {
        if (strcmp(url->valuestring, "-") == 0) {
            nvs_config_set_string(NVS_CONFIG_ALERT_URL, "");
            nvs_config_set_bool(NVS_CONFIG_ALERT_ENABLED, false);
        } else {
            nvs_config_set_string(NVS_CONFIG_ALERT_URL, url->valuestring);
        }
    }
    if (mode) { nvs_config_set_u16(NVS_CONFIG_ALERT_MODE, (uint16_t) mode->valuedouble); }
    if (qen) { nvs_config_set_bool(NVS_CONFIG_ALERT_QUIET, cJSON_IsTrue(qen)); }
    if (qs) { nvs_config_set_u16(NVS_CONFIG_ALERT_QSTART, (uint16_t) qs->valuedouble); }
    if (qe) { nvs_config_set_u16(NVS_CONFIG_ALERT_QEND, (uint16_t) qe->valuedouble); }
    if (den) { nvs_config_set_bool(NVS_CONFIG_ALERT_DIGEST, cJSON_IsTrue(den)); }
    if (wen) { nvs_config_set_bool(NVS_CONFIG_ALERT_WEEKLY, cJSON_IsTrue(wen)); }
    if (dmin) { nvs_config_set_u16(NVS_CONFIG_ALERT_DIGEST_MIN, (uint16_t) dmin->valuedouble); }
    if (tz) { nvs_config_set_string(NVS_CONFIG_ALERT_TZ, tz->valuestring); alerts_apply_timezone(); }
    if (enabled) {
        char *now = nvs_config_get_string(NVS_CONFIG_ALERT_URL);
        bool have = now && now[0];
        free(now);
        nvs_config_set_bool(NVS_CONFIG_ALERT_ENABLED, cJSON_IsTrue(enabled) && have);
        event_log_add(EVENT_INFO, "Alerts turned %s", (cJSON_IsTrue(enabled) && have) ? "on" : "off");
    } else {
        event_log_add(EVENT_INFO, "Alert settings changed");
    }
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, "200 OK", root);
}

static esp_err_t POST_alerts_test(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (otp_guard(req) != ESP_OK) {
        return ESP_OK;
    }
    int status = 0;
    bool ok = alerts_send_test(&status);
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "ok", ok);
    cJSON_AddNumberToObject(root, "status", status);
    return send_json(req, "200 OK", root);
}

esp_err_t register_alerts_api_endpoints(httpd_handle_t server, void *ctx)
{
    const httpd_uri_t uris[] = {
        {.uri = "/api/alerts",      .method = HTTP_GET,   .handler = GET_alerts,       .user_ctx = ctx},
        {.uri = "/api/alerts",      .method = HTTP_PATCH, .handler = PATCH_alerts,     .user_ctx = ctx},
        {.uri = "/api/alerts/test", .method = HTTP_POST,  .handler = POST_alerts_test, .user_ctx = ctx},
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
