#include "alert_rules.h"

#include <string.h>

static const char *const RECOVERY_PREFIXES[] = {
    "Miner started",
    "Pool connected",
    "Overheat protection cleared",
    "Hardware fault cleared",
    "Power fault cleared",
    "Fan 1 is turning again",
    "Efficiency back to normal",
    "Hashing again",
    "Back on the primary pool",
    "Pool responses are normal again",
    "New best share",
};

bool alert_rule_wanted(event_level_t level, const char *msg, int mode)
{
    if (level == EVENT_ERROR) {
        return true;
    }
    if (mode == 2) {
        return false;
    }
    if (level == EVENT_WARN) {
        return true;
    }
    for (size_t i = 0; i < sizeof(RECOVERY_PREFIXES) / sizeof(RECOVERY_PREFIXES[0]); i++) {
        if (strncmp(msg, RECOVERY_PREFIXES[i], strlen(RECOVERY_PREFIXES[i])) == 0) {
            return true;
        }
    }
    return false;
}

bool alert_rule_in_quiet(int m, int start_min, int end_min)
{
    if (start_min == end_min || start_min < 0 || end_min < 0 || start_min > 1439 || end_min > 1439) {
        return false;
    }
    if (start_min < end_min) {
        return m >= start_min && m < end_min;
    }
    return m >= start_min || m < end_min;
}

bool alert_rule_urgent(event_level_t level)
{
    return level == EVENT_ERROR;
}
