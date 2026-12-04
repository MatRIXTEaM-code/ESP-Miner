#ifndef OTP_H_
#define OTP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "otp_core.h"

/*
 * TOTP login for the web UI / REST API.
 *
 * - Enrollment: otp_enroll_begin() creates a pending secret (RAM only) and
 *   returns it for the authenticator app. otp_enroll_commit() verifies a first
 *   code against it, then persists secret + session key and enables OTP.
 * - Once enabled, mutating API calls need either a session token
 *   (X-OTP-Session) or a fresh TOTP code (X-TOTP).
 * - Time: TOTP needs a correct clock. See otp_clock_ok().
 */

#define OTP_ISSUER "Bitaxe"

void otp_init(void);

bool otp_is_enabled(void);

/* True once the system clock holds a plausible date (set via SNTP or pool ntime). */
bool otp_clock_ok(void);

/* Enrollment (only while OTP is disabled). Both buffers are NUL terminated. */
esp_err_t otp_enroll_begin(char *secret_b32, size_t secret_cap, char *uri, size_t uri_cap);
esp_err_t otp_enroll_commit(const char *code);

/* Turn OTP off after a valid code; wipes secret and session key (all sessions die). */
esp_err_t otp_disable(const char *code);

/* Validate against the active secret. Persists the replay counter on success. */
bool otp_validate_totp(const char *code);

/* Session tokens (24 h). `out` must hold OTP_TOKEN_MAX_LEN bytes. */
esp_err_t otp_mint_session(char *out, size_t out_cap, uint32_t *ttl_sec);
bool otp_verify_session(const char *token);

/* Brute force protection: 5 failures within 60 s block attempts for 5 min. */
bool otp_rate_blocked(void);
void otp_rate_record_failure(void);

#endif /* OTP_H_ */
