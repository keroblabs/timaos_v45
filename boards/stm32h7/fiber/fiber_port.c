#include "system.h"
#include "std_driver.h"
#include "fiber.h"
#include "heap.h"
#include "intr_handler.h"
#include "stm32h7xx.h"

#ifndef FIBER_STM32H7_IRQ_STACK_SIZE
#define FIBER_STM32H7_IRQ_STACK_SIZE 2048u
#endif

_Static_assert(FIBER_STM32H7_IRQ_STACK_SIZE % 8u == 0u, "Exception stack must be 8-byte aligned");

static _Alignas(8) uint8_t irq_stack[FIBER_STM32H7_IRQ_STACK_SIZE];
static volatile bool_t port_initialized;
static const fiber_cb_t * port_callbacks;

static uint32_t port_irq_lock(void);
static void port_irq_unlock(uint32_t previous);

void fiber_port_activate_psp(void * irq_stack_top);
void fiber_port_tick_isr(void);
void * fiber_port_sched_swap(void * cur_sp);

static void port_init(uint32_t period_ms, const fiber_cb_t * cb)
{
    (void)period_ms;
    if (cb == NULL || cb->tick_isr == NULL || cb->sched_swap == NULL ||
        cb->current_is_terminating == NULL || cb->trampoline == NULL ||
        __get_IPSR() != 0 || (__get_CONTROL() & CONTROL_nPRIV_Msk) != 0)
    {
        intr_handler_call_crash((uint32_t)FIBER_ERR_INVALID);
    }

    uint32_t previous = port_irq_lock();
    port_callbacks = cb;
    uint32_t lowest = (1u << __NVIC_PRIO_BITS) - 1u;
    NVIC_SetPriority(PendSV_IRQn, lowest);
    if (NVIC_GetPriority(SysTick_IRQn) == lowest)
    {
        NVIC_SetPriority(SysTick_IRQn, lowest - 1u);
    }
    SCB->CCR |= SCB_CCR_STKALIGN_Msk;
    // Finish stacking s0-s15 and FPSCR on exception entry, before changing PSP.
    FPU->FPCCR = (FPU->FPCCR | FPU_FPCCR_ASPEN_Msk) & ~FPU_FPCCR_LSPEN_Msk;
    SCB->ICSR = SCB_ICSR_PENDSVCLR_Msk;

    fiber_port_activate_psp(irq_stack + sizeof(irq_stack));
    port_initialized = TRUE;
    port_irq_unlock(previous);
}

void fiber_port_tick_isr(void)
{
    if (port_initialized) port_callbacks->tick_isr();
}

void * fiber_port_sched_swap(void * cur_sp)
{
    return port_callbacks->sched_swap(cur_sp);
}

static bool_t init_stack(stack_data_t * stack_data)
{
    // EXC_RETURN, r4-r11, the eight hardware-stacked words, and a canary below them.
    const size_t frame_words = 17u;
    uintptr_t base = (uintptr_t)stack_data->stack_base;
    if (base == 0u || stack_data->stack_size > UINTPTR_MAX - base) return FALSE;

    uintptr_t top = (base + stack_data->stack_size) & ~(uintptr_t)7u;
    if (top < base || top - base < (frame_words + 1u) * sizeof(uint32_t)) return FALSE;

    uint32_t * sp = (uint32_t *)top - frame_words;
    for (size_t i = 0; i < frame_words; i++)
    {
        sp[i] = 0;
    }
    sp[0] = 0xFFFFFFFDu; // Thread mode, PSP, basic frame.
    sp[15] = (uint32_t)((uintptr_t)port_callbacks->trampoline & ~(uintptr_t)1u);
    sp[16] = 0x01000000u; // Thumb state.
    stack_data->stack_base = sp;
    return TRUE;
}

static bool_t allocate_stack(stack_data_t * stack_data)
{
    size_t stack_size = stack_data->stack_size;
    if (stack_size == 0u || stack_size > UINT32_MAX - FIBER_STACK_ALIGNMENT) return FALSE;

    void * allocation = heap_malloc((uint32_t)(stack_size + FIBER_STACK_ALIGNMENT));
    if (allocation == NULL) return FALSE;

    uintptr_t base = (uintptr_t)allocation;
    stack_data->stack_base = (void *)((base + FIBER_STACK_ALIGNMENT - 1u) &
                                      ~(uintptr_t)(FIBER_STACK_ALIGNMENT - 1u));
    stack_data->allocation = allocation;
    return TRUE;
}

static bool_t free_stack(stack_data_t * stack_data)
{
    if (stack_data->allocation == NULL || stack_data->stack_size == 0u) return FALSE;

    if (!heap_free(stack_data->allocation)) return FALSE;

    *stack_data = (stack_data_t){0};
    return TRUE;
}

static bool_t port_stack(stack_op_t operation, stack_data_t * stack_data)
{
    if (!port_initialized || stack_data == NULL) return FALSE;

    switch (operation)
    {
        case FIBER_STACK_INIT:     return init_stack(stack_data);
        case FIBER_STACK_ALLOCATE: return allocate_stack(stack_data);
        case FIBER_STACK_FREE:     return free_stack(stack_data);
        default:                   return FALSE;
    }
}

static void port_request_switch(void)
{
    if (!port_initialized) return;

    SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
    __DSB();
    __ISB();
}

static uint32_t port_irq_lock(void)
{
    uint32_t previous = __get_PRIMASK();
    __disable_irq();
    __DMB();
    return previous;
}

static void port_irq_unlock(uint32_t previous)
{
    __DMB();
    __set_PRIMASK(previous);
    __ISB();
}

void intr_global_set_enabled(bool_t enabled)
{
    port_irq_unlock(enabled ? 0u : 1u);
}

volatile uint32_t fiber_port_crash_code;

void intr_handler_call_crash(uint32_t code)
{
    __disable_irq();
    fiber_port_crash_code = code;
    if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0) __BKPT(0);
    for (;;)
        __WFI();
}

void _cpu_disable_irq(void)
{
    fiber_critical_enter();
}

void _cpu_enable_irq(void)
{
    fiber_critical_exit();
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
