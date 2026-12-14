/*
 * fiber_sync.c - Mutex, condition variable and join for fibers.
 *
 * See fiber/docs/fiber-architecture.md sections 12-13 for the design
 * and fiber/docs/fiber-synchronization-implementation-plan.md for the
 * step-by-step rollout this file completes.
 *
 * Invariants honoured by every blocking entry point:
 *   12.A  Main never blocks   -> FIBER_ERR_INVALID
 *   12.B  No blocking inside a critical section -> FIBER_ERR_INVALID
 *
 * Every wait-queue mutation runs under fiber_port_irq_lock; the lock
 * is dropped by fiber_internal_block_self_locked() as it yields, and
 * re-acquired by the awakening fiber on resume only when it needs to
 * inspect shared state again.
 */
#include "fiber_sync.h"
#include "fiber_internal.h"

#include <stddef.h>
#include <string.h>

/* --------------------------------------------------------------------
 * Object layouts (private to this TU - only the typedefs leak out).
 * -------------------------------------------------------------------- */
struct fiber_mutex {
    struct fiber *owner;        /* NULL when free                     */
    struct fiber *wq_head;      /* FIFO of fibers blocked in lock()   */
    struct fiber *wq_tail;
    uint8_t       in_use;       /* pool slot occupancy                */
    uint8_t       pad[3];
};

struct fiber_cond {
    struct fiber *wq_head;      /* FIFO of fibers blocked in wait()   */
    struct fiber *wq_tail;
    uint8_t       in_use;
    uint8_t       pad[3];
};

static struct fiber_mutex g_mtx_pool[FIBER_MUTEX_MAX];
static struct fiber_cond  g_cond_pool[FIBER_COND_MAX];

/* --------------------------------------------------------------------
 * Wait-queue helpers (operate on linked list via wait_next).
 * Caller holds fiber_port_irq_lock.
 * -------------------------------------------------------------------- */
static void wq_push_tail_locked(struct fiber **head, struct fiber **tail,
                                struct fiber *f)
{
    f->wait_next = NULL;
    if (*tail == NULL) {
        *head = f;
    } else {
        (*tail)->wait_next = f;
    }
    *tail = f;
}

static struct fiber *wq_pop_head_locked(struct fiber **head,
                                        struct fiber **tail)
{
    struct fiber *f = *head;
    if (f == NULL) return NULL;
    *head = f->wait_next;
    if (*head == NULL) {
        *tail = NULL;
    }
    f->wait_next = NULL;
    return f;
}

/* --------------------------------------------------------------------
 * Common guard for blocking primitives.  Returns FIBER_OK if the
 * caller may legally block, else the matching error code.
 * -------------------------------------------------------------------- */
static int blocking_call_allowed(void)
{
    if (fiber_is_main(fiber_self())) {
        return FIBER_ERR_INVALID;     /* invariant 12.A */
    }
    if (fiber_internal_in_critical()) {
        return FIBER_ERR_INVALID;     /* invariant 12.B */
    }
    return FIBER_OK;
}

/* ====================================================================
 * Mutex
 * ==================================================================== */
fiber_mutex_t *fiber_mutex_create(void)
{
    uint32_t prev = fiber_port_irq_lock();
    for (int i = 0; i < FIBER_MUTEX_MAX; i++) {
        if (!g_mtx_pool[i].in_use) {
            memset(&g_mtx_pool[i], 0, sizeof(g_mtx_pool[i]));
            g_mtx_pool[i].in_use = 1u;
            fiber_port_irq_unlock(prev);
            return &g_mtx_pool[i];
        }
    }
    fiber_port_irq_unlock(prev);
    return NULL;
}

int fiber_mutex_destroy(fiber_mutex_t *m)
{
    if (m == NULL) return FIBER_ERR_INVALID;

    uint32_t prev = fiber_port_irq_lock();
    if (!m->in_use || m->owner != NULL || m->wq_head != NULL) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    m->in_use = 0u;
    fiber_port_irq_unlock(prev);
    return FIBER_OK;
}

int fiber_mutex_lock(fiber_mutex_t *m)
{
    int rc = blocking_call_allowed();
    if (rc != FIBER_OK) return rc;
    if (m == NULL)       return FIBER_ERR_INVALID;

    struct fiber *self = fiber_self();

    uint32_t prev = fiber_port_irq_lock();
    if (!m->in_use) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    if (m->owner == NULL) {
        m->owner = self;
        fiber_port_irq_unlock(prev);
        return FIBER_OK;
    }
    if (m->owner == self) {
        /* Non-recursive: caller bug. */
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }

    /* Owner is somebody else - park self at the tail and yield.
     * The unlocking fiber will set m->owner = self and wake us. */
    wq_push_tail_locked(&m->wq_head, &m->wq_tail, self);
    fiber_internal_block_self_locked(prev);

    /* Resumed: ownership has been handed off to us. */
    return FIBER_OK;
}

int fiber_mutex_trylock(fiber_mutex_t *m)
{
    if (m == NULL) return FIBER_ERR_INVALID;
    /* trylock is non-blocking - main and critical sections are fine. */
    struct fiber *self = fiber_self();

    uint32_t prev = fiber_port_irq_lock();
    if (!m->in_use) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    if (m->owner == NULL) {
        m->owner = self;
        fiber_port_irq_unlock(prev);
        return FIBER_OK;
    }
    fiber_port_irq_unlock(prev);
    return FIBER_ERR_INVALID;  /* held - caller can retry later */
}

int fiber_mutex_unlock(fiber_mutex_t *m)
{
    if (m == NULL) return FIBER_ERR_INVALID;

    struct fiber *self = fiber_self();

    uint32_t prev = fiber_port_irq_lock();
    if (!m->in_use || m->owner != self) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }

    struct fiber *next_owner = wq_pop_head_locked(&m->wq_head, &m->wq_tail);
    if (next_owner == NULL) {
        m->owner = NULL;
    } else {
        m->owner = next_owner;
        fiber_internal_wake_locked(next_owner);
    }
    fiber_port_irq_unlock(prev);
    return FIBER_OK;
}

/* ====================================================================
 * Condition variable - signal is broadcast (wakes every waiter).
 * ==================================================================== */
fiber_cond_t *fiber_cond_create(void)
{
    uint32_t prev = fiber_port_irq_lock();
    for (int i = 0; i < FIBER_COND_MAX; i++) {
        if (!g_cond_pool[i].in_use) {
            memset(&g_cond_pool[i], 0, sizeof(g_cond_pool[i]));
            g_cond_pool[i].in_use = 1u;
            fiber_port_irq_unlock(prev);
            return &g_cond_pool[i];
        }
    }
    fiber_port_irq_unlock(prev);
    return NULL;
}

int fiber_cond_destroy(fiber_cond_t *c)
{
    if (c == NULL) return FIBER_ERR_INVALID;

    uint32_t prev = fiber_port_irq_lock();
    if (!c->in_use || c->wq_head != NULL) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    c->in_use = 0u;
    fiber_port_irq_unlock(prev);
    return FIBER_OK;
}

int fiber_cond_wait(fiber_cond_t *c)
{
    int rc = blocking_call_allowed();
    if (rc != FIBER_OK) return rc;
    if (c == NULL)       return FIBER_ERR_INVALID;

    struct fiber *self = fiber_self();

    uint32_t prev = fiber_port_irq_lock();
    if (!c->in_use) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    wq_push_tail_locked(&c->wq_head, &c->wq_tail, self);
    fiber_internal_block_self_locked(prev);
    return FIBER_OK;
}

int fiber_cond_signal(fiber_cond_t *c)
{
    if (c == NULL) return FIBER_ERR_INVALID;

    uint32_t prev = fiber_port_irq_lock();
    if (!c->in_use) {
        fiber_port_irq_unlock(prev);
        return FIBER_ERR_INVALID;
    }
    /* Broadcast: drain the entire queue under the lock. */
    struct fiber *f = c->wq_head;
    c->wq_head = NULL;
    c->wq_tail = NULL;
    while (f != NULL) {
        struct fiber *next = f->wait_next;
        fiber_internal_wake_locked(f);
        f = next;
    }
    fiber_port_irq_unlock(prev);
    return FIBER_OK;
}

/* ====================================================================
 * Join - block until target terminates.  Multi-waiter capable.
 * ==================================================================== */
int fiber_join(fiber_t *target)
{
    if (target == NULL)                return FIBER_ERR_INVALID;
    if (target == fiber_self())        return FIBER_ERR_INVALID;
    if (fiber_is_main(target))         return FIBER_ERR_IMMORTAL;

    int rc = blocking_call_allowed();
    if (rc != FIBER_OK) return rc;

    struct fiber *self = fiber_self();
    struct fiber *t    = (struct fiber *)target;

    uint32_t prev = fiber_port_irq_lock();
    if (t->state == FIBER_STATE_FREE || t->state == FIBER_STATE_ZOMBIE) {
        /* Already done - join is idempotent. */
        fiber_port_irq_unlock(prev);
        return FIBER_OK;
    }
    wq_push_tail_locked(&t->joiners_head, &t->joiners_tail, self);
    fiber_internal_block_self_locked(prev);
    return FIBER_OK;
}
