# Fiber Runtime Architecture

**Status:** v1.1 — synchronized with implementation
**Scope:** Portable C11 fiber runtime with a preemptive STM32H7 port and
a cooperative Linux port.
**Source of truth:** [`fiber.c`](../fiber.c), [`fiber_sync.c`](../fiber_sync.c),
[`fiber.h`](../fiber.h), [`fiber_sync.h`](../fiber_sync.h),
[`fiber_internal.h`](../fiber_internal.h), [`std_driver.h`](../../system/std_driver.h),
[`fiber_config.h`](../fiber_config.h), [`fiber_types.h`](../fiber_types.h).
**Companion docs:** [fiber-user-reference-guide.md](fiber-user-reference-guide.md) ·
[fiber-implementation-plan.md](fiber-implementation-plan.md) ·
[fiber-synchronization-implementation-plan.md](fiber-synchronization-implementation-plan.md) ·
[fiber-private-bss.md](fiber-private-bss.md) ·
[context-switch-qa.md](context-switch-qa.md) ·
[hosted-interrupt-simulation.md](hosted-interrupt-simulation.md)

---

## 1. Goals

1. Single portable C API (`fiber.h` / `fiber_sync.h`) usable by application
   code without any knowledge of the underlying CPU.
2. Preemptive scheduling driven by the existing 1 ms timer interrupt, with
   cooperative `fiber_yield()` always available.
3. Use the same scheduler and synchronization semantics on both ports.
4. Deterministic round-robin ordering: `main → f1 → f2 → … → fn → main → f1 …`.
5. Any fiber (including `main`) may create or destroy any other fiber.
6. A fiber may self-terminate by `fiber_destroy(fiber_self())` or by simply
   returning from its entry function.
7. `main` is immortal — `fiber_destroy(main)` returns `FIBER_ERR_IMMORTAL`.

### Non-goals (v1.1)

- Priorities, sleep queues, message queues, timeouts on blocking calls.
- SMP. Single-CPU only.
- Asynchronous preemption on Linux.

---

## 2. Directory Layout

```
timaos_v45/
├── fiber/                          # Generic, portable layer
│   ├── fiber.h                     # Public lifecycle + critical-section API
│   ├── fiber_sync.h                # Public synchronization API
│   ├── fiber_internal.h            # Shared state between fiber.c and fiber_sync.c
│   ├── fiber_types.h               # Standalone bool_t type
│   ├── fiber_config.h              # Compile-time tunables
│   ├── fiber.c                     # Scheduler, FCB pool, lifecycle, critical section
│   ├── fiber_sync.c                # Mutex, condition variable, join
│   ├── fiber.cmake                 # Adds the generic sources to the build
│   └── docs/                       # This document and companions
└── boards/
    ├── host_linux/fiber/           # ucontext and guarded stack mappings
    └── stm32h7/fiber/              # SysTick/PendSV, context frames
```

The portable sources use C11 and the TIMA device headers. From the
repository root:

```sh
cc -std=c11 -ffreestanding -Wall -Wextra -Werror -Isystem -fsyntax-only \
  fiber/fiber.c fiber/fiber_sync.c
```

Link the TIMA device registry and exactly one board `/dev/fiber` driver.
Apply stack-size and alignment overrides consistently to the core, port,
and callers.

---

## 3. Public API

Two headers are public. Everything else under `fiber/` is internal.

### 3.1 `fiber.h` — lifecycle, scheduling, critical section

```c
typedef struct fiber fiber_t;
typedef void (*fiber_func_t)(void *arg);

/* Lifecycle */
bool_t    fiber_runtime_init(uint32_t preemption_ms);
fiber_t  *fiber_create(fiber_func_t func, void *arg, size_t stack_size);
fiber_t  *fiber_create_static(fiber_func_t func, void *arg,
                              void *stack_buf, size_t stack_size);
void      fiber_yield(void);
int       fiber_destroy(fiber_t *target);

/* Critical section — suppresses preemption AND masks interrupts.
 * Nestable; only the outermost exit restores state.            */
void      fiber_critical_enter(void);
void      fiber_critical_exit(void);

/* Accessors */
fiber_t  *fiber_self(void);
fiber_t  *fiber_main(void);
bool_t    fiber_is_main(const fiber_t *f);
```

### 3.2 `fiber_sync.h` — synchronization

```c
typedef struct fiber_mutex fiber_mutex_t;
typedef struct fiber_cond  fiber_cond_t;

/* Mutex — FIFO, non-recursive, owner-checked unlock */
fiber_mutex_t *fiber_mutex_create(void);
int            fiber_mutex_destroy(fiber_mutex_t *m);
int            fiber_mutex_lock(fiber_mutex_t *m);
int            fiber_mutex_trylock(fiber_mutex_t *m);
int            fiber_mutex_unlock(fiber_mutex_t *m);

/* Condition variable — signal is BROADCAST (wakes every current waiter) */
fiber_cond_t  *fiber_cond_create(void);
int            fiber_cond_destroy(fiber_cond_t *c);
int            fiber_cond_wait(fiber_cond_t *c);
int            fiber_cond_signal(fiber_cond_t *c);

/* Wait until target reaches ZOMBIE.  Multi-waiter capable. */
int            fiber_join(fiber_t *target);
```

### 3.3 Error codes

```c
FIBER_OK            =  0
FIBER_ERR_NOMEM     = -1
FIBER_ERR_IMMORTAL  = -2   /* attempt to destroy / join main */
FIBER_ERR_INVALID   = -3   /* bad arg, illegal context, mis-aligned stack, … */
FIBER_ERR_OVERFLOW  = -4   /* stack canary tripped on dispatch */
```

`fiber_create*` signals failure with a `NULL` return (no error code is
produced — the caller distinguishes pool exhaustion, heap exhaustion and
mis-alignment by checking arguments against the runtime configuration).

---

## 4. Board Port Contract

[`std_driver.h`](../../system/std_driver.h) defines the port's
`fiber_driver_t` API and the runtime callbacks. Register `/dev/fiber`
with `DEVICE_API_FIBER` and `p_api` pointing to the port's table. The
runtime opens the device and passes a lifetime-stable `fiber_cb_t` to
the driver's `init`, which must not allocate from the heap.
Ports call `tick_isr`, `sched_swap`, `current_is_terminating`, and
`trampoline` through that table without importing the runtime's private
symbols or fiber control block.

The driver's `stack` callback returns `TRUE` on success:

| Operation | Descriptor contract |
|---|---|
| `FIBER_STACK_ALLOCATE` | Read `stack_size`; return the aligned `stack_base` and `allocation` handle. |
| `FIBER_STACK_INIT` | Build a context on the supplied stack and return it through `stack_base`. The core passes a copy so it retains the original stack extent and ownership. |
| `FIBER_STACK_FREE` | Release the owned allocation using the original descriptor and clear it on success. Never release a caller-owned stack. |

IRQ save/restore must work before port initialization. A switch request
made while masked stays pending until the port restores an enabled state.

---

## 5. Fiber Control Block (`struct fiber`)

`struct fiber` lives in [`fiber_internal.h`](../fiber_internal.h) so both
`fiber.c` and `fiber_sync.c` can see it. Neither application nor board
code needs the layout: the scheduler passes the port an opaque saved
context, and the port can query whether the current fiber is terminating.

```c
typedef enum {
    FIBER_STATE_FREE = 0,
    FIBER_STATE_READY,
    FIBER_STATE_RUNNING,
    FIBER_STATE_BLOCKED,   /* parked on a mutex / cond / join queue */
    FIBER_STATE_ZOMBIE
} fiber_state_t;

struct fiber {
    void           *sp;            /* opaque saved context */
    stack_data_t    stack;        /* usable span and optional allocation handle */
    struct fiber   *next;          /* circular ring of all fibers */
    struct fiber   *wait_next;     /* linkage on one wait queue */
    struct fiber   *joiners_head;  /* fibers blocked in fiber_join(self) */
    struct fiber   *joiners_tail;
    fiber_func_t    entry;
    void           *arg;
    uint8_t         state;         /* fiber_state_t */
    uint8_t         is_main;
};
```

Synchronization fields (`wait_next`, `joiners_head/tail`) are mutated only
under `fiber_port_irq_lock` and only by `fiber_sync.c` plus the termination
paths in `fiber.c`.

The FCB pool is a fixed array of `FIBER_MAX` (default 8) entries; no FCB is
ever heap-allocated.

---

## 6. Scheduling Model

### 6.1 Ring topology

A single circular list. `fiber_create*` splices the new node immediately
**after** `fiber_self()`, giving the requested ordering naturally:

```
main → f1 → f2 → … → fn → main
```

### 6.2 Preemptive tick path

STM32H7 forwards SysTick through `tick_isr` after the port is ready.
The core counts ticks outside critical sections and requests a switch
when the slice expires. PendSV saves the outgoing context under the IRQ
mask, calls the port's C shim to invoke `sched_swap`, then restores the
returned context and the previous IRQ mask. The scheduler checks the
outgoing stack canary, reclaims terminated fibers, and skips blocked ones.

### 6.3 Cooperative path

`fiber_yield()` requests a port switch once the runtime is initialized.
Linux switches when its logical IRQ mask permits it; STM32H7 pends PendSV.

### 6.4 Termination

- **Self-terminate (natural return).** The trampoline marks the fiber
  `ZOMBIE`, wakes every joiner, then pends a switch. Control never
  returns.
- **Self-terminate (`fiber_destroy(fiber_self())`).** Same effect: mark
  `ZOMBIE`, wake joiners, pend, spin defensively forever.
- **Cross-terminate.** Mark target `ZOMBIE` under the IRQ lock, wake its
  joiners, return. The scheduler reclaims the target's stack and FCB the
  next time it walks past — never the destroyer's responsibility. This
  avoids freeing a stack the target may still be using.
- **`main`.** Rejected with `FIBER_ERR_IMMORTAL`.

### 6.5 Preemption period

`fiber_runtime_init(preemption_ms)` stores `preemption_ms` as the number
of 1 ms timer ticks per slice. A value of 0 is clamped to 1.
The registered fiber startup callback uses the default configured by
`FIBER_DEFAULT_PREEMPTION_MS` in [fiber_config.h](../fiber_config.h).

---

## 7. Per-Port Specifics

| Item | STM32H7 | Linux |
|---|---|---|
| Context | PSP exception frame, software-saved registers, and FP state when active | `ucontext` |
| Switch | HAL 1 ms SysTick requests a lowest-priority PendSV | Cooperative; a pending switch runs when the logical mask is restored |
| IRQ state | Saved and restored `PRIMASK` | Logical mask on the fiber's OS thread |
| Stack alignment | 8 bytes | 16 bytes |

---

## 8. Memory & Performance Budget

The core's fiber, mutex, and condition pools are static. Bootstrap and
switching do not allocate stacks. STM32H7 uses the shared system heap
for owned stacks created after startup. Linux maps a guard page below
each owned stack without using the system heap.

---

## 9. Concurrency & Safety Invariants

1. The FCB ring, all wait queues, and the joiner lists are mutated **only**
   under `fiber_port_irq_lock()`.
2. `fiber_sched_swap()` runs with interrupts disabled (the IRQ entry
   guarantees that). The board handles state restoration around the switch.
3. A `ZOMBIE`'s stack is freed **only** by the scheduler tail
   (`zombie_reclaim_locked`), never by the destroyer — eliminates the
   "free while still on that stack" race.
4. The canary at the base of the outgoing fiber's usable stack is checked
   against `FIBER_CANARY` (default `0xDEADBEEF`) on every dispatch. Mismatch calls
   the driver's `fatal` callback with `FIBER_ERR_OVERFLOW`. Main has no canary
   (it runs on the boot stack) and is skipped.
5. On STM32H7, PendSV is configured at the lowest exception priority. On
   Linux, switching is cooperative. Neither port re-enters the scheduler.
6. The 1 ms tick ISR is a **no-op** while
   `fiber_internal_in_critical()` returns `TRUE` — preemptive switches are
   suppressed for the entire nested critical section.
7. `fiber_internal_block_self_locked()` drops the IRQ lock as it pends
   the switch; the awakening fiber resumes with interrupts unlocked at
   the unblocker's expense.

---

## 10. Synchronization Layer (`fiber_sync.c`)

The v1 scheduler is the substrate. `fiber_sync.c` layers three objects on
top of it, sharing `struct fiber` via `fiber_internal.h`. All pools are
static (`FIBER_MUTEX_MAX`, `FIBER_COND_MAX`, default 8 each).

### 10.1 Common rules — enforced by every blocking entry point

- **10.A Main never blocks.** Calling `fiber_mutex_lock`, `fiber_cond_wait`
  or `fiber_join` from `main` returns `FIBER_ERR_INVALID`. This guarantees
  the scheduler always has at least one runnable fiber, eliminating the
  need for an idle hook and preventing runtime-level deadlock.
- **10.B No blocking inside a critical section.** A blocking call while
  `g_critical_nesting > 0` returns `FIBER_ERR_INVALID`. Suspending with
  IRQs masked would instantly deadlock the runtime.
- **10.C `trylock` is exempt.** It never blocks, so it is legal from main
  and from inside a critical section.

Both rules are checked by `blocking_call_allowed()` in `fiber_sync.c` and
short-circuit with `FIBER_ERR_INVALID` — they are not asserts.

### 10.2 Mutex

- FIFO wait queue (`wq_head` / `wq_tail`).
- Owner is the FCB pointer of the locker; `unlock` checks
  `owner == self` and returns `FIBER_ERR_INVALID` otherwise.
- Non-recursive: re-lock by the current owner returns
  `FIBER_ERR_INVALID`.
- `unlock` hands ownership directly to the head of the wait queue and
  marks that fiber `READY` (strict hand-off — no spurious wake-ups).
- `destroy` refuses (returns `FIBER_ERR_INVALID`) if the mutex is held
  or has waiters; the application must quiesce its fibers first.
- `create` is callable from any fiber (the implementation guards the
  pool with the IRQ lock; there is no main-only restriction).

### 10.3 Condition variable

- `signal` is a **broadcast**: it drains the entire wait queue under the
  IRQ lock and wakes every fiber currently parked on the cond var. A
  `signal` issued with no waiters is intentionally a no-op (no edge is
  stored); callers needing persistence must combine the cond with their
  own predicate flag.
- `wait` parks the caller at the tail of the queue, marks it `BLOCKED`,
  and yields. There is no cond–mutex coupling at the API: the standard
  protect-predicate-with-mutex idiom is the caller's responsibility.
- Any fiber may signal (main, the producer, etc.).

### 10.4 Join

- Blocks until `target` reaches `ZOMBIE`.
- Any number of fibers may join the same target; all wake in FIFO order
  when the target terminates (whether by natural return, self-destroy,
  or cross-destroy).
- `target == fiber_self()` → `FIBER_ERR_INVALID`.
- `target == fiber_main()` → `FIBER_ERR_IMMORTAL`.
- `target` already in `FREE` or `ZOMBIE` state → returns `FIBER_OK`
  immediately (idempotent).

### 10.5 Termination wake-up

The trampoline natural-return path, `fiber_destroy(self)`, and
`fiber_destroy(other)` all funnel through
`fiber_internal_wake_joiners_locked(target)` while holding the IRQ lock,
guaranteeing every joiner observes the `ZOMBIE` state the moment it
next runs.

---

## 11. Resolved Design Decisions

1. **Static stack — IN.** `fiber_create_static(func, arg, buf, size)`
   ships alongside `fiber_create`. The FCB itself always comes from the
   static pool, so a `_static` fiber needs **zero heap allocations**.
   Caller-supplied buffers must satisfy `FIBER_STACK_ALIGNMENT`;
   a misaligned buffer causes
   `fiber_create_static` to return `NULL`. The descriptor has no
   allocation handle, so reclamation does not free the caller's buffer.

2. **`fiber_create` delegates stack allocation to the port.** The
   runtime has no heap allocator dependency.

3. **Critical section is a first-class API.** `fiber_critical_enter` /
   `fiber_critical_exit` are nestable, mask interrupts at the outermost
   level via `fiber_port_irq_lock`, and suppress the preemptive tick for
   their full duration. They are the recommended replacement for ad-hoc
   `cpsid`/`csrci` sprinkled through application code.

4. **`fiber_join` — IN since v1.1.** The original work-around (a caller-owned
   `volatile bool_t done` flag plus a polling loop of `fiber_yield()`)
   remains correct but is no longer the recommended idiom.

5. **Linux is cooperative.** It uses the same board contract as STM32H7
   without installing asynchronous interrupt or context-switch handlers.

---

## 12. Worked Example

```c
#include "fiber.h"
#include "fiber_sync.h"

static fiber_mutex_t *uart_mtx;
static fiber_cond_t  *tick_cv;
static volatile bool_t tick_pending;

static void timer_fiber(void *arg) {
    timer_data_t t;
    timer_start(&t, 1000);
    for (;;) {
        if (timer_check(&t)) {
            timer_reload(&t);
            fiber_critical_enter();
            tick_pending = TRUE;
            fiber_critical_exit();
            fiber_cond_signal(tick_cv);   /* broadcast */
        }
        fiber_yield();
    }
}

static void printer_fiber(void *arg) {
    uint32_t n = 0;
    for (;;) {
        fiber_cond_wait(tick_cv);
        if (!tick_pending) continue;       /* spurious-wake guard */
        tick_pending = FALSE;

        fiber_mutex_lock(uart_mtx);
        debug_printf("[PRINT] tick %u\n", n++);
        fiber_mutex_unlock(uart_mtx);
    }
}

int main(void) {
    /* Board setup and /dev/fiber registration are already in place. */
    if (!fiber_runtime_init(DEFAULT_PREEMPTION_TIME_MS)) return 1;

    uart_mtx = fiber_mutex_create();
    tick_cv  = fiber_cond_create();

    static uint8_t timer_stk[1024]   __attribute__((aligned(16)));
    static uint8_t printer_stk[1024] __attribute__((aligned(16)));

    fiber_create_static(timer_fiber,   NULL, timer_stk,   sizeof timer_stk);
    fiber_create_static(printer_fiber, NULL, printer_stk, sizeof printer_stk);

    for (;;) fiber_yield();   /* main is immortal; never blocks */
}
```

See the user reference guide ([fiber-user-reference-guide.md](fiber-user-reference-guide.md))
for a fuller tour of the API and idioms.
