#ifndef AUTOMATION_H_
#define AUTOMATION_H_

#include <stdbool.h>

#include "global_state.h"

/* Optional helpers, every one off unless switched on in Settings. They only ever lower
 * frequency or voltage, or restart a miner that has stopped finding shares. */
void automation_start(GlobalState *global_state);

/* For the status page. */
bool automation_eco_active(void);
bool automation_governor_active(void);

#endif /* AUTOMATION_H_ */
