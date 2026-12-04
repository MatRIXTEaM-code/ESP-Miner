#ifndef EVENT_LOG_H_
#define EVENT_LOG_H_

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

typedef enum {
    EVENT_INFO = 0,
    EVENT_WARN = 1,
    EVENT_ERROR = 2,
} event_level_t;

#define EVENT_MSG_MAX 96

typedef struct {
    uint32_t id;          /* increases by one per event, never reused until reboot */
    int64_t  time;        /* unix time, 0 when the clock was not set yet */
    uint32_t uptime_s;
    uint8_t  level;
    char     msg[EVENT_MSG_MAX];
} event_entry_t;

/* Safe to call from any task, any time after event_log_init(). Never blocks for long. */
void event_log_add(event_level_t level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/*
 * Copy events with id > after_id into out (oldest first), at most max entries.
 * Returns the number copied. *newest_id is set to the id of the newest event (0 if none).
 */
size_t event_log_read(uint32_t after_id, event_entry_t *out, size_t max, uint32_t *newest_id);

void event_log_init(void);

#endif /* EVENT_LOG_H_ */
