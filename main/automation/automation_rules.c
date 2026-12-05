#include "automation_rules.h"

bool auto_hang_check(auto_hang_t *h, uint64_t shares, int64_t now_s, bool should_work, int minutes)
{
    if (!h) { return false; }
    if (!h->primed || shares != h->last_shares || !should_work) {
        h->primed = true;
        h->last_shares = shares;
        h->last_change_s = now_s;
        return false;
    }
    return minutes > 0 && (now_s - h->last_change_s) >= (int64_t) minutes * 60;
}

float auto_eco_freq(float base, float eco)
{
    return eco < base ? eco : base;
}

uint16_t auto_eco_volt(uint16_t base, uint16_t eco)
{
    return eco < base ? eco : base;
}

float auto_limit_next(float cur_mhz, float base_mhz, bool over, bool cool,
                      float step_mhz, float floor_mhz, int *hot_count)
{
    int local = 0;
    if (!hot_count) { hot_count = &local; }
    if (over) {
        if (++(*hot_count) >= 2) {
            *hot_count = 0;
            float n = cur_mhz - step_mhz;
            if (n < floor_mhz) { n = floor_mhz; }
            return n < cur_mhz ? n : cur_mhz;
        }
        return cur_mhz;
    }
    *hot_count = 0;
    if (cool && cur_mhz < base_mhz) {
        float n = cur_mhz + step_mhz;
        return n > base_mhz ? base_mhz : n;
    }
    return cur_mhz;
}

float auto_gov_next(float cur_mhz, float base_mhz, float temp_c, float limit_c,
                    float step_mhz, float floor_mhz, int *hot_count)
{
    return auto_limit_next(cur_mhz, base_mhz, temp_c > limit_c, temp_c < limit_c - 6.0f,
                           step_mhz, floor_mhz, hot_count);
}
