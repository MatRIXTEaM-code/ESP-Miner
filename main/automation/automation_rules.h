#ifndef AUTOMATION_RULES_H_
#define AUTOMATION_RULES_H_

#include <stdbool.h>
#include <stdint.h>

/* Pure helpers (no hardware calls) so they can be tested on a PC.
 * Everything here can only ever lower frequency or voltage, never raise above the saved base. */

typedef struct {
    uint64_t last_shares;
    int64_t last_change_s;
    bool primed;
} auto_hang_t;

/* True when no new share has been accepted for `minutes` while the miner should be working.
 * Call about once a second. Resets itself when shares move or the miner is not expected to work. */
bool auto_hang_check(auto_hang_t *h, uint64_t shares, int64_t now_s, bool should_work, int minutes);

/* Eco target is never above the base value. */
float auto_eco_freq(float base, float eco);
uint16_t auto_eco_volt(uint16_t base, uint16_t eco);

/* Thermal governor. Returns the new frequency.
 * Above limit_c for two checks in a row: step down (never below floor_mhz).
 * Below limit_c - 6: step back up toward base_mhz. In between: hold. */
float auto_gov_next(float cur_mhz, float base_mhz, float temp_c, float limit_c,
                    float step_mhz, float floor_mhz, int *hot_count);

/* Shared limiter (temperature and/or power cap). `over` = a limit is exceeded, `cool` = every enabled limit
 * is comfortably below its threshold. Two `over` checks in a row step down; `cool` steps back up to base. */
float auto_limit_next(float cur_mhz, float base_mhz, bool over, bool cool,
                      float step_mhz, float floor_mhz, int *hot_count);

#endif
