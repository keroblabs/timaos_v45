# Fiber User Reference Guide

**Audience:** Application developers writing firmware on top of the
`firmware_bringup` fiber runtime.
**Headers to include:** [`fiber.h`](../fiber.h) for lifecycle and the
critical section, [`fiber_sync.h`](../fiber_sync.h) for mutex / condition
variable / join.
**Design background:** [fiber-architecture.md](fiber-architecture.md).
**See also:** [fiber-private-bss.md](fiber-private-bss.md) — proposal for
per-fiber zero-initialized storage carved from the stack buffer.

---

## 1. Mental Model in 30 Seconds

- Every fiber has a private stack and shares global state. STM32H7 runs
  preemptive fibers; hosted Linux runs cooperative fibers on one OS thread.
- One fiber is the **main fiber** — the original `main()` thread of
  execution. It is created automatically by `fiber_runtime_init()` and
  is immortal.
- Runnable fibers are scheduled **round-robin** in ring order.
- A yield or blocking synchronization call requests a switch. On STM32H7,
  expiry of the tick-driven time slice also requests one.
- Synchronization is done with **mutex**, **condition variable** (broadcast
  signal) and **join** (wait-for-termination). These three primitives are
  the only ways to block.

---

## 2. Bootstrapping the Runtime

With `USE_FIBER`, `/dev/fiber` provides IRQ hooks to the heap's critical
startup callback even before the scheduler starts. For standalone scheduler
startup, link the TIMA registry and a `/dev/fiber` provider, then call from
`main()` before creating any worker:

```c
#include "fiber.h"
#include "fiber_sync.h"

int main(void)
{
    /* Board clocks and interrupts are set up; no heap is required. */

    if (!fiber_runtime_init(DEFAULT_PREEMPTION_TIME_MS)) return 1;

    /* create fibers, then yield forever */
    for (;;) fiber_yield();
}
```

- On STM32H7, `preemption_ms` is the number of 1 ms ticks per slice. `0` is
  clamped to `1`. Linux ignores this parameter; a long-running fiber needs
  to yield explicitly. For system startup, override the default with
  `-DFIBER_DEFAULT_PREEMPTION_MS=<milliseconds>`.
- The caller becomes the main fiber. From this point on
  `fiber_self() == fiber_main()` until you create others.

---

## 3. Creating Fibers

Two flavours. Pick `_static` for predictable footprint and caller-owned
storage; use `fiber_create()` when the port should own the stack.

### 3.1 Port-owned stack

```c
static void worker(void *arg) { /* … */ }

fiber_t *w = fiber_create(worker, my_arg, /*stack_size=*/0);
if (!w) {
    /* pool or heap exhausted */
}
```

- STM32H7 allocates owned stacks from the system heap, so initialize it
  before creating them. Linux maps each owned stack with a guard page.
- `stack_size == 0` uses the platform default (2 KiB on STM32H7, 64 KiB
  on Linux). Allocation or context setup failure returns `NULL`.

### 3.2 Static buffer (recommended for production)

```c
static _Alignas(FIBER_STACK_ALIGNMENT) uint8_t worker_stk[FIBER_DEFAULT_STACK];

fiber_t *w = fiber_create_static(worker, my_arg,
                                 worker_stk, sizeof worker_stk);
```

- The caller owns the buffer for the lifetime of the fiber.
- The buffer must be aligned to `FIBER_STACK_ALIGNMENT` and have at least
  `FIBER_MIN_STACK` bytes. A bad
  stack or an exhausted FCB pool makes creation return `NULL`.

### 3.3 Where the new fiber slots into the ring

The new fiber is spliced **immediately after the calling fiber**, so if
main creates `A` then `B`, the order is `main → B → A → main`. If `A`
creates `C` during its own slice, the order becomes
`main → B → A → C → main`.

---

## 4. Yielding and Preemption

Two ways the scheduler picks a new fiber:

- **Cooperative** — `fiber_yield()` from a fiber requests a switch.
- **Preemptive (STM32H7)** — the 1 ms tick reaches `preemption_ms` and
  pends PendSV.

You usually want a small `fiber_yield()` somewhere inside any long-
running loop so that even pathological compute paths can be debugged
without depending on preemption.

---

## 5. Terminating Fibers

Three equivalent ways to end a worker:

1. **Return** from the entry function. The trampoline marks the fiber
   `ZOMBIE`, wakes every `fiber_join` waiter, and triggers reclaim.
2. **`fiber_destroy(fiber_self())`** — same effect as a natural return,
   never returns to the caller.
3. **`fiber_destroy(other)`** — flags `other` as `ZOMBIE`. The scheduler
   frees its stack the next time it walks past, so the destroyer does
   **not** need to wait.

```c
int rc = fiber_destroy(worker);
/* rc == FIBER_OK            on success
 * rc == FIBER_ERR_IMMORTAL  if target was main
 * rc == FIBER_ERR_INVALID   if target was NULL or already FREE
 */
```

Main is immortal. `fiber_destroy(fiber_main())` is a no-op that returns
`FIBER_ERR_IMMORTAL`.

---

## 6. Critical Section

Wrap any read-modify-write of shared state that must not be torn by
preemption **or** an interrupt:

```c
fiber_critical_enter();
shared.counter++;
shared.last_seen = now_ms();
fiber_critical_exit();
```

- Nestable. Only the outermost `_exit` restores the interrupt mask saved
  on entry, including when interrupts were already disabled.
- On the single-core Cortex-M port, a balanced pair is safe in a normal
  maskable IRQ handler and in a fiber. Leave the section in the same context
  that entered it. It masks normal IRQs and defers PendSV; do not use it from
  NMI or fault handlers.
- **Do NOT** call `fiber_mutex_lock`, `fiber_cond_wait`, `fiber_join`,
  or `fiber_yield()` from inside a critical section. The first three
  return `FIBER_ERR_INVALID`; a yield cannot run while interrupts are masked.
  Only the critical-section pair, not the blocking APIs, is supported in IRQ
  handlers.

Critical sections should be **short**: every cycle inside them is
latency added to every IRQ in the system.

---

## 7. Mutex

FIFO, non-recursive, owner-checked.

```c
static fiber_mutex_t *uart_mtx;

void board_init(void) { uart_mtx = fiber_mutex_create(); }

void log_line(const char *s) {
    fiber_mutex_lock(uart_mtx);
    uart_write(s);
    fiber_mutex_unlock(uart_mtx);
}
```

Rules:

| Call | From main? | From critical section? | Notes |
|---|---|---|---|
| `fiber_mutex_create` | yes | yes | non-blocking |
| `fiber_mutex_destroy` | yes | yes | refuses if held or has waiters |
| `fiber_mutex_lock` | **no** | **no** | blocking |
| `fiber_mutex_trylock` | yes | yes | non-blocking, returns `FIBER_ERR_INVALID` if held |
| `fiber_mutex_unlock` | only if owner | only if owner | strict hand-off to FIFO head |

- Re-locking from the current owner returns `FIBER_ERR_INVALID`
  (non-recursive).
- `unlock` by anyone other than the owner returns `FIBER_ERR_INVALID`.
- Pool size: `FIBER_MUTEX_MAX` (default 8). `_create` returns `NULL`
  when the pool is full.

---

## 8. Condition Variable (Broadcast)

```c
static fiber_cond_t  *evt_cv;
static fiber_mutex_t *evt_mtx;
static volatile bool_t evt_pending;

void board_init(void) {
    evt_cv  = fiber_cond_create();
    evt_mtx = fiber_mutex_create();
}

/* Producer (any fiber, including main) */
void produce_event(void) {
    fiber_critical_enter();
    evt_pending = TRUE;
    fiber_critical_exit();
    fiber_cond_signal(evt_cv);          /* broadcast — wakes all waiters */
}

/* Consumer (must NOT be main) */
void consumer(void *arg) {
    for (;;) {
        fiber_cond_wait(evt_cv);
        /* Spurious-wake guard: always re-check your predicate. */
        if (!evt_pending) continue;
        fiber_critical_enter();
        evt_pending = FALSE;
        fiber_critical_exit();
        handle_event();
    }
}
```

Rules:

- `fiber_cond_signal` is a **broadcast**. It drains the wait queue and
  wakes every parked fiber. There is no `signal_one`.
- A `signal` issued with no waiters is silently dropped — the cond var
  does **not** latch an edge. Pair it with a predicate flag (the
  pattern above) whenever the wake matters.
- `fiber_cond_wait` is illegal from main and from inside a critical
  section (returns `FIBER_ERR_INVALID`).
- Pool size: `FIBER_COND_MAX` (default 8).

The runtime does not couple the condition variable to a mutex (unlike
POSIX `pthread_cond_wait`). Use a separate mutex or a critical section
to protect the predicate you re-check after waking.

---

## 9. Join — Wait for Termination

```c
fiber_t *child = fiber_create_static(work_fn, NULL, stk, sizeof stk);

/* Any number of fibers may wait on the same child. */
int rc = fiber_join(child);
/* rc == FIBER_OK once child reached ZOMBIE (or was already FREE).  */
```

Rules:

- Illegal from main, from inside a critical section, on `fiber_self()`,
  or on `fiber_main()`. Returns `FIBER_ERR_INVALID` /
  `FIBER_ERR_IMMORTAL` accordingly.
- Idempotent: joining a target that has already terminated (in
  `ZOMBIE` or `FREE`) returns `FIBER_OK` immediately.
- Multi-waiter: all joiners wake in FIFO order when the target dies.

---

## 10. What Each Call Returns

| Call | Success | Common failure |
|---|---|---|
| `fiber_runtime_init` | `TRUE` | `FALSE` (missing or invalid `/dev/fiber`) |
| `fiber_create` / `_static` | non-NULL `fiber_t *` | `NULL` (pool/heap, alignment, size) |
| `fiber_yield` | `void` | — |
| `fiber_destroy` | `FIBER_OK` | `FIBER_ERR_IMMORTAL`, `FIBER_ERR_INVALID` |
| `fiber_critical_enter` / `_exit` | `void` | — (unmatched `_exit` is a no-op) |
| `fiber_self` / `_main` | non-NULL `fiber_t *` | — |
| `fiber_is_main` | `TRUE` / `FALSE` | — |
| `fiber_mutex_create` / `fiber_cond_create` | non-NULL pointer | `NULL` (pool exhausted) |
| `fiber_mutex_destroy` | `FIBER_OK` | `FIBER_ERR_INVALID` (held / waiters / not in use) |
| `fiber_cond_destroy` | `FIBER_OK` | `FIBER_ERR_INVALID` (waiters / not in use) |
| `fiber_mutex_lock` | `FIBER_OK` | `FIBER_ERR_INVALID` (main, in critical, not in use, double-lock) |
| `fiber_mutex_trylock` | `FIBER_OK` | `FIBER_ERR_INVALID` (held by another, not in use) |
| `fiber_mutex_unlock` | `FIBER_OK` | `FIBER_ERR_INVALID` (not owner / not in use) |
| `fiber_cond_wait` | `FIBER_OK` | `FIBER_ERR_INVALID` (main, in critical, not in use) |
| `fiber_cond_signal` | `FIBER_OK` | `FIBER_ERR_INVALID` (not in use) |
| `fiber_join` | `FIBER_OK` | `FIBER_ERR_INVALID` / `FIBER_ERR_IMMORTAL` |

---

## 11. Configuration Knobs (`fiber_config.h`)

Override from the build (e.g. `-DFIBER_MAX=16`):

| Macro | Default | Meaning |
|---|---:|---|
| `FIBER_MAX` | `8` | FCB pool size (including main) |
| `FIBER_DEFAULT_STACK` | `2048` | Stack bytes when `fiber_create` is called with `0` |
| `FIBER_MIN_STACK` | `256` | Minimum stack bytes |
| `FIBER_STACK_ALIGNMENT` | `8` | Required alignment in bytes |
| `FIBER_DEFAULT_PREEMPTION_MS` | `1` | Tick count per slice if `DEFAULT_PREEMPTION_TIME_MS` isn't overridden |
| `FIBER_CANARY` | `0xDEADBEEF` | Sentinel written at stack base; checked every dispatch |
| `FIBER_MUTEX_MAX` | `8` | Static `fiber_mutex_t` pool size |
| `FIBER_COND_MAX` | `8` | Static `fiber_cond_t` pool size |

The Linux builds set default and minimum stacks to 64 KiB and 16 KiB
respectively, with 16-byte alignment. On STM32H7, the board's
`FIBER_HEAP_SIZE` adds `FIBER_MAX * (FIBER_DEFAULT_STACK + 64)` bytes
by default to the shared `/dev/memory0` region for the stack budget.

---

## 12. Common Patterns

### 12.1 Bounded producer-consumer

```c
static fiber_mutex_t *q_mtx;
static fiber_cond_t  *not_empty, *not_full;
static msg_t          q[Q_SIZE];
static size_t         q_count;

void enqueue(const msg_t *m) {
    fiber_mutex_lock(q_mtx);
    while (q_count == Q_SIZE) {
        fiber_mutex_unlock(q_mtx);
        fiber_cond_wait(not_full);      /* released as soon as space appears */
        fiber_mutex_lock(q_mtx);
    }
    q[q_count++] = *m;
    fiber_mutex_unlock(q_mtx);
    fiber_cond_signal(not_empty);       /* broadcast — every consumer re-checks */
}

bool_t dequeue(msg_t *out) {
    fiber_mutex_lock(q_mtx);
    while (q_count == 0) {
        fiber_mutex_unlock(q_mtx);
        fiber_cond_wait(not_empty);
        fiber_mutex_lock(q_mtx);
    }
    *out = q[--q_count];
    fiber_mutex_unlock(q_mtx);
    fiber_cond_signal(not_full);
    return TRUE;
}
```

Because `fiber_cond_signal` is broadcast, every consumer wakes up and
re-tests `q_count`. The mutex serialises the re-test, so only one
consumer succeeds per item — the rest park again.

### 12.2 Supervisor waits for a one-shot child

```c
static void child(void *arg) {
    do_long_init();
    /* natural return ⇒ ZOMBIE ⇒ joiners wake */
}

static void supervisor(void *arg) {
    fiber_t *c = (fiber_t *)arg;
    fiber_join(c);                       /* blocks until child terminates */
    log_line("child finished");
}

void main_setup(void) {
    static uint8_t cstk[1024] __attribute__((aligned(16)));
    static uint8_t sstk[1024] __attribute__((aligned(16)));

    fiber_t *c = fiber_create_static(child, NULL, cstk, sizeof cstk);
    fiber_create_static(supervisor, c, sstk, sizeof sstk);
}
```

### 12.3 Periodic broadcaster

```c
static void ticker(void *arg) {
    timer_data_t t;
    timer_start(&t, 100 /* ms */);
    for (;;) {
        if (timer_check(&t)) {
            timer_reload(&t);
            fiber_cond_signal(tick_cv);  /* every parked listener wakes */
        }
        fiber_yield();
    }
}
```

---

## 13. Pitfalls and How to Avoid Them

| Symptom | Likely cause | Fix |
|---|---|---|
| `FIBER_ERR_INVALID` from a blocking call in `main` | Invariant 10.A — main never blocks | Move the work into a worker fiber; let main only `fiber_yield()` |
| `FIBER_ERR_INVALID` from `fiber_mutex_lock` after `fiber_critical_enter` | Invariant 10.B — no blocking inside a critical section | Either shorten the critical section so the mutex isn't needed, or use `fiber_mutex_trylock` |
| `fiber_create_static` returns `NULL` | Misaligned stack, size below `FIBER_MIN_STACK`, or `FIBER_MAX` reached | Check buffer alignment, size and pool capacity |
| `FIBER_ERR_OVERFLOW` crash | Stack canary tripped — fiber overflowed its stack | Increase the stack size; review deep recursion / large locals |
| Consumer never wakes after `fiber_cond_signal` | Signal raced ahead of the wait (no edge latched) | Use a predicate flag and re-test it under a mutex / critical section, as in §8 |
| Consumer wakes "spuriously" | Broadcast wakes every waiter; only one wins | Always re-test the predicate in a `while` loop after `fiber_cond_wait`, as in §12.1 |
| `fiber_destroy(self)` returns `FIBER_ERR_INVALID` | Self-termination was attempted in a critical section | Leave the section first |
| `fiber_join(self)` returns `FIBER_ERR_INVALID` | By design — you cannot wait on yourself | Use a different fiber |
| Application freeze under load | Long-running compute fiber starves others between ticks | Sprinkle `fiber_yield()` in long loops; or bump `preemption_ms` for fairer slices |

---

## 14. Quick API Cheat-Sheet

```c
/* lifecycle */
fiber_runtime_init(ms);
fiber_t *f = fiber_create(fn, arg, stack_size);
fiber_t *f = fiber_create_static(fn, arg, buf16aligned, size);
fiber_yield();
fiber_destroy(f);                         /* or fiber_destroy(fiber_self()) */

/* introspection */
fiber_self();  fiber_main();  fiber_is_main(f);

/* critical section (nestable, masks IRQs + suppresses preemption) */
fiber_critical_enter(); /* … */ fiber_critical_exit();

/* mutex (FIFO, non-recursive, owner-checked) */
fiber_mutex_t *m = fiber_mutex_create();
fiber_mutex_lock(m); /* … */ fiber_mutex_unlock(m);
fiber_mutex_trylock(m);
fiber_mutex_destroy(m);                   /* must be free + no waiters */

/* condition variable (signal == broadcast) */
fiber_cond_t *c = fiber_cond_create();
fiber_cond_wait(c);                       /* not from main, not in critical */
fiber_cond_signal(c);                     /* wakes ALL current waiters */
fiber_cond_destroy(c);                    /* must have no waiters */

/* join */
fiber_join(other);                        /* not main, not self, not in critical */
```

For deeper background — scheduler internals, port contract, FCB layout —
see [fiber-architecture.md](fiber-architecture.md).
