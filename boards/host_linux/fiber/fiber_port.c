#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "system.h"
#include "std_driver.h"
#include "fiber.h"
#include "intr_handler.h"

#include <sys/mman.h>
#include <unistd.h>

#ifdef FIBER_USE_LIBUCONTEXT
#include <libucontext/libucontext.h>
typedef libucontext_ucontext_t port_uctx_t;
#define PORT_GETCONTEXT libucontext_getcontext
#define PORT_MAKECONTEXT libucontext_makecontext
#define PORT_SWAPCONTEXT libucontext_swapcontext
#else
#include <ucontext.h>
typedef ucontext_t port_uctx_t;
#define PORT_GETCONTEXT getcontext
#define PORT_MAKECONTEXT makecontext
#define PORT_SWAPCONTEXT swapcontext
#endif

#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/common_interface_defs.h>
#endif

typedef struct
{
    port_uctx_t uctx;
#ifdef __SANITIZE_ADDRESS__
    void * fake_stack;
    const void * stack_bottom;
    size_t stack_size;
#endif
} port_context_t;

static port_context_t main_context;
static port_context_t * current_context = &main_context;
static const fiber_cb_t * port_callbacks;
static bool_t switch_pending;
static size_t page_size;

static uint32_t port_irq_lock(void);
static void port_irq_unlock(uint32_t previous);

#ifdef __SANITIZE_ADDRESS__
static void finish_switch(void)
{
    const void * old_bottom;
    size_t old_size;
    __sanitizer_finish_switch_fiber(current_context->fake_stack, &old_bottom, &old_size);
    // The first actual switch leaves the original Linux thread stack.
    if (main_context.stack_bottom == NULL)
    {
        main_context.stack_bottom = old_bottom;
        main_context.stack_size = old_size;
    }
}
#endif

static void port_trampoline(void)
{
#ifdef __SANITIZE_ADDRESS__
    finish_switch();
#endif
    port_callbacks->trampoline();
    intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
}

static void port_init(uint32_t period_ms, const fiber_cb_t * cb)
{
    // The Linux port never switches asynchronously across libc or OS calls.
    (void)period_ms;
    if (cb == NULL || cb->tick_isr == NULL || cb->sched_swap == NULL ||
        cb->current_is_terminating == NULL || cb->trampoline == NULL)
    {
        intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
    }
    port_callbacks = cb;
}

static bool_t init_stack(stack_data_t * stack_data)
{
    const size_t alignment = _Alignof(port_context_t);
    const uintptr_t base = (uintptr_t)stack_data->stack_base;
    const size_t stack_size = stack_data->stack_size;
    if (base == 0u || stack_size > UINTPTR_MAX - base ||
        stack_size < sizeof(port_context_t) + alignment + 256u) return FALSE;
    uintptr_t context_address =
        (base + stack_size - sizeof(port_context_t)) & ~(uintptr_t)(alignment - 1u);
    // getcontext is declared returns_twice by libc.
    port_context_t * volatile context = (port_context_t *)context_address;
    memset(context, 0, sizeof(*context));
    if (PORT_GETCONTEXT(&context->uctx) != 0) return FALSE;

    context->uctx.uc_stack.ss_sp = stack_data->stack_base;
    context->uctx.uc_stack.ss_size = (size_t)(context_address - base);
    context->uctx.uc_stack.ss_flags = 0;
    context->uctx.uc_link = NULL;
#ifdef __SANITIZE_ADDRESS__
    context->stack_bottom = stack_data->stack_base;
    context->stack_size = context->uctx.uc_stack.ss_size;
#endif
    PORT_MAKECONTEXT(&context->uctx, port_trampoline, 0);
    stack_data->stack_base = context;
    return TRUE;
}

void hosted_fiber_dispatch_pending(void)
{
    if (port_callbacks == NULL || !switch_pending || !intr_global_is_enabled()) return;

    switch_pending = FALSE;
    uint32_t irq_state = port_irq_lock();
    port_context_t * previous = current_context;
#ifdef __SANITIZE_ADDRESS__
    bool_t ending = port_callbacks->current_is_terminating();
#endif
    port_context_t * next = port_callbacks->sched_swap(previous);
    if (next == NULL) intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
    current_context = next;
    port_irq_unlock(irq_state);
    if (next == previous) return;

#ifdef __SANITIZE_ADDRESS__
    __sanitizer_start_switch_fiber(ending ? NULL : &previous->fake_stack, next->stack_bottom,
                                   next->stack_size);
#endif
    if (PORT_SWAPCONTEXT(&previous->uctx, &next->uctx) != 0)
    {
        perror("swapcontext");
        intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
    }
#ifdef __SANITIZE_ADDRESS__
    finish_switch();
#endif
}

static void port_request_switch(void)
{
    switch_pending = TRUE;
    hosted_fiber_dispatch_pending();
}

static uint32_t port_irq_lock(void)
{
    uint32_t previous = intr_global_is_enabled();
    intr_global_set_enabled(FALSE);
    return previous;
}

static void port_irq_unlock(uint32_t previous)
{
    intr_global_set_enabled(previous != 0);
}

static size_t mapping_size(size_t size)
{
    if (page_size == 0)
    {
        long value = sysconf(_SC_PAGESIZE);
        if (value <= 0) return 0;
        page_size = (size_t)value;
    }
    if (size == 0 || size > SIZE_MAX - page_size) return 0;

    size_t padding = (page_size - size % page_size) % page_size;
    return size + page_size <= SIZE_MAX - padding ? size + page_size + padding : 0;
}

static bool_t allocate_stack(stack_data_t * stack_data)
{
    size_t total = mapping_size(stack_data->stack_size);
    if (total == 0u) return FALSE;

    uint8_t * mapping =
        mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) return FALSE;

    // The page below the downward-growing stack stays inaccessible.
    if (mprotect(mapping, page_size, PROT_NONE) != 0)
    {
        if (munmap(mapping, total) != 0)
        {
            perror("munmap");
            intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
        }
        return FALSE;
    }
    stack_data->stack_base = mapping + page_size;
    stack_data->allocation = stack_data->stack_base;
    return TRUE;
}

static bool_t free_stack(stack_data_t * stack_data)
{
    size_t total = mapping_size(stack_data->stack_size);
    if (stack_data->allocation == NULL || total == 0u) return FALSE;

    if (munmap((uint8_t *)stack_data->allocation - page_size, total) != 0)
    {
        perror("munmap");
        return FALSE;
    }

    *stack_data = (stack_data_t){0};
    return TRUE;
}

static bool_t port_stack(stack_op_t operation, stack_data_t * stack_data)
{
    if (port_callbacks == NULL || stack_data == NULL) return FALSE;

    switch (operation)
    {
        case FIBER_STACK_INIT:     return init_stack(stack_data);
        case FIBER_STACK_ALLOCATE: return allocate_stack(stack_data);
        case FIBER_STACK_FREE:     return free_stack(stack_data);
        default:                   return FALSE;
    }
}

static fiber_driver_t fiber_api = {
    .init = port_init,
    .stack = port_stack,
    .request_switch = port_request_switch,
    .fatal = intr_handler_call_crash,
    .irq_lock = port_irq_lock,
    .irq_unlock = port_irq_unlock,
};
static const device_data_t fiber_device = {
    .name = "fiber",
    .p_api = &fiber_api,
    .api_type = DEVICE_API_FIBER,
};
DECLARE_DEVICE_SECTION(fiber_device);
