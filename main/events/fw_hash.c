#include "fw_hash.h"

#include <stdlib.h>

#include "psa/crypto.h"

struct fw_hash {
    psa_hash_operation_t op;
    bool failed;
};

fw_hash_t *fw_hash_begin(void)
{
    if (psa_crypto_init() != PSA_SUCCESS) {
        return NULL;
    }
    fw_hash_t *h = calloc(1, sizeof(*h));
    if (!h) {
        return NULL;
    }
    h->op = psa_hash_operation_init();
    if (psa_hash_setup(&h->op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        free(h);
        return NULL;
    }
    return h;
}

void fw_hash_update(fw_hash_t *h, const void *data, size_t len)
{
    if (h && !h->failed && psa_hash_update(&h->op, data, len) != PSA_SUCCESS) {
        h->failed = true;
    }
}

bool fw_hash_finish_hex(fw_hash_t *h, char *out, size_t out_cap)
{
    if (!h) {
        return false;
    }
    uint8_t digest[32];
    size_t len = 0;
    bool ok = !h->failed && out_cap >= 65 && psa_hash_finish(&h->op, digest, sizeof(digest), &len) == PSA_SUCCESS && len == 32;
    if (!ok) {
        psa_hash_abort(&h->op);
    } else {
        static const char HEX[] = "0123456789abcdef";
        for (int i = 0; i < 32; i++) {
            out[i * 2] = HEX[digest[i] >> 4];
            out[i * 2 + 1] = HEX[digest[i] & 15];
        }
        out[64] = '\0';
    }
    free(h);
    return ok;
}

void fw_hash_abort(fw_hash_t *h)
{
    if (h) {
        psa_hash_abort(&h->op);
        free(h);
    }
}
