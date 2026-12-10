#include "events_api.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "events/event_log.h"
#include "events/reboot_log.h"
#include "events/daily_log.h"
#include "esp_core_dump.h"
#include "esp_partition.h"
#include "esp_system.h"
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

static const char *reason_name(uint8_t r)
{
    switch ((esp_reset_reason_t) r) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "crash (panic)";
        case ESP_RST_INT_WDT:   return "watchdog (interrupt)";
        case ESP_RST_TASK_WDT:  return "watchdog (task)";
        case ESP_RST_WDT:       return "watchdog";
        case ESP_RST_BROWNOUT:  return "brownout (power dip)";
        case ESP_RST_EXT:       return "reset button";
        case ESP_RST_DEEPSLEEP: return "deep sleep wake";
        default:                return "other";
    }
}

static bool coredump_location(const esp_partition_t **part, size_t *addr, size_t *size)
{
    if (esp_core_dump_image_check() != ESP_OK) {
        return false;
    }
    if (esp_core_dump_image_get(addr, size) != ESP_OK || *size == 0) {
        return false;
    }
    *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (!*part || *addr < (*part)->address || *addr + *size > (*part)->address + (*part)->size) {
        return false;
    }
    return true;
}

/* GET /api/reboots -> {"coredumpBytes": n, "reboots": [{seq,time,totalUptime,ranFor,reason}, ...]} oldest first */
static esp_err_t GET_reboots(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    reboot_record_t recs[REBOOT_LOG_MAX];
    size_t n = reboot_log_read(recs, REBOOT_LOG_MAX);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!root || !arr) {
        cJSON_Delete(root);
        cJSON_Delete(arr);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    const esp_partition_t *part = NULL;
    size_t addr = 0, size = 0;
    cJSON_AddNumberToObject(root, "coredumpBytes", coredump_location(&part, &addr, &size) ? (double) size : 0);
    cJSON_AddItemToObject(root, "reboots", arr);
    for (size_t i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            break;
        }
        cJSON_AddNumberToObject(o, "seq", recs[i].seq);
        cJSON_AddNumberToObject(o, "time", (double) recs[i].time);
        cJSON_AddNumberToObject(o, "totalUptime", (double) recs[i].total_uptime_s);
        /* how long the previous run lasted, as far as the stored lifetime uptime knows */
        double ran = (i > 0 && recs[i].total_uptime_s >= recs[i - 1].total_uptime_s)
                         ? (double) (recs[i].total_uptime_s - recs[i - 1].total_uptime_s) : -1;
        cJSON_AddNumberToObject(o, "ranFor", ran);
        cJSON_AddStringToObject(o, "reason", reason_name(recs[i].reason));
        cJSON_AddItemToArray(arr, o);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &events_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

/* GET /api/dailylog -> {"days": [{day,hashrate,power,tempMax,accepted,rejected,upMin}, ...]} oldest first, day = local days since 1970 */
static esp_err_t GET_dailylog(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    daily_record_t *recs = heap_caps_malloc(sizeof(daily_record_t) * DAILY_LOG_MAX, MALLOC_CAP_SPIRAM);
    if (!recs) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    size_t n = daily_log_read(recs, DAILY_LOG_MAX);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!root || !arr) {
        free(recs);
        cJSON_Delete(root);
        cJSON_Delete(arr);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddItemToObject(root, "days", arr);
    for (size_t i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            break;
        }
        cJSON_AddNumberToObject(o, "day", recs[i].day);
        cJSON_AddNumberToObject(o, "hashrate", recs[i].hash_avg);
        cJSON_AddNumberToObject(o, "power", recs[i].power_avg);
        cJSON_AddNumberToObject(o, "tempMax", recs[i].temp_max);
        cJSON_AddNumberToObject(o, "accepted", recs[i].accepted);
        cJSON_AddNumberToObject(o, "rejected", recs[i].rejected);
        cJSON_AddNumberToObject(o, "upMin", recs[i].up_min);
        cJSON_AddItemToArray(arr, o);
    }
    free(recs);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &events_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

/* GET /api/history -> {"step":600,"points":[{t,h,p,c,v,f,a,r}, ...]} oldest first, last 24 hours.
 * t unix time, h hashrate GH/s, p power W, c ASIC C, v regulator C, f fan %, a accepted, r rejected (per 10 min) */
static esp_err_t GET_history(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    history_point_t *pts = heap_caps_malloc(sizeof(history_point_t) * HISTORY_MAX, MALLOC_CAP_SPIRAM);
    if (!pts) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    size_t n = history_read(pts, HISTORY_MAX);
    time_t now = time(NULL);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!root || !arr) {
        free(pts);
        cJSON_Delete(root);
        cJSON_Delete(arr);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    cJSON_AddNumberToObject(root, "step", HISTORY_STEP_S);
    cJSON_AddItemToObject(root, "points", arr);
    for (size_t i = 0; i < n; i++) {
        if (now > 1735689600 && (int64_t) pts[i].time < (int64_t) now - 86400) {
            continue; /* older than 24 hours */
        }
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            break;
        }
        cJSON_AddNumberToObject(o, "t", pts[i].time);
        cJSON_AddNumberToObject(o, "h", pts[i].hash / 10.0);
        cJSON_AddNumberToObject(o, "p", pts[i].power / 10.0);
        cJSON_AddNumberToObject(o, "c", pts[i].temp / 10.0);
        cJSON_AddNumberToObject(o, "v", pts[i].vr / 10.0);
        cJSON_AddNumberToObject(o, "f", pts[i].fan);
        cJSON_AddNumberToObject(o, "a", pts[i].accepted);
        cJSON_AddNumberToObject(o, "r", pts[i].rejected);
        cJSON_AddItemToArray(arr, o);
    }
    free(pts);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = HTTP_send_json(req, root, &events_prebuffer_len);
    cJSON_Delete(root);
    return res;
}

/* GET /api/coredump -> the saved crash dump (ELF), 404 when there is none */
static esp_err_t GET_coredump(httpd_req_t *req)
{
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    const esp_partition_t *part = NULL;
    size_t addr = 0, size = 0;
    if (!coredump_location(&part, &addr, &size)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No crash dump saved");
    }
    uint8_t *buf = malloc(1024);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"bitaxe-coredump.elf\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    set_cors_headers(req);
    esp_err_t res = ESP_OK;
    size_t off = addr - part->address;
    size_t left = size;
    while (left > 0) {
        size_t chunk = left > 1024 ? 1024 : left;
        if (esp_partition_read(part, off, buf, chunk) != ESP_OK ||
            httpd_resp_send_chunk(req, (const char *) buf, chunk) != ESP_OK) {
            res = ESP_FAIL;
            break;
        }
        off += chunk;
        left -= chunk;
    }
    free(buf);
    if (res == ESP_OK) {
        httpd_resp_send_chunk(req, NULL, 0);
    }
    return res;
}

esp_err_t register_events_api_endpoints(httpd_handle_t server, void *ctx)
{
    const httpd_uri_t uri = {.uri = "/api/events", .method = HTTP_GET, .handler = GET_events, .user_ctx = ctx};
    esp_err_t e = httpd_register_uri_handler(server, &uri);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s: %s", uri.uri, esp_err_to_name(e));
    }
    const httpd_uri_t uri_reboots = {.uri = "/api/reboots", .method = HTTP_GET, .handler = GET_reboots, .user_ctx = ctx};
    const httpd_uri_t uri_coredump = {.uri = "/api/coredump", .method = HTTP_GET, .handler = GET_coredump, .user_ctx = ctx};
    if (httpd_register_uri_handler(server, &uri_reboots) != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s", uri_reboots.uri);
    }
    const httpd_uri_t uri_daily = {.uri = "/api/dailylog", .method = HTTP_GET, .handler = GET_dailylog, .user_ctx = ctx};
    const httpd_uri_t uri_hist = {.uri = "/api/history", .method = HTTP_GET, .handler = GET_history, .user_ctx = ctx};
    if (httpd_register_uri_handler(server, &uri_hist) != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s", uri_hist.uri);
    }
    if (httpd_register_uri_handler(server, &uri_daily) != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s", uri_daily.uri);
    }
    if (httpd_register_uri_handler(server, &uri_coredump) != ESP_OK) {
        ESP_LOGE(TAG, "failed to register %s", uri_coredump.uri);
    }
    return e;
}
