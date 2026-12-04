/* Host-only HMAC provider for otp_core tests (OpenSSL). */
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include "../../main/otp/otp_core.h"
#include "../../main/otp/otp_sha1.h"

bool otp_hmac(otp_hash_t hash, const uint8_t *key, size_t key_len,
              const uint8_t *msg, size_t msg_len, uint8_t *out)
{
    if (hash == OTP_HASH_SHA1) {
        otp_hmac_sha1(key, key_len, msg, msg_len, out); /* code under test */
        return true;
    }
    unsigned int len = 0;
    return HMAC(EVP_sha256(), key, (int) key_len, msg, msg_len, out, &len) != NULL;
}
