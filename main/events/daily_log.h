#ifndef DAILY_LOG_H_
#define DAILY_LOG_H_

#include <stddef.h>
#include <stdint.h>

#define DAILY_LOG_MAX 90

typedef struct {
    uint32_t day;         /* local days since 1970-01-01 */
    float    hash_avg;    /* average hashrate, GH/s */
    float    power_avg;   /* average power, W */
    float    temp_max;    /* highest ASIC temperature, C */
    uint32_t accepted;
    uint32_t rejected;
    uint16_t up_min;      /* minutes the miner was running that day */
    uint16_t samples;     /* minutes averaged into hash_avg and power_avg */
} daily_record_t;

typedef struct GlobalState GlobalState;

/* Call once a minute from the event monitor. Does nothing until the clock is set. Flash is written
 * when the day changes and every 3 hours (about 8 small writes a day). */
void daily_log_tick(GlobalState *gs);

/* Copies the stored days plus today so far, oldest first. Returns how many. */
size_t daily_log_read(daily_record_t *out, size_t max);

#endif /* DAILY_LOG_H_ */
