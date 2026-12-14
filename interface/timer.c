#include "timer.h"
#include "system.h"
#include "debug.h"

static device_t ms_timer;
static device_t us_timer;
static device_t rtc;

static bool_t timer_read(device_t * device, void * value, uint32_t size)
{
    return device_read_buffer(device, value, size) == size;
}

time_t timer_now(void)
{
    time_t value;
    return timer_read(&rtc, &value, sizeof(value)) ? value : 0;
}

void timer_set_rtc(time_t value)
{
    if (device_write_buffer(&rtc, (uint8_t *)&value, sizeof(value)) != sizeof(value))
    {
        DEBUG_PRINTK("Timer: RTC write did not complete\n");
    }
}

uint64_t timer_get_us(void)
{
    uint64_t value;
    device_t * device = us_timer.device_ptr != NULL ? &us_timer : &ms_timer;
    return timer_read(device, &value, sizeof(value)) ? value : 0;
}

uint32_t timer_get_ms(void)
{
    uint32_t value;
    return timer_read(&ms_timer, &value, sizeof(value)) ? value : 0;
}

void timer_init(void)
{
    if (ms_timer.device_ptr == NULL) device_open("/dev/timer0", &ms_timer);
    if (us_timer.device_ptr == NULL) device_open("/dev/timer1", &us_timer);
    if (rtc.device_ptr == NULL) device_open("/dev/rtc0", &rtc);
}

void timer_start(timer_data_t * timer_entry, uint32_t period)
{
    if (timer_entry == NULL) return;

    *timer_entry = (timer_data_t){.reload_ms = period, .status = TIMER_STOPPED};
    if (period > TIMER_MAX_PERIOD_MS)
    {
        DEBUG_PRINTK("Timer: period exceeds the wrap-safe limit\n");
        return;
    }

    uint32_t now;
    if (!timer_read(&ms_timer, &now, sizeof(now)))
    {
        DEBUG_PRINTK("Timer: millisecond clock read failed\n");
        return;
    }

    timer_entry->expire_ms = now + period;
    timer_entry->status = TIMER_RUN;
}

void timer_reload(timer_data_t * timer_entry)
{
    if (timer_entry != NULL) timer_start(timer_entry, timer_entry->reload_ms);
}

void timer_stop(timer_data_t * timer_entry)
{
    if (timer_entry != NULL) timer_entry->status = TIMER_STOPPED;
}

void timer_expire(timer_data_t * timer_entry)
{
    if (timer_entry != NULL) timer_entry->status = TIMER_EXPIRED;
}

bool_t timer_check(timer_data_t * timer_entry)
{
    if (timer_entry == NULL) return FALSE;

    (void)timer_get_counter(timer_entry);
    return timer_entry->status == TIMER_EXPIRED;
}

uint32_t timer_get_counter(timer_data_t * timer_entry)
{
    if (timer_entry == NULL || timer_entry->status != TIMER_RUN) return 0;

    uint32_t now;
    if (!timer_read(&ms_timer, &now, sizeof(now))) return 0;

    uint32_t remaining = timer_entry->expire_ms - now;
    if (remaining == 0 || remaining > TIMER_MAX_PERIOD_MS)
    {
        timer_entry->status = TIMER_EXPIRED;
        return 0;
    }
    return remaining;
}

DECLARE_INIT_CRITICAL_SECTION(timer_init);
