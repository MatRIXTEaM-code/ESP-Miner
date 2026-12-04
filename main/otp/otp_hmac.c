/*
 * Device HMAC provider for otp_core.
 *  - HMAC-SHA1 (TOTP): self-contained implementation (otp_sha1.c)
 *  - HMAC-SHA256 (session tokens): PSA Crypto, same pattern as sv2_noise.c
 */
#include "otp_core.h"
#include "otp_sha1.h"

#include <string.h>

#include "esp_log.h"
#include "psa/crypto.h"

static const char *TAG = "otp_hmac";

static bool hmac_sha256_psa(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t *out)
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);

    psa_key_id_t key_id = 0;
    psa_status_t status = psa_import_key(&attributes, key, key_len, &key_id);
    psa_reset_key_attributes(&attributes);

    size_t output_len = 0;
    if (status == PSA_SUCCESS) {
        status = psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, msg_len, out, 32, &output_len);
    }
    if (key_id != 0) {
        psa_destroy_key(key_id);
    }

    if (status != PSA_SUCCESS || output_len != 32) {
        ESP_LOGE(TAG, "HMAC-SHA256 failed: %ld", (long) status);
        return false;
    }
    return true;
}

bool otp_hmac(otp_hash_t hash, const uint8_t *key, size_t key_len,
              const uint8_t *msg, size_t msg_len, uint8_t *out)
{
    switch (hash) {
    case OTP_HASH_SHA1:
        otp_hmac_sha1(key, key_len, msg, msg_len, out);
        return true;
    case OTP_HASH_SHA256:
        return hmac_sha256_psa(key, key_len, msg, msg_len, out);
    }
    return false;
}
