#include "mqtt_api.h"

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"

#include "http_server.h"
#include "mqtt/mqtt_pub.h"
#include "nvs_config.h"
#include "otp_api.h"

static const char *TAG = "mqtt_api";
static int mqtt_prebuffer_len = 512;

#define URI_MAX 128
#define USER_MAX 64
#define PASS_MAX 96
#define TOPIC_MAX 80

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *root)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &mqtt_prebuffer_len);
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

static bool uri_ok(const char *u)
{
    return !strncmp(u, "mqtt://", 7) || !strncmp(u, "mqtts://", 8) || !strncmp(u, "ws://", 5) || !strncmp(u, "wss://", 6);
}

static esp_err_t GET_mqtt(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    char *uri = nvs_config_get_string(NVS_CONFIG_MQTT_URI);
    char *user = nvs_config_get_string(NVS_CONFIG_MQTT_USER);
    char *pass = nvs_config_get_string(NVS_CONFIG_MQTT_PASS);
    char *topic = nvs_config_get_string(NVS_CONFIG_MQTT_TOPIC);
    char base[96];
    mqtt_pub_get_base_topic(base, sizeof(base));

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        free(uri); free(user); free(pass); free(topic);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "enabled", nvs_config_get_bool(NVS_CONFIG_MQTT_ENABLED));
    cJSON_AddStringToObject(root, "uri", uri ? uri : "");
    cJSON_AddStringToObject(root, "user", user ? user : "");
    cJSON_AddBoolToObject(root, "hasPassword", pass && pass[0]); /* the password itself is never sent */
    cJSON_AddStringToObject(root, "topic", topic ? topic : "");
    cJSON_AddStringToObject(root, "baseTopic", base);
    cJSON_AddNumberToObject(root, "seconds", nvs_config_get_u16(NVS_CONFIG_MQTT_SECONDS));
    cJSON_AddBoolToObject(root, "homeAssistant", nvs_config_get_bool(NVS_CONFIG_MQTT_HA));
    cJSON_AddBoolToObject(root, "allowControl", nvs_config_get_bool(NVS_CONFIG_MQTT_CONTROL));
    cJSON_AddBoolToObject(root, "connected", mqtt_pub_connected());
    free(uri); free(user); free(pass); free(topic);
    return send_json(req, "200 OK", root);
}

static esp_err_t PATCH_mqtt(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (otp_guard(req) != ESP_OK) {
        return ESP_OK;
    }

    if (req->content_len == 0 || req->content_len > 640) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    char body[641];
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        return send_error(req, "400 Bad Request", "Invalid request body");
    }
    body[received] = '\0';

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(req, "400 Bad Request", "Invalid JSON");
    }

    /* Validate everything first, then write, so a bad field changes nothing. */
    const cJSON *uri = cJSON_GetObjectItem(json, "uri");
    const cJSON *user = cJSON_GetObjectItem(json, "user");
    const cJSON *pass = cJSON_GetObjectItem(json, "password");
    const cJSON *topic = cJSON_GetObjectItem(json, "topic");
    const cJSON *secs = cJSON_GetObjectItem(json, "seconds");
    const cJSON *ha = cJSON_GetObjectItem(json, "homeAssistant");
    const cJSON *enabled = cJSON_GetObjectItem(json, "enabled");
    const cJSON *ctl = cJSON_GetObjectItem(json, "allowControl");

    const char *err = NULL;
    if (uri && (!cJSON_IsString(uri) || strlen(uri->valuestring) > URI_MAX ||
                (uri->valuestring[0] && !uri_ok(uri->valuestring)))) {
        err = "Address must start with mqtt:// or mqtts:// (max 128 characters)";
    } else if (user && (!cJSON_IsString(user) || strlen(user->valuestring) >= USER_MAX)) {
        err = "User name too long";
    } else if (pass && (!cJSON_IsString(pass) || strlen(pass->valuestring) >= PASS_MAX)) {
        err = "Password too long";
    } else if (topic && (!cJSON_IsString(topic) || strlen(topic->valuestring) >= TOPIC_MAX)) {
        err = "Topic too long";
    } else if (secs && (!cJSON_IsNumber(secs) || secs->valuedouble < 5 || secs->valuedouble > 3600)) {
        err = "Interval must be 5 to 3600 seconds";
    } else if ((ha && !cJSON_IsBool(ha)) || (enabled && !cJSON_IsBool(enabled)) || (ctl && !cJSON_IsBool(ctl))) {
        err = "Expected true or false";
    } else if (enabled && cJSON_IsTrue(enabled)) {
        /* Refuse to switch on with no usable address. */
        char *cur = nvs_config_get_string(NVS_CONFIG_MQTT_URI);
        const char *effective = uri ? uri->valuestring : (cur ? cur : "");
        if (!effective[0]) {
            err = "Enter the broker address first";
        }
        free(cur);
    }
    if (err) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", err);
    }

    if (uri) { nvs_config_set_string(NVS_CONFIG_MQTT_URI, uri->valuestring); }
    if (user) { nvs_config_set_string(NVS_CONFIG_MQTT_USER, user->valuestring); }
    /* An empty or missing password keeps the stored one. Send "-" to clear it. */
    if (pass && pass->valuestring[0]) {
        nvs_config_set_string(NVS_CONFIG_MQTT_PASS, strcmp(pass->valuestring, "-") == 0 ? "" : pass->valuestring);
    }
    if (topic) { nvs_config_set_string(NVS_CONFIG_MQTT_TOPIC, topic->valuestring); }
    if (secs) { nvs_config_set_u16(NVS_CONFIG_MQTT_SECONDS, (uint16_t) secs->valuedouble); }
    if (ha) { nvs_config_set_bool(NVS_CONFIG_MQTT_HA, cJSON_IsTrue(ha)); }
    if (ctl) { nvs_config_set_bool(NVS_CONFIG_MQTT_CONTROL, cJSON_IsTrue(ctl)); }
    if (enabled) { nvs_config_set_bool(NVS_CONFIG_MQTT_ENABLED, cJSON_IsTrue(enabled)); }
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, "200 OK", root);
}

esp_err_t register_mqtt_api_endpoints(httpd_handle_t server, void *ctx)
{
    const httpd_uri_t uris[] = {
        {.uri = "/api/mqtt", .method = HTTP_GET,   .handler = GET_mqtt,   .user_ctx = ctx},
        {.uri = "/api/mqtt", .method = HTTP_PATCH, .handler = PATCH_mqtt, .user_ctx = ctx},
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
