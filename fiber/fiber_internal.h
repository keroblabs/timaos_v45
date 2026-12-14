/*
 * fiber_internal.h - State shared between fiber.c and fiber_sync.c.
 *
 * NOT a public header.  Application code must keep including only
 * fiber.h (lifecycle) and fiber_sync.h (synchronization).
 *
 * The full struct fiber definition lives here so the synchronization
 * primitives can touch state / wait_next / joiners without having to
 * duplicate the FCB layout.  See fiber/docs/fiber-architecture.md
 * sections 5, 9 and 12 for the invariants that govern access.
 */
#ifndef _fiber_internal_h_
#define _fiber_internal_h_

#include "fiber.h"
#include "std_driver.h"

typedef enum {
    FIBER_STATE_FREE = 0,
    FIBER_STATE_READY,
    FIBER_STATE_RUNNING,
    FIBER_STATE_BLOCKED,   /* parked on a mutex/cond/join wait queue */
    FIBER_STATE_ZOMBIE
} fiber_state_t;

struct fiber {
    void           *sp;           /* Opaque saved context */
    stack_data_t    stack;
    struct fiber   *next;          /* circular ring of all fibers     */
    struct fiber   *wait_next;     /* link in one mutex/cond/join queue*/
    struct fiber   *joiners_head;  /* fibers parked in fiber_join(self)*/
    struct fiber   *joiners_tail;
    fiber_func_t    entry;
    void           *arg;
    uint8_t         state;         /* fiber_state_t                   */
    uint8_t         is_main;
};

/* --------------------------------------------------------------------
 * Helpers exported by fiber.c for fiber_sync.c.
 *
 * All "_locked" suffixed helpers expect the caller to be holding
 * fiber_port_irq_lock().  block_self_locked() drops the lock as part
 * of yielding the CPU; it returns when the fiber is re-scheduled with
 * interrupts unlocked.
 * -------------------------------------------------------------------- */
uint32_t fiber_port_irq_lock(void);
void     fiber_port_irq_unlock(uint32_t saved_irq);
void   fiber_internal_block_self_locked(uint32_t saved_irq);
void   fiber_internal_wake_locked(struct fiber *f);

/* TRUE while the current fiber holds at least one fiber_critical_enter
 * nesting level - used by sync primitives to refuse blocking calls
 * that would otherwise deadlock the runtime.                         */
bool_t fiber_internal_in_critical(void);

/* Wake every joiner of `target` and clear the joiner list.  Called
 * from the termination path (trampoline natural-return, fiber_destroy)
 * while the caller holds the IRQ lock.                              */
void   fiber_internal_wake_joiners_locked(struct fiber *target);

#endif /* _fiber_internal_h_ */
