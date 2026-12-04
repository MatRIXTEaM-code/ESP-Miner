#ifndef MQTT_PUB_H_
#define MQTT_PUB_H_

#include <stdbool.h>
#include <stddef.h>

typedef struct GlobalState GlobalState;

/*
 * Publishes miner readings to an MQTT broker, with optional Home Assistant
 * auto-discovery. Off by default. Read-only: the miner only publishes, it never
 * subscribes to or acts on anything received from the broker.
 */
void mqtt_pub_start(GlobalState *global_state);

/* True while connected to the broker. */
bool mqtt_pub_connected(void);

/* Base topic currently in use (for the settings page). */
void mqtt_pub_get_base_topic(char *out, size_t cap);

#endif /* MQTT_PUB_H_ */
