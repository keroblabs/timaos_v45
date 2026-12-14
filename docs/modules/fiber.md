# Fiber reference

Fiber is an optional single-core scheduler for work that benefits from
independent control flow. It is not mandatory for the kernel, any reusable
algorithm, or a TIMA application. The same driver or module can often
provide a bounded polling step and a separate fiber-based adapter.

The current tree has a portable runtime and board ports for Linux and
STM32H750. The [console heartbeat](../../applications/console_test/source/app_main.c)
and [host regression](../../boards/host_linux/fiber/tests/fiber_test.c) are
reference uses. They are not a requirement that every application or
subsystem use the same fiber pattern.

## Select and start the runtime

Link the portable sources from [fiber.cmake](../../fiber/fiber.cmake) and
one board port that registers `/dev/fiber` with the
[standard Fiber API](../kernel/standard-drivers.md#fiber-ports-fiber_driver_t).
Define `USE_FIBER` consistently for the kernel and any selected services
or framework modules using the fiber guard. In a polling-only build,
leave out those sources and use the platform IRQ hooks.

`system_Startup()` dispatches the fiber module's registered critical
callback. It binds the port and establishes the caller as the main
fiber using static control blocks, without heap allocation. It can run
before or after the separate heap hook. Do not manually call the private
startup callback or create workers before the runtime is ready. A program
that deliberately starts the runtime without the stock startup dispatcher
can call `fiber_runtime_init(period_ms)` from main, after device registration,
and check its boolean result.

- **Linux:** cooperative switching within one OS thread. Call `fiber_yield()`
  in long CPU work. A blocking OS call stalls all fibers on that thread.
  The port's IRQ mask is a scheduler model, not POSIX signal masking.
- **STM32H750:** preemptive slicing from a 1 ms SysTick and deferred PendSV
  switches, plus cooperative yield. Keep the port's interrupt priority,
  stack and floating-point rules intact.

The main fiber is immortal. It runs the system process callbacks and
must remain able to run. This is not SMP or a priority scheduler: a tick
or a yield lets the core select another runnable fiber, not guarantee a
deadline, a particular per-application ordering, or that a blocking
library call becomes asynchronous.

## Create and own a worker

Include [fiber.h](../../fiber/fiber.h) for lifecycle and
[fiber_sync.h](../../fiber/fiber_sync.h) for synchronization.

| Call | Contract |
|---|---|
| `fiber_create(fn, arg, size)` | Allocates a control block from the static pool and asks the port for an owned stack. `size == 0` selects the configured default. |
| `fiber_create_static(fn, arg, buffer, size)` | Uses a caller-owned stack. The buffer must meet `FIBER_MIN_STACK` and `FIBER_STACK_ALIGNMENT`, and remain valid until the scheduler has retired the worker. |
| `fiber_yield()` | Requests a switch, with deferred dispatch if required by the mask. It is harmless before startup; it is not a blocking wait, a timer, or a guarantee of how many other fibers will run. Do not yield while relying on a critical section. |
| `fiber_self()` / `fiber_main()` | Return the current and main control-block handles. The runtime has no main handle until initialized. |
| `fiber_destroy(target)` | Marks a non-main fiber for termination and wakes joiners. Successful self-destruction does not return and is not allowed inside a critical section. |

Both creation functions return `NULL` on failure. Check status and whether
the port can allocate or create the requested stack. The `arg` pointer is
not copied; use storage that outlives every possible use by the worker.
Do not pass a pointer to a local variable from a startup callback that
will return before the worker uses it.

Returning from the worker marks it as terminated. The scheduler reclaims
its control block and any owned stack from a different context, not while
the outgoing worker is still using its own stack. This does not close
files, free application allocations, or unlock the worker's mutexes.
Arrange cooperative stop and cleanup before returning. Do not use
`fiber_destroy()` as a general cancellation mechanism for a worker
holding a lock, owning live hardware, or queued on a wait object. A
control block can be reused; a `fiber_t *` is not a durable identifier
for a previously finished worker.

### Example: an application-owned static worker

This example intentionally keeps the argument and stack in static storage.
The application selects Fiber and Debug; on creation failure its policy is
to report the failure and stop rather than continue without the worker.

```c
#include "system.h"
#include "fiber.h"
#include "debug.h"

typedef struct
{
    uint32_t input;
    uint32_t result;
    bool_t done;
} app_job_t;

static app_job_t job = {.input = 42};
static _Alignas(FIBER_STACK_ALIGNMENT) uint8_t job_stack[FIBER_DEFAULT_STACK];

static void run_job(void *arg)
{
    app_job_t *work = arg;
    uint32_t result = work->input / 2u;  /* Input is immutable after start. */

    fiber_critical_enter();
    work->result = result;
    work->done = TRUE;
    fiber_critical_exit();
}

static void start_job(void)
{
    if (fiber_create_static(run_job, &job, job_stack, sizeof(job_stack)) == NULL)
    {
        debug_printk("Application: could not start job\n");
        System_PowerDown();
    }
}
DECLARE_APPLICATION_SECTION(start_job);
```

Read `done` and `result` together under the same short guard, and keep the
stack reserved until the worker is known to have retired. Do not call another
worker with that same stack simply because it published `done`.

## Synchronization and contexts

| Primitive | Contract |
|---|---|
| `fiber_mutex_create()` / `fiber_mutex_destroy()` | Use a bounded static pool. Destroy only when there is no owner or waiter. |
| `fiber_mutex_lock()` | Nonrecursive, owner-checked mutex with FIFO waiter handoff. This blocking API is rejected from main or inside a critical section, even if a lock is currently free. |
| `fiber_mutex_trylock()` | Nonblocking attempt, usable by main in normal runtime context. Check the result; `FIBER_ERR_INVALID` can indicate the mutex is held or invalid. |
| `fiber_cond_wait()` / `fiber_cond_signal()` | Wait queues for workers. `signal` broadcasts to current waiters, not to future waiters. It does not store a notification when nobody is waiting. |
| `fiber_join(target)` | Worker-only wait for termination. Multiple joiners may wait on the same live target. Do not join yourself or main, or use a stale handle that could be reused for a different worker. |

`fiber_cond_wait()` takes no mutex and does not atomically release and
reacquire a caller mutex. Do not copy a POSIX `pthread_cond_wait` pattern
directly. A predicate must be protected by the owning protocol; a signal
between a predicate check and starting the wait can be missed. If a
notification must be retained, use a queue or remembered state and a
wait protocol that prevents lost wakeups, or use bounded polling with
yield. Recheck the predicate after a wake; another worker may have
consumed the condition first. Do not hold a mutex that a signaler needs
while waiting for that signal.

`fiber_critical_enter()` / `fiber_critical_exit()` nest and restore the
outermost saved IRQ mask. Use them for short state updates, not for file
access, long output, blocking waits, or calls that may yield. Keep
blocking operations out of main and out of interrupt handlers. On the
Cortex-M port the critical pair can protect bounded state updates from
normal maskable ISRs; it is not a lock for NMI, faults, or concurrent host
threads.

## Where fibers can live

| Owner | Useful pattern | Boundary to preserve |
|---|---|---|
| Application | A bounded worker for sampling, logging, or a UI task | Start after application dependencies; stop or drain before shutdown |
| Device driver | A worker that progresses a protocol or deferred I/O | Do not block in an ISR or impose Fiber on every consumer. If practical, expose the same bounded service step for polling builds. |
| Interface service | Queue and serialize work for a device, such as a file or output worker | Keep device ownership and timeouts in the service; do not make the kernel start it |
| Framework | A separate wrapper that feeds a reusable queue or algorithm from a worker | Keep the reusable primitive independent of the worker and device names |
| Additional module | A task adapter around independent processing code | Keep the codec/parser/algorithm usable without Fiber; select its execution adapter per project |

Main process callbacks must return. When a worker needs to interact with
TIMA's event system, it can yield; it should not try to take over main's
process dispatch. Use a [software timer](interface-framework.md#hardware-clock-and-software-timers)
or an explicit event to control a periodic task rather than treating yield
as a fixed time delay.

## Resources and configuration

[fiber_config.h](../../fiber/fiber_config.h) contains the default pool and
stack settings. Apply overrides to the core, port, and users consistently.

| Macro | Default in the portable header | Meaning |
|---|---:|---|
| `FIBER_MAX` | 8 | Total control blocks, including the immortal main fiber |
| `FIBER_DEFAULT_STACK` | 2048 bytes | Used by `fiber_create(..., 0)` |
| `FIBER_MIN_STACK` | 256 bytes | Lower bound, not a guarantee of enough space for a port or workload |
| `FIBER_STACK_ALIGNMENT` | 8 bytes | Low-address alignment expected of caller-supplied stacks |
| `FIBER_DEFAULT_PREEMPTION_MS` | 1 | Default number of 1 ms ticks per slice. The `DEFAULT_PREEMPTION_TIME_MS` alias can also be overridden for startup. |
| `FIBER_MUTEX_MAX` / `FIBER_COND_MAX` | 8 each | Static sync-object pool limits |
| `FIBER_CANARY` | `0xDEADBEEF` | Guard word at the low address of a worker stack |

The Linux board fragment uses 64 KiB default stacks, 16 KiB minimum,
and 16-byte alignment. Linux allocates owned stacks with mapped guard
pages; static stacks use caller storage. On STM32H750, owned stacks come
from the shared heap after startup. `FIBER_HEAP_SIZE` adds a stack budget
to the shared RAM region rather than reserving a separate allocator.
Budget the H750 exception stack separately from worker stacks.

For example, `-DFIBER_DEFAULT_PREEMPTION_MS=7u` sets seven ticks per
slice in the registered bootstrap. Zero is clamped to one. Linux remains
cooperative regardless of the period. On a hardware port, verify both
the tick rate and switch latency; the canary detects some overflows,
but is not a complete stack bounds proof.

For deeper context-switch internals, see the
[scheduler design](../../fiber/docs/fiber-architecture.md), the
[H750 port guide](../../boards/stm32h7/fiber/README.md), and the
[host port guide](../../boards/host_linux/fiber/README.md).
