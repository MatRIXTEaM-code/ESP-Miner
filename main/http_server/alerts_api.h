#ifndef ALERTS_API_H_
#define ALERTS_API_H_

#include "esp_http_server.h"

/* /api/alerts (GET status+settings, PATCH settings) and /api/alerts/test (POST). */
esp_err_t register_alerts_api_endpoints(httpd_handle_t server, void *ctx);

#endif /* ALERTS_API_H_ */
