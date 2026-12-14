#if defined(FIBER_HOST_LINUX) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "system.h"
#include "debug.h"
#include "fiber.h"
#include "intr_handler.h"
#include "timer.h"

#include <inttypes.h>

#ifdef STM32H750xx
#include "stm32h750xx.h"
#endif

enum
{
    CONSOLE_FAULT_FIBER = 0xC001u,
    CONSOLE_FAULT_CLOCK,
    CONSOLE_FAULT_OUTPUT
};

static _Alignas(16) uint8_t heartbeat_stack[FIBER_DEFAULT_STACK];

static void heartbeat(void * arg)
{
    (void)arg;
    timer_data_t timer;
    timer_start(&timer, 1000u);
    if (timer.status != TIMER_RUN) intr_handler_call_crash(CONSOLE_FAULT_CLOCK);
    if (debug_printk("Console test\r\n") != (int)(sizeof("Console test\r\n") - 1u))
    {
        intr_handler_call_crash(CONSOLE_FAULT_OUTPUT);
    }

    uint32_t counter = 0;
    for (;;)
    {
        if (timer_check(&timer))
        {
            timer_reload(&timer);
            if (timer.status != TIMER_RUN) intr_handler_call_crash(CONSOLE_FAULT_CLOCK);
            if (debug_printk("counter = %" PRIu32 "\r\n", counter++) <= 0)
            {
                intr_handler_call_crash(CONSOLE_FAULT_OUTPUT);
            }
        }
        fiber_yield();
    }
}

static void app_main(void)
{
    if (fiber_create_static(heartbeat, NULL, heartbeat_stack, sizeof(heartbeat_stack)) == NULL)
    {
        intr_handler_call_crash(CONSOLE_FAULT_FIBER);
    }
}
DECLARE_APPLICATION_SECTION(app_main);

static void console_idle(void)
{
#ifdef STM32H750xx
    __WFI();
#else
    const struct timespec pause = {.tv_nsec = 1000000L};
    nanosleep(&pause, NULL);
#endif
}
DECLARE_PROCESS_SECTION(console_idle);
