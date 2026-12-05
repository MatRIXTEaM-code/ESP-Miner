#ifndef SHARE_HISTORY_H_
#define SHARE_HISTORY_H_

#include <stddef.h>
#include <stdint.h>

#include "global_state.h"

#define SHARE_HISTORY_LEN 120   /* one entry per minute, two hours */

typedef struct {
    uint16_t accepted;   /* shares accepted during that minute */
    uint16_t rejected;
    uint16_t ghs;        /* 1-minute hashrate in GH/s at the end of the minute */
} share_history_entry_t;

/* RAM only, lost on restart. */
void share_history_start(GlobalState *global_state);

/* Copies up to max entries, oldest first. Returns how many. */
size_t share_history_copy(share_history_entry_t *out, size_t max);

#endif
