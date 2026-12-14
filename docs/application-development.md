# Application development reference

An application owns product policy: which hardware capabilities it needs,
when work is performed, what counts as an error, and how to stop safely.
It should use the kernel's registration and device contracts rather than
modify the dispatcher or duplicate driver initialization.

The [console test](../applications/console_test/source/app_main.c) is a
smoke test for startup, timer, console, and fiber execution. It is not a
production example suite. The examples below illustrate application
patterns and are not additional applications in the source tree. Extend
this guide as real projects are added.

## Lay out and select the project

One possible layout, using the existing console project's separation, is:

```text
 applications/<project>/
   cmake/CMakeLists.txt       selected board, source sets, tests
   source/config_tima.h      project device names and build policy
   source/app_main.c         registration and application coordination
   source/...                portable application logic and adapters
   tests/...                 application tests against controlled providers
```

- Start by selecting a [build profile](modules/composition.md#select-a-profile).
  List the actual services you need and the devices each one requires.
  In a memory-constrained product, consider polling with caller-owned
  buffers before adding a scheduler, heap, or filesystem.
- Choose a [board](../boards) or compose a board profile with the required
  peripheral implementations. Keep pin routing, interrupt priorities,
  clock setup, linker scripts, and RAM reservations in that profile.
- Put product-level device paths and feature choices in the project's
  configuration. `TIMA_USE_CONFIG` selects `config_tima.h` via the target's
  include path. A name defined there is not a registered driver; verify
  the board exports a compatible provider.
- Reuse [applications/main.c](../applications/main.c) as the TIMA entry
  point if it suits the build. If the board supplies its own entry, call
  `system_Startup()` once from main context after low-level board startup.
  Do not link two main entry points or call startup from a worker.

## Register work in the right phase

The full sequence is in [System and startup](kernel/system.md#startup-sequence).
An application normally does not need a power-up or critical callback.
Those are for early providers. Use the phases intended for application work:

| Registration | What to do |
|---|---|
| `DECLARE_INIT_APPLICATION_SECTION(setup)` | Validate configuration, open needed devices, initialize application state and buffers, and decide if the application is ready. Optional services must already be selected in the build. |
| `DECLARE_APPLICATION_SECTION(start)` | Start workers or enable polling once setup succeeded. Return so the kernel can continue. This is not a replacement for the event loop. |
| `DECLARE_PROCESS_SECTION(step)` | Run one bounded unit of work. Return promptly whether or not work was available. In a fiber build this callback runs on main. |
| `DECLARE_POWERDOWN_SECTION(cleanup)` | Release or finalize application state that does not require already-shut-down providers. Finish I/O before requesting power-down. |

All of these callbacks are `void fn(void)`. Do not assume a `return` from
a failed setup tells the dispatcher to skip another registered callback.
Keep explicit readiness state, avoid starting dependent work when setup
failed, and choose a reporting, degraded-mode, or shutdown policy. The
stock dispatcher has no automatic rollback.

## Pattern: polling without an application fiber

A polling application keeps state across event-loop iterations. It can use
a clock service without linking a scheduler. The following example uses
the selected Timer and Debug services; it performs a single counted output
per eligible dispatch and reports a startup or clock failure.

```c
#include "system.h"
#include "debug.h"
#include "timer.h"

static timer_data_t heartbeat;
static bool_t running;

static void stop_application(const char *reason)
{
    running = FALSE;
    debug_printk("%s\n", reason);
    System_PowerDown();
}

static void app_setup(void)
{
    timer_start(&heartbeat, 1000u);
    if (heartbeat.status != TIMER_RUN)
    {
        stop_application("Application: no usable millisecond clock");
        return;
    }
    running = TRUE;
}
DECLARE_INIT_APPLICATION_SECTION(app_setup);

static void app_step(void)
{
    if (!running || !timer_check(&heartbeat)) return;

    if (debug_printk("alive\n") != (int)(sizeof("alive\n") - 1u))
    {
        stop_application("Application: console output did not complete");
        return;
    }
    timer_reload(&heartbeat);
    if (heartbeat.status != TIMER_RUN)
        stop_application("Application: could not reload heartbeat");
}
DECLARE_PROCESS_SECTION(app_step);
```

On a polling target the board supplies IRQ hooks without Fiber. On a
fiber-enabled target the same callback can still run on main. Avoid busy
waiting in `app_step`. If the example's console is unavailable, the
diagnostic cannot be assumed visible; the application stops instead of
continuing as if the output succeeded. A real project may record its
failure using a board-supported diagnostic channel.

## Pattern: workers and long-running services

Select [Fiber](modules/fiber.md) when independent control flow improves
the design. Let the module's critical callback initialize the scheduler.
Application code creates workers in a later phase and checks that every
required creation succeeded. Use a static stack for predictable footprint
or a port-owned stack when its resource cost and failure path are
acceptable.

- Break long work into bounded steps. Yield on cooperative targets, and
  remember that a blocking host system call can stall all workers on that
  OS thread. Main is not a worker that may sit in a blocking mutex lock,
  condition wait, or join.
- Give each worker clear ownership of its state and devices. Use a
  [framework primitive](modules/interface-framework.md#framework-primitives)
  appropriate to the data: message IDs, a byte stream, or buffers with
  explicit lifetime. Serialize updates to shared state.
- Do not hold an IRQ mask around device I/O, filesystem calls, or codec
  work. Compute or wait outside a guarded region, then commit a small
  state change under its guard.
- Handle worker completion cooperatively. A worker returning does not
  release your application's locks, handles, or files. If main must wait
  for readiness or shutdown, inspect an application state flag in its
  next dispatch instead of blocking it.

## Use devices and files at the correct layer

Open [devices](kernel/device.md) by configured paths. Validate the returned
table type before using a standard or private driver API. Keep open handles
in application or service state, match each close to an open, and document
whether multiple consumers may share the same backend. A successful open
is not permission to assume a subsequent queued transfer or media
operation succeeded.

When [FatFs](modules/fatfs.md) is selected, mount the device by its
`/dev/...` name and use qualified file paths such as `/flash/log.txt`.
Keep the volume object alive, handle failed mounts without automatically
formatting, and serialize file and volume operations. A file path is not a
device path; do not pass it to the device layer. There is no requirement
to include FatFs simply because a board can expose storage.

Keep project policy in the application and public, reusable functionality
in the appropriate module. If a driver or external library needs an
application-specific fallback, express it through the caller or an adapter
instead of linking the application back into it.

## Shutdown and recovery

1. Stop submitting new requests. Ask workers to stop or complete a defined
   unit of work, and observe completion without blocking the main fiber.
2. Flush and close open files, unmount volumes, then close device handles
   while their backing drivers are still available. Drain borrowed buffers
   before releasing their owners.
3. Request `System_PowerDown()` once the resources that need live devices
   are safe. System shutdown is not the reverse of boot: critical,
   device, and module callbacks precede application cleanup.
4. Treat an unavailable mandatory dependency as an explicit startup
   failure, and document recovery for optional or recoverable failures.
   A retry should acquire a fresh valid handle rather than reuse a cleared
   one, and storage writes must not be blindly repeated after partial errors.

The stock run loop returns from `system_Startup()` after shutdown. It
does not perform a hardware reset or a power-rail transition. The board
or controlling application owns those policies.

## Verification and expanding this guide

Before calling a new application ready:

- Build every supported board and selected feature profile. If a module
  is optional, verify the disabled profile does not link it or reference
  its startup hook.
- Unit-test application logic without hardware where practical. In
  integration tests supply controlled device providers and test missing
  devices, short operations, insufficient memory, and shutdown.
- On the board, verify startup ordering, selected device names, IRQ
  behavior, deadlines, aligned stack usage, and actual memory consumption.
  Check the map and physical I/O; a host mock is not a hardware test.
- For storage, exercise an isolated image or test medium first. Check
  partial writes, filesystem capacity, and recovery without formatting
  a user's existing data.

Add an application chapter or example as projects become available. Record
the supported boards, build command, required device map, phases,
polling/worker model, expected output, resource budget, and test procedure.
Keep a clear distinction between illustrative snippets, smoke tests, and
production reference applications.
