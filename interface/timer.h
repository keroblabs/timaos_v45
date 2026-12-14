#ifndef TIMA_TIMER_H
#define TIMA_TIMER_H

#include "types.h"

#define TIMER_INIT 0x00
#define TIMER_OFF 0x00
#define TIMER_RUN 0x01
#define TIMER_STOPPED 0x02
#define TIMER_EXPIRED 0x04
#define TIMER_MAX_PERIOD_MS ((uint32_t)INT32_MAX)

typedef struct
{
    uint32_t reload_ms;
    uint32_t expire_ms;
    uint32_t status;
} timer_data_t;

// Clock getters return zero if unavailable or if the device returns a short read.
time_t timer_now(void);
void timer_set_rtc(time_t value);
uint32_t timer_get_ms(void);
uint64_t timer_get_us(void);

// Opens timer0 for milliseconds, timer1 for microseconds (timer0 on legacy
// boards), and optionally rtc0. Called by system startup before sharing handles.
void timer_init(void);

// Use software timers from task or fiber context. Serialize access to shared
// entries, and start or zero-initialize before use.
// Periods greater than TIMER_MAX_PERIOD_MS or a failed clock read leave it stopped.
void timer_start(timer_data_t * timer_entry, uint32_t period);
void timer_reload(timer_data_t * timer_entry);
void timer_stop(timer_data_t * timer_entry);
void timer_expire(timer_data_t * timer_entry);

// Expiry is inclusive and latches once observed. Check within half the tick
// range after the deadline so wraparound can be distinguished from a future time.
bool_t timer_check(timer_data_t * timer_entry);
// Remaining milliseconds, or zero when stopped, expired, or unreadable.
uint32_t timer_get_counter(timer_data_t * timer_entry);

#endif // TIMA_TIMER_H
