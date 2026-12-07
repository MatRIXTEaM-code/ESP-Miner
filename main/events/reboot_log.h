#ifndef REBOOT_LOG_H_
#define REBOOT_LOG_H_

#include <stddef.h>
#include <stdint.h>

#define REBOOT_LOG_MAX 10

typedef struct {
    uint32_t seq;            /* boot number, counts up forever */
    int64_t  time;           /* unix time of the boot, 0 when the clock was not set yet */
    uint64_t total_uptime_s; /* lifetime uptime stored when this boot started */
    uint8_t  reason;         /* esp_reset_reason_t */
} reboot_record_t;

/* Call once per boot, after NVS is up. Writes one small record to flash (about 10 per day at worst). */
void reboot_log_record_boot(void);

/* Copies the stored boots, oldest first. Returns how many. */
size_t reboot_log_read(reboot_record_t *out, size_t max);

#endif /* REBOOT_LOG_H_ */
