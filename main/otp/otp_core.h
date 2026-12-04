#ifndef OTP_CORE_H_
#define OTP_CORE_H_

/*
 * Portable TOTP / session-token primitives. No ESP-IDF dependencies except
 * the HMAC provider (otp_hmac), so this file can be unit-tested on a host.
 *
 * TOTP: RFC 6238 (HMAC-SHA1, 6 digits, 30 s step), RFC 4226 truncation.
 * Session tokens: base32(payload) "." base32(HMAC-SHA256(key, base32(payload)))
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OTP_TOTP_PERIOD_SEC      30
#define OTP_SECRET_BYTES         20
#define OTP_SECRET_B32_LEN       32   /* 20 bytes -> 32 chars (no NUL) */
#define OTP_SESSION_KEY_BYTES    32
#define OTP_SESSION_KEY_B32_LEN  52   /* 32 bytes -> 52 chars (no NUL) */
#define OTP_TOKEN_PAYLOAD_BYTES  12
#define OTP_TOKEN_MAX_LEN        74   /* 20 + '.' + 52 + NUL */
#define OTP_SESSION_TTL_SEC      (24u * 3600u)

typedef enum {
    OTP_HASH_SHA1,
    OTP_HASH_SHA256,
} otp_hash_t;

/* Provided by the platform (otp_hmac.c on the device, a test shim on a host).
 * out must hold 20 bytes for SHA1 and 32 bytes for SHA256. */
bool otp_hmac(otp_hash_t hash, const uint8_t *key, size_t key_len,
              const uint8_t *msg, size_t msg_len, uint8_t *out);

/* RFC 4648 base32, upper case, no padding.
 * Encode writes a NUL-terminated string and returns the number of characters
 * (excluding NUL), or 0 if out_cap is too small.
 * Decode is strict (upper case A-Z, 2-7 only) and returns the number of bytes
 * written, or 0 on any invalid character or if out_cap is too small. */
size_t otp_base32_encode(const uint8_t *in, size_t len, char *out, size_t out_cap);
size_t otp_base32_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap);

/* RFC 4226 HOTP value (SHA1), `digits` decimal digits. */
bool otp_hotp(const uint8_t *key, size_t key_len, uint64_t counter, int digits, uint32_t *out);

/*
 * Check a user supplied code (exactly 6 digits, spaces ignored) against the
 * steps now/30 - 1 .. now/30 + 1. A step is only accepted if it is newer than
 * *last_step (replay protection, RFC 6238 section 5.2). On success *last_step is
 * set to the accepted step. All three candidate codes are always computed.
 */
bool otp_totp_check(const uint8_t *key, size_t key_len, int64_t now,
                    const char *code, int64_t *last_step);

/* Session tokens. `out` must hold OTP_TOKEN_MAX_LEN bytes. */
bool otp_token_mint(const uint8_t key[OTP_SESSION_KEY_BYTES], uint32_t boot_id,
                    int64_t now, uint32_t ttl_sec, char *out, size_t out_cap);
bool otp_token_verify(const uint8_t key[OTP_SESSION_KEY_BYTES], uint32_t boot_id,
                      int64_t now, const char *token);

/* otpauth:// provisioning URI. Returns false if out_cap is too small. */
bool otp_build_uri(const char *issuer, const char *label, const char *secret_b32,
                   char *out, size_t out_cap);

#endif /* OTP_CORE_H_ */
