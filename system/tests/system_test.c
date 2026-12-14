#include "system.h"
#include "debug.h"
#include "heap.h"
#include "std_driver.h"

#include <assert.h>
#include <stddef.h>

int debug_printk(const char * format, ...)
{
    (void)format;
    return 0;
}

#ifdef USE_FIBER
#include "fiber.h"

static uint32_t irq_mask;
static unsigned switch_requests;
static bool_t locked_before_fiber_init;
static bool_t fiber_started_before_heap;
static uint32_t tick_period;
static const fiber_cb_t * test_callbacks;

static void port_init(uint32_t period_ms, const fiber_cb_t * cb)
{
    assert(test_callbacks == NULL);
    fiber_started_before_heap = heap_size() == 0;
    assert(fiber_started_before_heap || locked_before_fiber_init);
    assert(period_ms == (DEFAULT_PREEMPTION_TIME_MS == 0 ? 1u : DEFAULT_PREEMPTION_TIME_MS));
    assert(cb != NULL && cb->tick_isr != NULL && cb->sched_swap != NULL &&
           cb->current_is_terminating != NULL && cb->trampoline != NULL);
    tick_period = period_ms;
    test_callbacks = cb;
}

static bool_t port_stack(stack_op_t operation, stack_data_t * stack_data)
{
    assert(stack_data != NULL);
    switch (operation)
    {
        case FIBER_STACK_INIT:
            stack_data->stack_base = (uint8_t *)stack_data->stack_base + stack_data->stack_size;
            return TRUE;

        case FIBER_STACK_ALLOCATE:
        {
            if (stack_data->stack_size > UINT32_MAX) return FALSE;
            void * allocation = heap_malloc((uint32_t)stack_data->stack_size);
            if (allocation == NULL) return FALSE;
            stack_data->stack_base = allocation;
            stack_data->allocation = allocation;
            return TRUE;
        }

        case FIBER_STACK_FREE:
            if (!heap_free(stack_data->allocation)) return FALSE;
            *stack_data = (stack_data_t){0};
            return TRUE;

        default:
            return FALSE;
    }
}

static uint32_t port_irq_lock(void)
{
    if (test_callbacks == NULL) locked_before_fiber_init = TRUE;
    uint32_t saved = irq_mask;
    irq_mask = 1;
    return saved;
}

static void port_irq_unlock(uint32_t saved)
{
    assert(irq_mask == 1);
    irq_mask = saved;
}

static void port_request_switch(void)
{
    switch_requests++;
}

static _Noreturn void port_fatal(uint32_t code)
{
    (void)code;
    abort();
}

static fiber_driver_t fiber_api = {
    .init = port_init,
    .stack = port_stack,
    .request_switch = port_request_switch,
    .fatal = port_fatal,
    .irq_lock = port_irq_lock,
    .irq_unlock = port_irq_unlock,
};
static const device_data_t fiber_device = {
    .name = "fiber",
    .p_api = &fiber_api,
    .api_type = DEVICE_API_FIBER,
};
DECLARE_DEVICE_SECTION(fiber_device);

static bool_t irqs_masked(void)
{
    return irq_mask != 0;
}
#else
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

static bool_t irqs_masked(void)
{
    return irq_depth != 0;
}
#endif

static _Alignas(max_align_t) uint8_t heap_storage[8192];
static unsigned memory_init_calls;
static bool_t powerup_ran;

static void verify_powerup(void)
{
    assert(heap_size() == 0);
    powerup_ran = TRUE;
}
DECLARE_INIT_POWERUP_SECTION(verify_powerup);

static int memory_init(void)
{
    assert(powerup_ran && heap_size() == 0 && memory_init_calls == 0);
    memory_init_calls++;
    return 0;
}

static size_t memory_size(void)
{
    assert(memory_init_calls == 1);
    return sizeof(heap_storage) - 1u;
}

static void * memory_get(void)
{
    assert(memory_init_calls == 1);
    return heap_storage + 1;
}

static memory_driver_t memory_api = {.init = memory_init, .size = memory_size, .get = memory_get};
static const device_data_t memory_device = {
    .name = "memory0",
    .p_api = &memory_api,
    .api_type = DEVICE_API_MEMORY,
};
DECLARE_DEVICE_SECTION(memory_device);

static void verify_after_critical(void)
{
    assert(heap_size() == sizeof(heap_storage) - _Alignof(max_align_t));
#ifdef USE_FIBER
    assert(fiber_main() != NULL && fiber_is_main(fiber_self()));
#endif
}
DECLARE_INIT_DEBUG_SECTION(verify_after_critical);

static unsigned heap_errors;
static uint8_t heap_error;

static void heap_error_handler(uint8_t cause)
{
    assert(irqs_masked());
    heap_error = cause;
    heap_errors++;
}

static void test_heap(void)
{
    heap_set_error_handler(heap_error_handler);
    uint32_t initial = heap_in_use();
    void * allocations[120];

    for (size_t i = 0; i < sizeof(allocations) / sizeof(allocations[0]); i++)
    {
        allocations[i] = heap_malloc(32);
        assert(allocations[i] != NULL && (uintptr_t)allocations[i] % _Alignof(max_align_t) == 0);
        assert(((uint8_t *)allocations[i])[31] == 0);
    }
    uint32_t used = heap_in_use();
    assert(!heap_free(heap_storage));
    assert(!heap_free((uint8_t *)allocations[0] + _Alignof(max_align_t)));
    assert(heap_errors == 2 && heap_error == HEAP_ERROR_INVALID && heap_in_use() == used);

#ifdef USE_FIBER
    fiber_critical_enter();
#else
    DI();
#endif
    for (size_t i = 0; i < sizeof(allocations) / sizeof(allocations[0]); i++)
    {
        assert(heap_free(allocations[i]));
    }
    assert(irqs_masked() && heap_check());
#ifdef USE_FIBER
    fiber_critical_exit();
#else
    EI();
#endif
    assert(!irqs_masked() && heap_in_use() == initial);
    assert(!heap_free(allocations[0]));
    assert(heap_errors == 3 && heap_error == HEAP_ERROR_INVALID && heap_in_use() == initial);

    void * all = heap_malloc(heap_size() - initial);
    assert(all != NULL && heap_malloc(1) == NULL);
    assert(heap_error == HEAP_ERROR_NO_MEMORY);
    assert(heap_free(all));
    assert(heap_check() && heap_in_use() == initial);
    heap_set_error_handler(NULL);
}

static unsigned callbacks;
static uint32_t opened_index;
static uint32_t closed_index;
static uint32_t bytes_available;

static void test_device_init(uint32_t index)
{
    opened_index = index;
}

static void test_device_close(uint32_t index)
{
    closed_index = index;
}

static bool_t test_device_validate(uint32_t index)
{
    return index == 0 || index == 12;
}

static uint32_t test_device_index(uint32_t index)
{
    return index + 1u;
}

static int test_device_param(char * parameter)
{
    return strcmp(parameter, "?192.168.1.2:1200") == 0 ? 5 : -1;
}

static uint32_t test_device_ioctl(uint32_t index, uint32_t param, void * data)
{
    (void)index;
    if (param == DEVICE_GET_RUNTIME_VALUE + 1u)
    {
        *(uint32_t *)data = SOCKET_FAIL_OPEN;
    }
    return param == DEVICE_IS_TX_BUSY;
}

static uint32_t test_channel_read(uint32_t index, uint8_t * data, uint32_t size)
{
    assert(index == 13);
    if (data == NULL) return bytes_available;
    uint32_t count = MIN(size, bytes_available);
    memset(data, 0xA5, count);
    bytes_available -= count;
    return count;
}

static uint32_t test_channel_write(uint32_t index, uint8_t * data, uint32_t size)
{
    assert(index == 13 && data != NULL);
    return MIN(size, 1u);
}

static const device_data_t channel_device = {
    .name = "channel*",
    .init = test_device_init,
    .disable = test_device_close,
    .update_index = test_device_index,
    .validate = test_device_validate,
    .io_ctrl = test_device_ioctl,
    .rx_channel = test_channel_read,
    .tx_channel = test_channel_write,
};
DECLARE_DEVICE_SECTION(channel_device);

static const device_data_t param_device = {.name = "socket?",
                                           .init = test_device_init,
                                           .get_index = test_device_param,
                                           .io_ctrl = test_device_ioctl};
DECLARE_DEVICE_SECTION(param_device);

typedef struct
{
    uint32_t (*get_value)(uint32_t index);
} test_api_t;

static uint32_t test_api_get_value(uint32_t index)
{
    return 73u + index;
}

static test_api_t test_api = {.get_value = test_api_get_value};
static const device_data_t api_device = {.name = "api", .p_api = &test_api};
DECLARE_DEVICE_SECTION(api_device);

static void test_devices(void)
{
    const uint32_t idle_heap = heap_in_use();
    device_t handle;
    assert(device_open("/dev/channel12", &handle));
    assert(opened_index == 13 && handle.device_index == 13);
    assert(device_is_tx_pending(&handle) == 1);
    assert(device_get_api(&handle) == NULL);

    static uint8_t bytes[UINT16_MAX + 2u];
    bytes_available = sizeof(bytes);
    assert(device_read_buffer(&handle, NULL, 0) == sizeof(bytes));
    assert(device_read_buffer(&handle, bytes, sizeof(bytes)) == sizeof(bytes));
    assert(bytes[0] == 0xA5 && bytes[sizeof(bytes) - 1u] == 0xA5);
    assert(device_read(&handle) == 0);
    bytes[0] = 1;
    bytes[1] = 0;
    assert(device_write_buffer(&handle, bytes, 2) == 1);
    device_close(&handle);
    assert(closed_index == 13 && handle.device_ptr == NULL && heap_in_use() == idle_heap);

    assert(!device_open("/dev/channel12x", &handle));
    assert(!device_open("/dev/channel4294967296", &handle));
    assert(!device_open("/dev/channel", &handle));
    assert(device_read_buffer(NULL, bytes, 1) == 0);
    assert(device_write_buffer(&handle, NULL, 1) == 0);

    device_t socket_dev_1;

    char long_url[160];
    memset(long_url, 'a', sizeof(long_url) - 1u);
    long_url[sizeof(long_url) - 1u] = '\0';
    assert(device_socket_open_url(&socket_dev_1, long_url, 1200) == FALSE);
    uint8_t ip[] = {192, 168, 1, 2};

    device_t socket_dev_2;
    assert(device_socket_open(&socket_dev_2, ip, 1200) == TRUE && opened_index == 5);
    assert(device_socket_accept(&socket_dev_2, &socket_dev_2) == FALSE);
    device_close(&socket_dev_2);

    device_t api_handle;
    assert(device_open("/dev/api", &api_handle) == TRUE);
    test_api_t * api_out = device_get_api(&api_handle);
    assert(api_out != NULL && api_out->get_value(api_handle.device_index) == 73);
    device_close(&api_handle);
    assert(device_get_api(&api_handle) == NULL && device_get_api(NULL) == NULL);
    assert(heap_in_use() == idle_heap);
}

static void process(void)
{
    callbacks++;
    if (callbacks != 1) abort();
    system_Events(); // A callback cannot recursively dispatch the registry.
    System_PowerDown();
}
DECLARE_PROCESS_SECTION(process);

static void shutdown(void)
{
    System_PowerDown(); // The shutdown sequence is already running.
}
DECLARE_POWERDOWN_SECTION(shutdown);

static const unsigned list_item = 42;
SYSTEM_SECTION_LIST(list_item, 0xF0u);

static void run_tests(void)
{
#ifdef USE_FIBER
    assert(fiber_main() != NULL && fiber_is_main(fiber_self()));
    unsigned before = switch_requests;
    for (uint32_t tick = 1; tick < tick_period; tick++)
    {
        test_callbacks->tick_isr();
        assert(switch_requests == before);
    }
    test_callbacks->tick_isr();
    assert(switch_requests == before + 1);
#endif
    assert(memory_init_calls == 1);
    void * allocation = heap_malloc(1);
    uintptr_t address = (uintptr_t)allocation;
    uintptr_t base = (uintptr_t)heap_storage;
    assert(address > base && address - base < sizeof(heap_storage));
    assert(heap_free(allocation));

    test_heap();
    test_devices();

    unsigned value = 42;
    void * entries[] = {&value};
    assert(system_Get_Item((uint32_t *)entries, (uint32_t *)(entries + 1), 0) == &value);
    assert(system_Get_Item((uint32_t *)entries, (uint32_t *)(entries + 1), UINT32_MAX) == NULL);
    assert(system_List_Get_Item(0xF0u, 0) == &list_item);
}
DECLARE_INIT_APPLICATION_SECTION(run_tests);

int main(void)
{
    system_Startup();
    assert(callbacks == 1 && !irqs_masked());
#ifdef USE_FIBER
    assert(switch_requests > 0);
    puts(fiber_started_before_heap ? "critical startup: fiber before heap" :
                                     "critical startup: heap before fiber");
#endif
    puts("system tests passed");
    return 0;
}
