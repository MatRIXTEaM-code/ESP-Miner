#ifndef ALERT_RULES_H_
#define ALERT_RULES_H_

#include <stdbool.h>
#include <stdint.h>

#include "events/event_log.h"

/* Pure helpers (no hardware calls) so they can be tested on a PC. */

/* Which events become alerts. mode 1 = warnings and errors, 2 = errors only.
 * A few "recovered" and "restarted" info events are always worth hearing about. */
bool alert_rule_wanted(event_level_t level, const char *msg, int mode);

/* True when minute_of_day (0..1439) is inside the quiet window. start == end means no quiet hours.
 * Windows may cross midnight, e.g. 23:00 to 07:00. */
bool alert_rule_in_quiet(int minute_of_day, int start_min, int end_min);

/* Errors are urgent and are never held back by quiet hours. */
bool alert_rule_urgent(event_level_t level);

#endif /* ALERT_RULES_H_ */
