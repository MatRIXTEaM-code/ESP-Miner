#ifndef FW_HASH_H_
#define FW_HASH_H_

#include <stdbool.h>
#include <stddef.h>

/* Streaming SHA-256 of an uploaded file, so the owner can compare it with the published value. */
typedef struct fw_hash fw_hash_t;

fw_hash_t *fw_hash_begin(void);                                   /* NULL if it could not start */
void fw_hash_update(fw_hash_t *h, const void *data, size_t len);
/* Writes 64 hex characters + NUL into out (needs 65 bytes) and frees h. false on failure. */
bool fw_hash_finish_hex(fw_hash_t *h, char *out, size_t out_cap);
void fw_hash_abort(fw_hash_t *h);                                 /* frees h without a result */

#endif /* FW_HASH_H_ */
