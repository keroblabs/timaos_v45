#ifndef TIMA_SYSTEM_H
#define TIMA_SYSTEM_H

#include "types.h"

#include "device.h"

enum
{
    SYSTEM_INIT_POWERUP,
    SYSTEM_INIT_CRITICAL,
    SYSTEM_INIT_DEBUG,
    SYSTEM_INIT_DEVICE,
    SYSTEM_INIT_MODULE,
    SYSTEM_INIT_APPLICATION,

    SYSTEM_START_MAIN_APPLICATION,
    SYSTEM_START_SUB_APPLICATION,
    SYSTEM_RUN_PROCESS,

    SYSTEM_RUN_POWERDOWN_CRITICAL,
    SYSTEM_RUN_POWERDOWN_DEVICE,
    SYSTEM_RUN_POWERDOWN_MODULE,
    SYSTEM_RUN_POWERDOWN_APPLICATION,

    SYSTEM_DEVICE_DATA,
    SYSTEM_CUSTOM_DEVICE,
    SYSTEM_HW_CONFIG_DATA = SYSTEM_CUSTOM_DEVICE + 2, // Preserve the ID after retiring the storage section.

    SYSTEM_LIST_SECTION = 0x50
};

typedef struct
{
    uint32_t type;
    void * handler;
} data_section_t;

#ifdef USE_SECTIONS
#define LIST_SECTION __attribute__((section(".list_section"), used))
#define DECLARE_ENTRY_SECTION(a, b, c) static const data_section_t * const c##a b = &(a)
#else
// GCC constructors register entries on hosted builds.
void system_register_section(const data_section_t * entry);

#define DECLARE_ENTRY_SECTION(a, b, c)                                                             \
    static void __attribute__((constructor)) c##a(void)                                            \
    {                                                                                              \
        system_register_section(&(a));                                                             \
    }                                                                                              \
    struct c##a
#endif

#define SYSTEM_SECTION_DATA(handler, type)                                                         \
    static const data_section_t __data_##handler = {(type), (void *)(handler)};                    \
    DECLARE_ENTRY_SECTION(__data_##handler, LIST_SECTION, _list_)

#define SYSTEM_SECTION_PTR(handler, type)                                                          \
    static const data_section_t __data_##handler = {(type), (void *)&(handler)};                   \
    DECLARE_ENTRY_SECTION(__data_##handler, LIST_SECTION, _list_)

#define SYSTEM_SECTION_CALL(handler, type)                                                         \
    static const data_section_t __call_##handler = {(type), (void *)&(handler)};                   \
    DECLARE_ENTRY_SECTION(__call_##handler, LIST_SECTION, _list_)

#define SYSTEM_SECTION_LIST(data, type)                                                            \
    static const data_section_t __list_##data = {SYSTEM_LIST_SECTION + (type), (void *)&(data)};   \
    DECLARE_ENTRY_SECTION(__list_##data, LIST_SECTION, _list_)

#define DECLARE_INIT_POWERUP_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_POWERUP)
#define DECLARE_INIT_CRITICAL_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_CRITICAL)
#define DECLARE_INIT_DEBUG_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_DEBUG)
#define DECLARE_INIT_DEVICE_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_DEVICE)
#define DECLARE_INIT_MODULE_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_MODULE)
#define DECLARE_INIT_APPLICATION_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_INIT_APPLICATION)
#define DECLARE_APPLICATION_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_START_MAIN_APPLICATION)
#define DECLARE_SUB_APPLICATION_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_START_SUB_APPLICATION)
#define DECLARE_PROCESS_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_RUN_PROCESS)
#define DECLARE_DEVICE_SECTION(a) SYSTEM_SECTION_PTR(a, SYSTEM_DEVICE_DATA)
#define DECLARE_CUSTOM_DEVICE_SECTION(a) SYSTEM_SECTION_PTR(a, SYSTEM_CUSTOM_DEVICE)
#define DECLARE_HW_CONFIG_SECTION(a) SYSTEM_SECTION_PTR(a, SYSTEM_HW_CONFIG_DATA)
#define DECLARE_POWERDOWN_SECTION(a) SYSTEM_SECTION_CALL(a, SYSTEM_RUN_POWERDOWN_APPLICATION)

void system_Events(void);
// Boot once in main context.
void system_Startup(void);
void System_PowerDown(void);

// start/end delimit a table of pointers, with end one past the last entry.
void * system_Get_Item(uint32_t * start, uint32_t * end, uint32_t index);
void * system_List_Get_Item(uint8_t type, uint32_t index);

device_data_t * system_Get_Device_Driver(uint32_t index);
void * system_Get_Custom_Driver(uint32_t index);
void * system_Get_Hw_Config(void);

char * system_Get_Version(void);
uint16_t system_Get_Build_Time(void);
uint16_t system_Get_Build_Date(void);

#endif // TIMA_SYSTEM_H
