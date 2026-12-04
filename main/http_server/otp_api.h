#ifndef OTP_API_H_
#define OTP_API_H_

#include "esp_http_server.h"

typedef struct GlobalState GlobalState;

/* Register the OTP endpoints (under /api/otp). Must be called before the generic API catch-all. */
esp_err_t register_otp_api_endpoints(httpd_handle_t server, void *ctx, GlobalState *global_state);

/*
 * Access check for state changing API calls.
 *
 * Returns ESP_OK when the request may proceed: OTP is disabled, the device is in
 * AP setup mode, or the request carries a valid session token (X-OTP-Session) or
 * a fresh TOTP code (X-TOTP). Otherwise a JSON error (401/429/503) has already
 * been sent and ESP_FAIL is returned; the caller should just `return ESP_OK;`.
 */
esp_err_t otp_guard(httpd_req_t *req);

#endif /* OTP_API_H_ */
