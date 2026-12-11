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

/* Writes how much of the settings storage is used into the event log (call once the clock/event log are up). */
void daily_log_report_storage(void);

/* Call once a minute from the event monitor. Does nothing until the clock is set. Flash is written
 * when the day changes and every 3 hours (about 8 small writes a day). */
void daily_log_tick(GlobalState *gs);

/* 24 hour history: one point per 20 minutes, kept across restarts (flash written once an hour). */
#define HISTORY_MAX 72
#define HISTORY_STEP_S 1200

typedef struct {
    uint32_t time;     /* unix time at the end of the slot */
    uint16_t hash;     /* average hashrate, GH/s x 10 */
    uint16_t power;    /* average power, W x 10 */
    int16_t  temp;     /* average ASIC temperature, C x 10 */
    uint8_t  fan;      /* average fan, % */
    uint8_t  accepted; /* shares accepted in the slot (saturates at 255) */
    uint8_t  rejected;
    uint8_t  pad;
} __attribute__((packed)) history_point_t; /* 14 bytes */

/* Copies the stored points, oldest first. Returns how many. */
size_t history_read(history_point_t *out, size_t max);

/* Copies the stored days plus today so far, oldest first. Returns how many. */
size_t daily_log_read(daily_record_t *out, size_t max);

#endif /* DAILY_LOG_H_ */
