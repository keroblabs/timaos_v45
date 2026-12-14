#include "system.h"
#include "std_driver.h"

#include <stddef.h>

#ifdef USE_FIBER
#include "fiber_config.h"
#ifndef FIBER_HEAP_SIZE
#define FIBER_HEAP_SIZE (FIBER_MAX * (FIBER_DEFAULT_STACK + 64u))
#endif
// Preserve the capacity that used to be reserved for dynamic fiber stacks.
#define SYSTEM_HEAP_SIZE (32768u + FIBER_HEAP_SIZE)
#else
#define SYSTEM_HEAP_SIZE 32768u
#endif

static _Alignas(max_align_t) uint8_t heap_storage[SYSTEM_HEAP_SIZE];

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
