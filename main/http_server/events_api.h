#ifndef EVENTS_API_H_
#define EVENTS_API_H_

#include "esp_http_server.h"

/* Register GET /api/events. Must be called before the generic API catch-all. */
esp_err_t register_events_api_endpoints(httpd_handle_t server, void *ctx);

#endif /* EVENTS_API_H_ */
