#include "system.h"
#include "debug.h"

#include <stddef.h>

#ifdef USE_FIBER
#include "fiber.h"
#define SYSTEM_CRITICAL_START() fiber_critical_enter()
#define SYSTEM_CRITICAL_END() fiber_critical_exit()
#else
#define SYSTEM_CRITICAL_START() DI()
#define SYSTEM_CRITICAL_END() EI()
#endif

static bool_t sys_is_run;
static bool_t dispatching_events;
static bool_t shutting_down;

#ifdef USE_SECTIONS
extern const data_section_t * const __list_start[];
extern const data_section_t * const __list_end[];
#else
static const data_section_t * section_entries[512];
static uint32_t section_count;
static bool_t registration_failed;

void system_register_section(const data_section_t * entry)
{
    if (entry == NULL || section_count == sizeof(section_entries) / sizeof(section_entries[0]))
    {
        registration_failed = TRUE;
        return;
    }
    section_entries[section_count++] = entry;
}
#endif

static const data_section_t * const * system_sections(void)
{
#ifdef USE_SECTIONS
    return __list_start;
#else
    return section_entries;
#endif
}

static size_t system_section_count(void)
{
#ifdef USE_SECTIONS
    return ((uintptr_t)__list_end - (uintptr_t)__list_start) / sizeof(*__list_start);
#else
    return section_count;
#endif
}

static void * system_find_section(uint32_t type, uint32_t index)
{
    const data_section_t * const * entries = system_sections();
    size_t count = system_section_count();
    for (size_t i = 0; i < count; i++)
    {
        const data_section_t * entry = entries[i];
        if (entry != NULL && entry->type == type && entry->handler != NULL)
        {
            if (index == 0) return entry->handler;
            index--;
        }
    }
    return NULL;
}

static void system_call_section(uint32_t type)
{
    const data_section_t * const * entries = system_sections();
    size_t count = system_section_count();
    for (size_t i = 0; i < count; i++)
    {
        const data_section_t * entry = entries[i];
        if (entry != NULL && entry->type == type && entry->handler != NULL)
        {
            ((ptr_module_t)entry->handler)();
        }
    }
}

char * system_Get_Version(void)
{
    return NULL;
}

uint16_t system_Get_Build_Time(void)
{
    return 0;
}

uint16_t system_Get_Build_Date(void)
{
    return 0;
}

void * system_List_Get_Item(uint8_t type, uint32_t index)
{
    return system_find_section(SYSTEM_LIST_SECTION + (uint32_t)type, index);
}

device_data_t * system_Get_Device_Driver(uint32_t index)
{
    return system_find_section(SYSTEM_DEVICE_DATA, index);
}

void * system_Get_Custom_Driver(uint32_t index)
{
    return system_find_section(SYSTEM_CUSTOM_DEVICE, index);
}

void * system_Get_Hw_Config(void)
{
    return system_find_section(SYSTEM_HW_CONFIG_DATA, 0);
}

void * system_Get_Item(uint32_t * start, uint32_t * end, uint32_t index)
{
    uintptr_t first = (uintptr_t)start;
    uintptr_t last = (uintptr_t)end;
    if (start == NULL || last <= first || (last - first) % sizeof(void *) != 0 ||
        index >= (last - first) / sizeof(void *))
    {
        return NULL;
    }

    void * item;
    memcpy(&item, (const uint8_t *)start + (size_t)index * sizeof(item), sizeof(item));
    return item;
}

void system_Events(void)
{
#ifdef USE_FIBER
    // Process callbacks are shared; dispatch them only on the main fiber.
    if (!fiber_is_main(fiber_self()))
    {
        fiber_yield();
        return;
    }
#endif
    if (!dispatching_events)
    {
        dispatching_events = TRUE;
        system_call_section(SYSTEM_RUN_PROCESS);
        dispatching_events = FALSE;
    }
#ifdef USE_FIBER
    if (fiber_main() != NULL) fiber_yield();
#endif
}

void System_PowerDown(void)
{
    SYSTEM_CRITICAL_START();
    bool_t should_shutdown = sys_is_run && !shutting_down;
    if (should_shutdown) shutting_down = TRUE;
    SYSTEM_CRITICAL_END();
    if (!should_shutdown) return;

    system_call_section(SYSTEM_RUN_POWERDOWN_CRITICAL);
    system_call_section(SYSTEM_RUN_POWERDOWN_DEVICE);
    system_call_section(SYSTEM_RUN_POWERDOWN_MODULE);
    system_call_section(SYSTEM_RUN_POWERDOWN_APPLICATION);

    SYSTEM_CRITICAL_START();
    sys_is_run = FALSE;
    shutting_down = FALSE;
    SYSTEM_CRITICAL_END();
}

static bool_t system_is_running(void)
{
    SYSTEM_CRITICAL_START();
    bool_t running = sys_is_run;
    SYSTEM_CRITICAL_END();
    return running;
}

void system_Startup(void)
{
#ifndef USE_SECTIONS
    if (registration_failed)
    {
        fputs("System section registration failed\n", stderr);
        return;
    }
#endif

    sys_is_run = TRUE;
    system_call_section(SYSTEM_INIT_POWERUP);
    system_call_section(SYSTEM_INIT_CRITICAL);

    system_call_section(SYSTEM_INIT_DEBUG);
    system_call_section(SYSTEM_INIT_DEVICE);
    system_call_section(SYSTEM_INIT_MODULE);
    system_call_section(SYSTEM_INIT_APPLICATION);
    system_call_section(SYSTEM_START_MAIN_APPLICATION);

    while (system_is_running())
    {
        system_Events();
    }
}
