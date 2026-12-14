#include "debug.h"
#include "system.h"
#include "timer.h"

#include <assert.h>

static bool_t tests_ran;
static unsigned irq_depth;

void _cpu_disable_irq(void)
{
    irq_depth++;
}

void _cpu_enable_irq(void)
{
    assert(irq_depth > 0);
    irq_depth--;
}

static unsigned console_opens;
static unsigned console_writes;
static uint32_t console_write_size;
static bool_t console_pending;
static bool_t console_has_byte;
static bool_t check_truncation;

static void console_init(uint32_t index)
{
    assert(index == 0);
    console_opens++;
}

static uint32_t console_read(uint32_t index, uint8_t * data, uint32_t size)
{
    (void)index;
    if (data == NULL) return console_pending;

    assert(size == 1);
    data[0] = '\0';
    return console_has_byte ? 1u : 0u;
}

static uint32_t console_write(uint32_t index, uint8_t * data, uint32_t size)
{
    (void)index;
    assert(irq_depth == 0);
    console_writes++;
    console_write_size = size;
    assert(debug_printk("recursive write") < 0);
    if (check_truncation)
    {
        assert(size == 2047 && data[0] == '0' && data[size - 1] == '0');
        return size - 1;
    }
    return size;
}

static const device_data_t console = {
    .name = "test-console",
    .init = console_init,
    .rx_channel = console_read,
    .tx_channel = console_write,
};
DECLARE_DEVICE_SECTION(console);

static void test_debug(void)
{
    assert(console_opens == 1);
    debug_init();
    assert(console_opens == 1);

    unsigned writes = console_writes;
    check_truncation = TRUE;
    assert(debug_printk("%03000d", 7) == 2046);
    check_truncation = FALSE;
    assert(console_writes == writes + 1 && console_write_size == 2047);
    assert(debug_printk("ok") == 2);

    char input = 'x';
    console_pending = TRUE;
    assert(!debug_read_input(&input) && input == 'x');
    console_has_byte = TRUE;
    assert(debug_read_input(&input) && input == '\0');
    assert(!debug_read_input(NULL));
}

static bool_t split_clock;
static bool_t short_read;
static unsigned clock_opens[2];
static uint32_t now_ms;
static const uint64_t now_us = UINT64_C(0x100000005);

static bool_t clock_validate(uint32_t index)
{
    return index == 0 || (index == 1 && split_clock);
}

static void clock_init(uint32_t index)
{
    assert(clock_validate(index));
    clock_opens[index]++;
}

static uint32_t clock_read(uint32_t index, uint8_t * data, uint32_t size)
{
    if (data == NULL) return 0;
    if (short_read)
    {
        data[0] = 0xFF;
        return 1;
    }
    if (index == 0 && size == sizeof(now_ms))
    {
        memcpy(data, &now_ms, sizeof(now_ms));
        return sizeof(now_ms);
    }
    if (index == (split_clock ? 1u : 0u) && size == sizeof(now_us))
    {
        memcpy(data, &now_us, sizeof(now_us));
        return sizeof(now_us);
    }
    return 0;
}

static const device_data_t clock_device = {
    .name = "timer*",
    .init = clock_init,
    .validate = clock_validate,
    .rx_channel = clock_read,
};
DECLARE_DEVICE_SECTION(clock_device);

static void test_timers(void)
{
    assert(clock_opens[0] == 1 && clock_opens[1] == (unsigned)split_clock);
    timer_Init();
    assert(clock_opens[0] == 1 && clock_opens[1] == (unsigned)split_clock);
    assert(timer_get_US() == now_us);
    assert(timer_Now() == 0); // No RTC on this backend.

    timer_data_t timer = {0};
    assert(!timer_Check(&timer) && timer_Get_Counter(&timer) == 0);
    now_ms = UINT32_MAX - 2u;
    timer_Start(&timer, 5);
    assert(timer_Get_Counter(&timer) == 5 && !timer_Check(&timer));
    now_ms = 1;
    assert(timer_Get_Counter(&timer) == 1 && !timer_Check(&timer));
    now_ms = 2;
    assert(timer_Check(&timer) && timer_Get_Counter(&timer) == 0);
    now_ms = UINT32_MAX - 2u;
    assert(timer_Check(&timer)); // Observed expiry does not re-arm after wrap.

    timer_Reload(&timer);
    assert(timer_Get_Counter(&timer) == 5 && !timer_Check(&timer));
    timer_Stop(&timer);
    assert(!timer_Check(&timer) && timer_Get_Counter(&timer) == 0);
    timer_Expire(&timer);
    assert(timer_Check(&timer) && timer_Get_Counter(&timer) == 0);

    now_ms = 17;
    timer_Start(&timer, TIMER_MAX_PERIOD_MS);
    assert(timer_Get_Counter(&timer) == TIMER_MAX_PERIOD_MS && !timer_Check(&timer));
    timer_Start(&timer, TIMER_MAX_PERIOD_MS + 1u);
    assert(timer.status == TIMER_STOPPED && !timer_Check(&timer));

    timer_Start(&timer, 0);
    short_read = TRUE;
    assert(timer_get_MS() == 0 && timer_get_US() == 0);
    assert(!timer_Check(&timer) && timer.status == TIMER_RUN);
    timer_data_t retry;
    timer_Start(&retry, 10);
    assert(retry.status == TIMER_STOPPED && !timer_Check(&retry));

    short_read = FALSE;
    assert(timer_get_MS() == now_ms && timer_Check(&timer));
    timer_Reload(&retry);
    assert(timer_Get_Counter(&retry) == 10);
}

static void run_tests(void)
{
    test_debug();
    test_timers();
    tests_ran = TRUE;
    System_PowerDown();
}
DECLARE_APPLICATION_SECTION(run_tests);

int main(int argc, char ** argv)
{
    (void)argv;
    split_clock = argc == 1;
    assert(debug_printk("before init") == 0);
    system_Startup();
    assert(tests_ran && irq_depth == 0);
    puts("interface tests passed");
    return 0;
}
