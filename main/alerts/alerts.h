#ifndef ALERTS_H_
#define ALERTS_H_

#include <stdbool.h>
#include <stddef.h>

typedef struct GlobalState GlobalState;

/* Sends important events to a web address (Discord, Slack or any URL that takes a JSON POST).
 * Off by default. Quiet hours hold back everything except errors. */
void alerts_start(GlobalState *global_state);

/* Send a test message now. Returns true when the web address answered with a 2xx code.
 * status_out (optional) receives the HTTP status, or 0 when it could not connect. */
bool alerts_send_test(int *status_out);

/* Re-read the time zone after a settings change. */
void alerts_apply_timezone(void);

/* Result of the most recent send, for the settings page. */
void alerts_last_result(int *status, long *seconds_ago, bool *ever_sent);

#endif /* ALERTS_H_ */
