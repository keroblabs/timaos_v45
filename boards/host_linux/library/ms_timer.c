#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "system.h"

static struct timespec start_time;
static bool_t clock_started;

static void host_timer_init(uint32_t index)
{
    (void)index;
    if (clock_started) return;

    if (clock_gettime(CLOCK_MONOTONIC, &start_time) != 0)
    {
        perror("host timer: clock_gettime");
        return;
    }
    clock_started = TRUE;
}

static uint32_t host_timer_read(uint32_t index, uint8_t * buffer, uint32_t size)
{
    if (!clock_started || buffer == NULL) return 0;
    if (!((index == 0 && size == sizeof(uint32_t)) || (index == 1 && size == sizeof(uint64_t))))
    {
        return 0;
    }

    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        perror("host timer: clock_gettime");
        return 0;
    }

    time_t seconds = now.tv_sec - start_time.tv_sec;
    long nanoseconds = now.tv_nsec - start_time.tv_nsec;
    if (nanoseconds < 0)
    {
        seconds--;
        nanoseconds += 1000000000L;
    }
    uint64_t microseconds = (uint64_t)seconds * 1000000u + (uint64_t)(nanoseconds / 1000L);
    if (index == 0)
    {
        uint32_t milliseconds = (uint32_t)(microseconds / 1000u);
        memcpy(buffer, &milliseconds, sizeof(milliseconds));
    }
    else
    {
        memcpy(buffer, &microseconds, sizeof(microseconds));
    }
    return size;
}

static bool_t host_timer_validate(uint32_t index)
{
    return index <= 1u;
}

static const device_data_t timer_device = {
    .name = "timer*",
    .init = host_timer_init,
    .validate = host_timer_validate,
    .rx_channel = host_timer_read,
};
DECLARE_DEVICE_SECTION(timer_device);
