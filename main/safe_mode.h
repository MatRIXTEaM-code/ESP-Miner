#ifndef SAFE_MODE_H_
#define SAFE_MODE_H_

#include <stdbool.h>

// true when the miner has crashed 3 times in a row. Optional features (event monitor, alerts,
// MQTT, automation, share history) are then not started so mining and the web page keep working.
// Cleared by a power cycle, a restart from the web page, or a firmware update.
extern bool g_safe_mode;

#endif /* SAFE_MODE_H_ */
