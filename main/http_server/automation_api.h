#ifndef AUTOMATION_API_H_
#define AUTOMATION_API_H_

#include "esp_http_server.h"

/* /api/automation (GET settings + status, PATCH settings). */
esp_err_t register_automation_api_endpoints(httpd_handle_t server, void *ctx);

#endif /* AUTOMATION_API_H_ */
