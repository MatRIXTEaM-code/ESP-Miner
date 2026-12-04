#ifndef EVENT_MONITOR_H_
#define EVENT_MONITOR_H_

typedef struct GlobalState GlobalState;

/* Starts the monitor task: logs state changes, sensor sanity problems and efficiency drift. */
void event_monitor_start(GlobalState *global_state);

/* Call after the user changes frequency, voltage or fan settings: the "usual efficiency" is learned again. */
void event_monitor_reset_baseline(void);

#endif /* EVENT_MONITOR_H_ */
