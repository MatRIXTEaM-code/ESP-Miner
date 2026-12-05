#ifndef METRICS_API_H_
#define METRICS_API_H_

#include "esp_http_server.h"
#include "global_state.h"

/* GET /metrics (Prometheus text format) and GET /api/shares/history (JSON, last two hours by the minute). */
esp_err_t register_metrics_api_endpoints(httpd_handle_t server, GlobalState *global_state);

#endif /* METRICS_API_H_ */
