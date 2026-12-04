#ifndef MQTT_API_H_
#define MQTT_API_H_

#include "esp_http_server.h"

/* Register /api/mqtt (GET status+settings, PATCH settings). Must be called before the generic API catch-all. */
esp_err_t register_mqtt_api_endpoints(httpd_handle_t server, void *ctx);

#endif /* MQTT_API_H_ */
