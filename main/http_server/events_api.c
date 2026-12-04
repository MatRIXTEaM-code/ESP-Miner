#include "events_api.h"

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"

#include "events/event_log.h"
#include "http_server.h"

static const char *TAG = "events_api";
static int events_prebuffer_len = 4096;

#define MAX_PER_REQUEST 80

static const char *level_name(uint8_t l)
{
    return l == EVENT_ERROR ? "error" : (l == EVENT_WARN ? "warn" : "info");
}

/* GET /api/events?after=<id>  ->  {"newest": id, "events": [{id,time,uptime,level,message}, ...]} */
static esp_err_t GET_events(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    uint32_t after = 0;
    char query[48];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[16];
        if (httpd_query_key_value(query, "after", val, sizeof(val)) == ESP_OK) {
            after = (uint32_t) strtoul(val, NULL, 10);
        }
    }

    event_entry_t *buf = malloc(sizeof(event_entry_t) * MAX_PER_REQUEST);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    uint32_t newest = 0;
    size_t n = event_log_read(after, buf, MAX_PER_REQUEST, &newest);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!root || !arr) {
        cJSON_Delete(root);
        cJSON_Delete(arr);
        free(buf);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddNumberToObject(root, "newest", newest);
    cJSON_AddItemToObject(root, "events", arr);
    for (size_t i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            break;
        }
        cJSON_AddNumberToObject(o, "id", buf[i].id);
        cJSON_AddNumberToObject(o, "time", (double) buf[i].time);
        cJSON_AddNumberToObject(o, "uptime", buf[i].uptime_s);
        cJSON_AddStringToObject(o, "level", level_name(buf[i].level));
        cJSON_AddStringToObject(o, "message", buf[i].msg);
        cJSON_AddItemToArray(arr, o);
    }
    free(buf);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &events_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

esp_err_t register_events_api_endpoints(httpd_handle_t server, void *ctx)
{
    const httpd_uri_t uri = {.uri = "/api/events", .method = HTTP_GET, .handler = GET_events, .user_ctx = ctx};
    esp_err_t e = httpd_register_uri_handler(server, &uri);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s: %s", uri.uri, esp_err_to_name(e));
    }
    return e;
}
