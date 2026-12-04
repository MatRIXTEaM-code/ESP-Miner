#include "otp_api.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_log.h"

#include "global_state.h"
#include "http_server.h"
#include "otp/otp.h"
#include "events/event_log.h"

static const char *TAG = "otp_api";

static GlobalState *GLOBAL_STATE;
static int otp_prebuffer_len = 256;

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *root)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &otp_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message, bool otp_required)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddStringToObject(root, "message", message);
    if (otp_required) {
        cJSON_AddBoolToObject(root, "otpRequired", true);
    }
    return send_json(req, status, root);
}

static bool read_header(httpd_req_t *req, const char *name, char *out, size_t out_cap)
{
    size_t len = httpd_req_get_hdr_value_len(req, name);
    if (len == 0 || len + 1 > out_cap) {
        return false;
    }
    return httpd_req_get_hdr_value_str(req, name, out, out_cap) == ESP_OK;
}

esp_err_t otp_guard(httpd_req_t *req)
{
    if (!otp_is_enabled()) {
        return ESP_OK;
    }

    /* Setup mode: the clock is not synced, so OTP could never be satisfied and
     * the owner would be locked out of fixing WiFi. */
    if (GLOBAL_STATE && GLOBAL_STATE->SYSTEM_MODULE.ap_enabled) {
        return ESP_OK;
    }

    if (otp_rate_blocked()) {
        send_error(req, "429 Too Many Requests", "Too many failed attempts. Try again in 5 minutes.", true);
        return ESP_FAIL;
    }

    if (!otp_clock_ok()) {
        send_error(req, "503 Service Unavailable",
                   "The clock is not synced yet, so OTP cannot be checked. Try again in a minute.", true);
        return ESP_FAIL;
    }

    bool presented = false;

    char session[OTP_TOKEN_MAX_LEN + 8];
    if (read_header(req, "X-OTP-Session", session, sizeof(session))) {
        presented = true;
        if (otp_verify_session(session)) {
            return ESP_OK;
        }
    }

    char code[16];
    if (read_header(req, "X-TOTP", code, sizeof(code))) {
        presented = true;
        if (otp_validate_totp(code)) {
            return ESP_OK;
        }
    }

    /* Only a credential that was presented and wrong counts as a failure, so
     * an unauthenticated UI poll cannot lock the owner out. */
    if (presented) {
        otp_rate_record_failure();
        event_log_add(EVENT_WARN, "Request refused: wrong or expired OTP code");
    }
    send_error(req, "401 Unauthorized", "OTP required", true);
    return ESP_FAIL;
}

/* ---- handlers ------------------------------------------------------------ */

static esp_err_t GET_otp_status(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddBoolToObject(root, "enabled", otp_is_enabled());
    cJSON_AddBoolToObject(root, "clockSynced", otp_clock_ok());
    return send_json(req, "200 OK", root);
}

static esp_err_t POST_otp_enroll(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (otp_is_enabled()) {
        return send_error(req, "409 Conflict", "OTP is already enabled", false);
    }

    char secret[OTP_SECRET_B32_LEN + 1];
    char uri[160];
    esp_err_t err = otp_enroll_begin(secret, sizeof(secret), uri, sizeof(uri));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "enrollment failed: %s", esp_err_to_name(err));
        return send_error(req, "500 Internal Server Error", "Could not start enrollment", false);
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddStringToObject(root, "secret", secret);
    cJSON_AddStringToObject(root, "uri", uri);
    return send_json(req, "200 OK", root);
}

static esp_err_t PATCH_otp(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (req->content_len == 0 || req->content_len > 128) {
        return send_error(req, "400 Bad Request", "Invalid request body", false);
    }
    char body[129];
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        return send_error(req, "400 Bad Request", "Invalid request body", false);
    }
    body[received] = '\0';

    cJSON *json = cJSON_Parse(body);
    const cJSON *enabled = json ? cJSON_GetObjectItem(json, "enabled") : NULL;
    if (!cJSON_IsBool(enabled)) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", "Expected {\"enabled\": true|false}", false);
    }
    bool want_enabled = cJSON_IsTrue(enabled);
    cJSON_Delete(json);

    if (otp_rate_blocked()) {
        return send_error(req, "429 Too Many Requests", "Too many failed attempts. Try again in 5 minutes.", true);
    }
    if (!otp_clock_ok()) {
        return send_error(req, "503 Service Unavailable",
                          "The clock is not synced yet, so OTP cannot be checked. Try again in a minute.", true);
    }

    char code[16];
    if (!read_header(req, "X-TOTP", code, sizeof(code))) {
        return send_error(req, "401 Unauthorized", "X-TOTP header required", true);
    }

    esp_err_t err;
    if (want_enabled) {
        err = otp_enroll_commit(code);
    } else {
        if (!otp_is_enabled()) {
            return send_error(req, "409 Conflict", "OTP is not enabled", false);
        }
        err = otp_disable(code);
    }

    if (err == ESP_ERR_INVALID_RESPONSE) {
        otp_rate_record_failure();
        return send_error(req, "401 Unauthorized", "Invalid code", true);
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_error(req, "409 Conflict", "No enrollment in progress (or OTP already enabled)", false);
    }
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "Could not save OTP settings", false);
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    event_log_add(EVENT_INFO, otp_is_enabled() ? "OTP login turned on" : "OTP login turned off");
    cJSON_AddBoolToObject(root, "enabled", otp_is_enabled());
    return send_json(req, "200 OK", root);
}

static esp_err_t POST_otp_session(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    if (!otp_is_enabled()) {
        return send_error(req, "409 Conflict", "OTP is not enabled", false);
    }
    if (otp_rate_blocked()) {
        return send_error(req, "429 Too Many Requests", "Too many failed attempts. Try again in 5 minutes.", true);
    }
    if (!otp_clock_ok()) {
        return send_error(req, "503 Service Unavailable",
                          "The clock is not synced yet, so OTP cannot be checked. Try again in a minute.", true);
    }

    char code[16];
    if (!read_header(req, "X-TOTP", code, sizeof(code))) {
        return send_error(req, "401 Unauthorized", "X-TOTP header required", true);
    }
    if (!otp_validate_totp(code)) {
        otp_rate_record_failure();
        event_log_add(EVENT_WARN, "Sign-in refused: wrong OTP code");
        return send_error(req, "401 Unauthorized", "Invalid code", true);
    }

    char token[OTP_TOKEN_MAX_LEN];
    uint32_t ttl = 0;
    if (otp_mint_session(token, sizeof(token), &ttl) != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "Could not create a session", false);
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    event_log_add(EVENT_INFO, "Signed in with OTP");
    cJSON_AddStringToObject(root, "token", token);
    cJSON_AddNumberToObject(root, "ttlSeconds", ttl);
    cJSON_AddNumberToObject(root, "expiresAt", (double) time(NULL) + ttl);
    return send_json(req, "200 OK", root);
}

esp_err_t register_otp_api_endpoints(httpd_handle_t server, void *ctx, GlobalState *global_state)
{
    GLOBAL_STATE = global_state;

    const httpd_uri_t uris[] = {
        {.uri = "/api/otp/status",  .method = HTTP_GET,   .handler = GET_otp_status,  .user_ctx = ctx},
        {.uri = "/api/otp/enroll",  .method = HTTP_POST,  .handler = POST_otp_enroll, .user_ctx = ctx},
        {.uri = "/api/otp",         .method = HTTP_PATCH, .handler = PATCH_otp,       .user_ctx = ctx},
        {.uri = "/api/otp/session", .method = HTTP_POST,  .handler = POST_otp_session, .user_ctx = ctx},
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "failed to register %s: %s", uris[i].uri, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}
