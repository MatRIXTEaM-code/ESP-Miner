#ifndef OTP_SHA1_H_
#define OTP_SHA1_H_

#include <stddef.h>
#include <stdint.h>

/* Self-contained HMAC-SHA1 (FIPS 180-4 / RFC 2104). Only used for TOTP, where
 * SHA-1 is mandated by authenticator apps; it does not depend on the mbedTLS
 * configuration (SHA-1 may be compiled out of newer ESP-IDF builds). */
void otp_hmac_sha1(const uint8_t *key, size_t key_len,
                   const uint8_t *msg, size_t msg_len, uint8_t out[20]);

#endif /* OTP_SHA1_H_ */
