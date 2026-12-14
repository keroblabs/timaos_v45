#ifndef TIMA_STD_DRIVER_H
#define TIMA_STD_DRIVER_H

#include "types.h"

#define MSD_BLOCK_SIZE 512u

// Register with DEVICE_API_MSD and name the device in device_data_t.
// Sync I/O takes byte addresses and returns 0 on success, as does init.
// The block count is relative to addr_offset.
typedef struct
{
    int (*init)(void);
    int (*write_block)(uint64_t address, const uint8_t * buffer, uint32_t size);
    int (*read_block)(uint64_t address, uint8_t * buffer, uint32_t size);
    uint32_t (*get_block_count)(void);
    uint32_t addr_offset;
    uint32_t page_count;
} msd_driver_t;

static inline uint32_t msd_get_block_count(const msd_driver_t * driver)
{
    return driver->get_block_count != NULL ? driver->get_block_count() : driver->page_count;
}

// DEVICE_API_MEMORY exposes a writable region and its size in bytes. Optional
// init returns 0 on success and must not allocate from the system heap.
typedef struct
{
    int (*init)(void);
    size_t (*size)(void);
    void * (*get)(void);
} memory_driver_t;

// DEVICE_API_FIBER connects the scheduler to the board's context switch and IRQ hooks.
typedef void (*tick_isr_t)(void);  /* Notify the scheduler of a 1 ms tick. */
typedef void * (*sched_swap_t)(void * cur_sp);  /* With scheduling masked, select the next context after saving cur_sp. */
typedef bool_t (*current_is_terminating_t)(void);  /* Query the outgoing fiber before switching, with scheduling masked. */
typedef void (*trampoline_t)(void);  /* Entry point for a newly-created context. It does not return. */

typedef struct
{
    tick_isr_t tick_isr;
    sched_swap_t sched_swap;
    current_is_terminating_t current_is_terminating;
    trampoline_t trampoline;
} fiber_cb_t;

typedef struct
{
    void * stack_base;
    void * allocation;
    size_t stack_size;
} stack_data_t;

typedef enum
{
    FIBER_STACK_INIT = 0,
    FIBER_STACK_ALLOCATE,
    FIBER_STACK_FREE,
} stack_op_t;

typedef void (*port_init_t)(uint32_t period_ms, const fiber_cb_t * cb);
typedef bool_t (*port_stack_t)(stack_op_t operation, stack_data_t * stack_data);
typedef void (*port_request_switch_t)(void);
typedef void (*port_fatal_t)(uint32_t code);
typedef uint32_t (*port_irq_lock_t)(void);
typedef void (*port_irq_unlock_t)(uint32_t prev);

typedef struct
{
    // Must run without the heap. The scheduler callback table stays valid.
    port_init_t init;
    // ALLOCATE supplies an owned stack. INIT replaces stack_base with its saved
    // context, leaving room for the canary at the low address. FREE releases the
    // original allocation and clears the descriptor. INIT and FREE run with
    // scheduling masked. Failures leave the descriptor unchanged.
    port_stack_t stack;
    port_request_switch_t request_switch;
    port_fatal_t fatal; // Must not return.
    // Save and restore the IRQ mask, including before init.
    port_irq_lock_t irq_lock;
    port_irq_unlock_t irq_unlock;
} fiber_driver_t;

#endif // TIMA_STD_DRIVER_H
