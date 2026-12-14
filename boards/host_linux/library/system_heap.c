#include "system.h"
#include "std_driver.h"

#include <stddef.h>

static _Alignas(max_align_t) uint8_t heap_storage[32768u];

static size_t memory_size(void)
{
    return sizeof(heap_storage);
}

static void * memory_get(void)
{
    return heap_storage;
}

static memory_driver_t memory_api = {.size = memory_size, .get = memory_get};
static const device_data_t memory_device = {
    .name = "memory0",
    .p_api = &memory_api,
    .api_type = DEVICE_API_MEMORY,
};
DECLARE_DEVICE_SECTION(memory_device);
