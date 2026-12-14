/*
 * fiber.c - Generic, portable fiber runtime.
 *
 * Owns: FCB pool, the circular ring, the scheduler, create/destroy
 * semantics, ZOMBIE reclamation, stack-canary checks.  Knows nothing
 * about CPU registers or interrupt controllers - all that lives
 * behind the /dev/fiber driver.
 */
#include "fiber.h"
#include "device.h"
#include "fiber_internal.h"
#ifdef USE_FIBER
#include "system.h"
#endif

#include <string.h>

_Static_assert(FIBER_STACK_ALIGNMENT >= _Alignof(uint32_t) &&
               (FIBER_STACK_ALIGNMENT & (FIBER_STACK_ALIGNMENT - 1u)) == 0u,
               "Fiber stack alignment must be a power of two and align the canary");
_Static_assert(FIBER_MIN_STACK >= sizeof(uint32_t), "Fiber stacks must fit the canary");

/* --------------------------------------------------------------------
 * Internal types
 * --------------------------------------------------------------------
 * struct fiber and fiber_state_t live in fiber_internal.h so the
 * synchronization layer (fiber_sync.c) can see them.
 * -------------------------------------------------------------------- */

/* --------------------------------------------------------------------
 * Module state
 * -------------------------------------------------------------------- */
static struct fiber  fcb_pool[FIBER_MAX];
static struct fiber *g_current = NULL;
static struct fiber *g_main    = NULL;
static device_t g_port_device;
static const fiber_driver_t *g_port;

/* Preemption tick state: switch is requested every g_preemption_ticks
 * invocations of fiber_tick_isr() (each tick = 1 ms).               */
static uint32_t      g_preemption_ticks = 1;
static uint32_t      g_tick_counter     = 0;

/* Critical section nesting depth.  When > 0, preemptive switches are
 * suppressed and interrupts remain masked (the hardware critical
 * section from fiber_port_irq_lock).                                 */
static volatile uint32_t g_critical_nesting = 0;
static uint32_t          g_critical_saved   = 0;  /* IRQ state from first lock */

static void fiber_tick_isr(void);

static bool_t fiber_attach_port(void)
{
    if (g_port != NULL) return TRUE;
    if (!device_open("/dev/fiber", &g_port_device)) return FALSE;

    const fiber_driver_t *port = device_get_api(&g_port_device);
    if (g_port_device.device_ptr->api_type != DEVICE_API_FIBER || port == NULL ||
        port->init == NULL || port->stack == NULL || port->request_switch == NULL ||
        port->fatal == NULL || port->irq_lock == NULL || port->irq_unlock == NULL) {
        device_close(&g_port_device);
        return FALSE;
    }
    g_port = port;
    return TRUE;
}

static _Noreturn void fiber_missing_port(void)
{
#ifdef __linux__
    fputs("Fiber startup: missing or invalid /dev/fiber\n", stderr);
#endif
    __builtin_trap();
}

uint32_t fiber_port_irq_lock(void)
{
    if (g_port == NULL && !fiber_attach_port()) fiber_missing_port();
    return g_port->irq_lock();
}

void fiber_port_irq_unlock(uint32_t saved_irq)
{
    g_port->irq_unlock(saved_irq);
}

static _Noreturn void fiber_fail(uint32_t code)
{
    g_port->fatal(code);
    __builtin_trap();
}

/* --------------------------------------------------------------------
 * FCB pool helpers (called under irq_lock)
 * -------------------------------------------------------------------- */
static struct fiber *fcb_alloc_locked(void)
{
    for (int i = 0; i < FIBER_MAX; i++) {
        if (fcb_pool[i].state == FIBER_STATE_FREE) {
            memset(&fcb_pool[i], 0, sizeof(fcb_pool[i]));
            fcb_pool[i].state = FIBER_STATE_READY;
            return &fcb_pool[i];
        }
    }
    return NULL;
}

static void fcb_release_locked(struct fiber *f)
{
    f->state = FIBER_STATE_FREE;
    f->next  = NULL;
}

/* Splice `f` immediately after `prev` in the circular ring. */
static void ring_insert_after_locked(struct fiber *prev, struct fiber *f)
{
    f->next    = prev->next;
    prev->next = f;
}

/* Remove `f` from the ring.  Assumes ring has >= 2 nodes (caller
 * guarantees: main is never destroyed). */
static void ring_unlink_locked(struct fiber *f)
{
    struct fiber *p = f->next;
    while (p->next != f) p = p->next;
    p->next = f->next;
}

static void free_owned_stack_locked(stack_data_t *stack)
{
    if (!g_port->stack(FIBER_STACK_FREE, stack))
    {
        fiber_fail((uint32_t)FIBER_ERR_INVALID);
    }
}

/* --------------------------------------------------------------------
 * Reclaim - called by the scheduler tail while walking the ring.
 * Only the scheduler frees a ZOMBIE's stack, never the destroyer
 * (architecture-doc invariant 9.3).
 * -------------------------------------------------------------------- */
static void zombie_reclaim_locked(struct fiber *z)
{
    if (z->stack.allocation != NULL) {
        free_owned_stack_locked(&z->stack);
    }
    ring_unlink_locked(z);
    fcb_release_locked(z);
}

/* --------------------------------------------------------------------
 * Scheduler tail.  Called by the arch SWI/PendSV handler with the
 * outgoing fiber's stacked-frame SP.  Returns the incoming fiber's SP.
 *
 * Runs with interrupts disabled (the IRQ entry guarantees that).
 * -------------------------------------------------------------------- */
static void *fiber_sched_swap(void *cur_sp)
{
    struct fiber *cur = g_current;

    cur->sp = cur_sp;
    if (cur->state == FIBER_STATE_RUNNING) {
        cur->state = FIBER_STATE_READY;
    }

    /* Canary check on the outgoing fiber (skip main - no canary). */
    const uint32_t *canary = cur->stack.stack_base;
    if (canary != NULL && *canary != FIBER_CANARY) {
        fiber_fail((uint32_t)FIBER_ERR_OVERFLOW);
    }

    /* Walk the ring picking the next runnable (READY or RUNNING).
     * Reclaim ZOMBIEs we pass; skip BLOCKED fibers in place since
     * a synchronization wake will flip them back to READY.        */
    struct fiber *next = cur->next;
    for (;;) {
        if (next->state == FIBER_STATE_ZOMBIE) {
            struct fiber *dead = next;
            next = next->next;
            zombie_reclaim_locked(dead);
            continue;
        }
        if (next->state == FIBER_STATE_BLOCKED) {
            next = next->next;
            continue;
        }
        break;   /* READY or RUNNING (only the outgoing fiber, if
                  * everyone else is blocked - main is guaranteed
                  * runnable by sync-API invariant 12.A).          */
    }

    next->state = FIBER_STATE_RUNNING;
    g_current   = next;
    return next->sp;
}

static bool_t fiber_current_is_terminating(void)
{
    return g_current != NULL && g_current->state == FIBER_STATE_ZOMBIE;
}

/* --------------------------------------------------------------------
 * Trampoline - every newly-created fiber starts here.
 * -------------------------------------------------------------------- */
static void fiber_trampoline(void)
{
    struct fiber *self = g_current;
    if (self->entry) {
        self->entry(self->arg);
    }

    /* Natural return == self-terminate.  Wake every joiner before
     * pending the final switch so they observe ZOMBIE the moment
     * they next run.                                              */
    {
        uint32_t prev = fiber_port_irq_lock();
        self->state = FIBER_STATE_ZOMBIE;
        fiber_internal_wake_joiners_locked(self);
        fiber_port_irq_unlock(prev);
    }
    g_port->request_switch();
    /* The next dispatch will skip us, reclaim our stack, and
     * never return here.  Spin defensively if it does.          */
    for (;;) { }
}

/* --------------------------------------------------------------------
 * Public API
 * -------------------------------------------------------------------- */

fiber_t *fiber_self(void) { return g_current; }
fiber_t *fiber_main(void) { return g_main;    }
bool_t   fiber_is_main(const fiber_t *f) { return f == g_main; }

bool_t fiber_runtime_init(uint32_t preemption_ms)
{
    static const fiber_cb_t callbacks =
    {
        .tick_isr = fiber_tick_isr,
        .sched_swap = fiber_sched_swap,
        .current_is_terminating = fiber_current_is_terminating,
        .trampoline = fiber_trampoline,
    };

    if (g_main != NULL) return TRUE;
    if (!fiber_attach_port()) return FALSE;

    /* Bootstrap the FCB pool. */
    memset(fcb_pool, 0, sizeof(fcb_pool));

    struct fiber *m = &fcb_pool[0];
    m->state   = FIBER_STATE_RUNNING;
    m->is_main = 1;
    m->next    = m;              /* ring of one */

    g_main    = m;
    g_current = m;

    /* Clamp to at least 1 ms to avoid zero-divide edge case. */
    g_preemption_ticks = (preemption_ms > 0u) ? preemption_ms : 1u;
    g_tick_counter     = 0;

    g_port->init(g_preemption_ticks, &callbacks);
    return TRUE;
}

#ifdef USE_FIBER
static void fiber_init(void)
{
    if (!fiber_runtime_init(DEFAULT_PREEMPTION_TIME_MS)) fiber_missing_port();
}
DECLARE_INIT_CRITICAL_SECTION(fiber_init);
#endif

/* Common allocation path used by both create variants. */
static fiber_t *fiber_create_common(fiber_func_t func, void *arg, const stack_data_t *stack)
{
    if (g_main == NULL || func == NULL || stack->stack_base == NULL ||
        stack->stack_size < FIBER_MIN_STACK ||
        stack->stack_size > UINTPTR_MAX - (uintptr_t)stack->stack_base) {
        return NULL;
    }
    if (((uintptr_t)stack->stack_base & (FIBER_STACK_ALIGNMENT - 1u)) != 0u) {
        return NULL;
    }

    uint32_t prev = fiber_port_irq_lock();
    struct fiber *f = fcb_alloc_locked();
    if (!f) {
        fiber_port_irq_unlock(prev);
        return NULL;
    }

    stack_data_t context = *stack;
    if (!g_port->stack(FIBER_STACK_INIT, &context) || context.stack_base == NULL) {
        fcb_release_locked(f);
        fiber_port_irq_unlock(prev);
        return NULL;
    }

    f->stack = *stack;
    *(uint32_t *)stack->stack_base = FIBER_CANARY;
    f->entry = func;
    f->arg   = arg;
    f->state = FIBER_STATE_READY;
    f->sp    = context.stack_base;

    ring_insert_after_locked(g_current, f);
    fiber_port_irq_unlock(prev);
    return f;
}

fiber_t *fiber_create(fiber_func_t func, void *arg, size_t stack_size)
{
    if (stack_size == 0u) stack_size = FIBER_DEFAULT_STACK;
    if (g_main == NULL || func == NULL || stack_size < FIBER_MIN_STACK)
    {
        return NULL;
    }

    stack_data_t stack = {.stack_size = stack_size};
    if (!g_port->stack(FIBER_STACK_ALLOCATE, &stack)) return NULL;
    if (stack.allocation == NULL) fiber_fail((uint32_t)FIBER_ERR_INVALID);

    fiber_t *f = fiber_create_common(func, arg, &stack);
    if (!f) {
        uint32_t saved = fiber_port_irq_lock();
        free_owned_stack_locked(&stack);
        fiber_port_irq_unlock(saved);
    }
    return f;
}

fiber_t *fiber_create_static(fiber_func_t func, void *arg,
                             void *stack_buf, size_t stack_size)
{
    const stack_data_t stack = {.stack_base = stack_buf, .stack_size = stack_size};
    return fiber_create_common(func, arg, &stack);
}

void fiber_yield(void)
{
    if (g_main != NULL) g_port->request_switch();
}

int fiber_destroy(fiber_t *target)
{
    if (!target)              return FIBER_ERR_INVALID;
    if (target->is_main)      return FIBER_ERR_IMMORTAL;
    if (target == g_current && fiber_internal_in_critical()) return FIBER_ERR_INVALID;

    uint32_t prev = fiber_port_irq_lock();
    if (target->state == FIBER_STATE_FREE) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    target->state = FIBER_STATE_ZOMBIE;
    fiber_internal_wake_joiners_locked(target);
    fiber_port_irq_unlock(prev);

    if (target == g_current) {
        /* Self-terminate: yield, never to return. */
        g_port->request_switch();
        for (;;) { }
    }
    return FIBER_OK;
}

/* --------------------------------------------------------------------
 * Critical section - nestable preemption + IRQ suppression
 * -------------------------------------------------------------------- */
void fiber_critical_enter(void)
{
    uint32_t prev = fiber_port_irq_lock();
    if (g_critical_nesting == 0u) {
        g_critical_saved = prev;   /* remember state at outermost lock */
    }
    ++g_critical_nesting;
    /* Interrupts stay masked until the outermost exit. */
}

void fiber_critical_exit(void)
{
    /* Defensive: exit without matching enter is a no-op. */
    if (g_critical_nesting == 0u) {
        return;
    }
    --g_critical_nesting;
    if (g_critical_nesting == 0u) {
        fiber_port_irq_unlock(g_critical_saved);
    }
}

/* --------------------------------------------------------------------
 * Helpers exported to fiber_sync.c (declared in fiber_internal.h).
 *
 * All "_locked" helpers assume the caller already holds
 * fiber_port_irq_lock.  block_self_locked drops that lock as it
 * yields the CPU; it returns once this fiber is re-scheduled, with
 * interrupts unlocked at the unblocker's expense.
 * -------------------------------------------------------------------- */
void fiber_internal_block_self_locked(uint32_t saved_irq)
{
    g_current->state = FIBER_STATE_BLOCKED;
    /* Publish the switch request before unmasking the tick. */
    g_port->request_switch();
    fiber_port_irq_unlock(saved_irq);
}

void fiber_internal_wake_locked(struct fiber *f)
{
    if (f == NULL || f->state != FIBER_STATE_BLOCKED) {
        return;
    }
    f->wait_next = NULL;
    f->state     = FIBER_STATE_READY;
}

void fiber_internal_wake_joiners_locked(struct fiber *target)
{
    struct fiber *j = target->joiners_head;
    while (j != NULL) {
        struct fiber *next = j->wait_next;
        fiber_internal_wake_locked(j);
        j = next;
    }
    target->joiners_head = NULL;
    target->joiners_tail = NULL;
}

bool_t fiber_internal_in_critical(void)
{
    return g_critical_nesting > 0u;
}

/* --------------------------------------------------------------------
 * The preemptive port forwards its existing 1 ms IRQ here.
 * -------------------------------------------------------------------- */
static void fiber_tick_isr(void)
{
    if (g_main == NULL) {
        return;   /* runtime not yet initialised */
    }
    /* Suppress preemptive switch while inside a critical section. */
    if (g_critical_nesting > 0u) {
        return;
    }
    if (++g_tick_counter >= g_preemption_ticks) {
        g_tick_counter = 0;
        g_port->request_switch();
    }
}
