# Kernel: system, startup, and shutdown

The system kernel is the lifecycle dispatcher and a registry of static
entries. It supplies the common operating environment, not each service.
The implementation is in [system.c](../../system/system.c) and the registry
contract is in [system.h](../../system/system.h).

## Kernel dependency boundary

**Architecture rule:** `system.c` depends on contracts owned by `system/`,
the C runtime, and board hooks declared through those contracts. It must not
include implementation headers from Interface, Framework, Fiber, FatFs,
application code, or peripheral libraries. It must not call their private
initializers. Optional code plugs into registered callbacks and devices,
rather than being named by the kernel.

**Current implementation:** the dependency rule is not yet fully enforced.

| Dependency in `system.c` | Current behavior | Boundary rule |
|---|---|---|
| `system.h` | Owns callback, registry, and startup declarations | A kernel-local include |
| `<stddef.h>` and standard C facilities | Used for pointer-table handling and hosted diagnostics | C runtime support is not a TIMA module dependency |
| [`debug.h`](../../interface/debug.h) | Currently included, although `system.c` does not call the debug service | Do not require the optional Debug header for the dispatcher |
| [`fiber.h`](../../fiber/fiber.h), when `USE_FIBER` is set | Direct calls implement critical sections, main-fiber-only process dispatch, and yielding | A remaining optional-module dependency; future isolation should express these needs through kernel-owned hooks, not add direct service calls |

There are **no direct heap or fiber initialization calls** in the dispatcher.
Their module-owned critical hooks are the pattern for new features. No
kernel hook API replacing the remaining Fiber calls is implied by this
manual.

## Startup sequence

The board's reset path or host process establishes its basic execution
environment before calling `system_Startup()` once from main context.
The standard [application entry point](../../applications/main.c) calls it.
Registration entries must already be discoverable at that point.

| Order | Phase | Registration | Intended work |
|---:|---|---|---|
| 1 | `SYSTEM_INIT_POWERUP` | `DECLARE_INIT_POWERUP_SECTION(fn)` | Early, self-contained hardware or static-state setup. Do not assume heap, debug, timers, or scheduling are ready. |
| 2 | `SYSTEM_INIT_CRITICAL` | `DECLARE_INIT_CRITICAL_SECTION(fn)` | Early services required by later phases. The heap binds `/dev/memory0`, Fiber starts from `/dev/fiber` when selected, and Timer opens its clock devices. |
| 3 | `SYSTEM_INIT_DEBUG` | `DECLARE_INIT_DEBUG_SECTION(fn)` | Establish diagnostics. The optional Debug service opens its configured device here. |
| 4 | `SYSTEM_INIT_DEVICE` | `DECLARE_INIT_DEVICE_SECTION(fn)` | Initialize board peripherals and drivers that require completed critical setup. |
| 5 | `SYSTEM_INIT_MODULE` | `DECLARE_INIT_MODULE_SECTION(fn)` | Initialize selected higher-level modules against the devices and services they require. |
| 6 | `SYSTEM_INIT_APPLICATION` | `DECLARE_INIT_APPLICATION_SECTION(fn)` | Prepare application state and validate dependencies. |
| 7 | `SYSTEM_START_MAIN_APPLICATION` | `DECLARE_APPLICATION_SECTION(fn)` | Start application work: for example, create workers or make polling state ready. |
| loop | `SYSTEM_RUN_PROCESS` | `DECLARE_PROCESS_SECTION(fn)` | Run bounded work on each dispatch until shutdown. |

`SYSTEM_START_SUB_APPLICATION` and `DECLARE_SUB_APPLICATION_SECTION` are
defined, but the stock `system_Startup()` does not dispatch that phase. Do not
put essential setup there and assume it will run.

### Ordering and failure

- Phase order is defined. Order **within** a phase follows the registration
  table and is not a portable dependency mechanism. Do not depend on source,
  CMake, or linker order to start one critical service before another.
- Put consumers in a later phase than their prerequisites if they need those
  prerequisites initialized. For example, a device-stage driver may allocate
  if the selected build includes the heap; a critical-stage callback must not
  assume the heap callback has already executed.
- The heap and Fiber demonstrate independent critical initialization:
  Fiber bootstrap allocates no heap memory, and the `/dev/fiber` IRQ
  save/restore hooks work even when heap initialization is first.
- Phase functions use `ptr_module_t`, a `void fn(void)` contract. The
  dispatcher does not collect status codes, retry failures, or roll back
  successful callbacks. A module must handle optional failures explicitly
  and must not publish readiness if initialization failed. The heap and
  Fiber boot hooks stop startup when their mandatory provider is unusable.
- Registration describes available providers. A successful `device_open()`
  can precede media, clock, or connection readiness. Check the applicable
  driver contract instead of treating visibility as readiness.

## Registry and linker contract

The registry holds pointers to `data_section_t` entries. Each entry has a
type and a handler. Use the registration macro for the correct type so the
consumer interprets the handler correctly.

| Use | Macro | Reader or dispatcher |
|---|---|---|
| Regular device descriptor | `DECLARE_DEVICE_SECTION(descriptor)` | `system_Get_Device_Driver()` and the device name search |
| Lifecycle or process callback | `DECLARE_INIT_*_SECTION(fn)`, `DECLARE_APPLICATION_SECTION(fn)`, `DECLARE_PROCESS_SECTION(fn)` | The phase dispatcher |
| One board hardware configuration | `DECLARE_HW_CONFIG_SECTION(config)` | `system_Get_Hw_Config()` retrieves the first matching entry |
| Legacy separate custom registry | `DECLARE_CUSTOM_DEVICE_SECTION(object)` | `system_Get_Custom_Driver()` |
| Numbered application/module list | `SYSTEM_SECTION_LIST(object, type)` | `system_List_Get_Item(type, index)` |

A custom device API normally belongs to `device_data_t.p_api` on a
**regular** device. Do not register it twice or confuse that mechanism with
the separate custom registry. [Standard driver APIs](standard-drivers.md)
explains the type tags.

There are two registry implementations:

- **Hosted constructor registry (without `USE_SECTIONS`).** GCC constructors
  add entries before `main()`. The table can hold 512 entries. If registration
  failed, startup reports the failure and returns without dispatching callbacks.
- **Linker registry (`USE_SECTIONS`).** Registrations emit pointers into
  `.list_section`. The linker must retain the section when garbage collecting,
  align the pointer table, and define `__list_start` and one-past-end
  `__list_end`. See the [H750 linker script](../../boards/stm32h7/link/STM32H750VBTX_FLASH.ld)
  and the [host test linker fragment](../../system/tests/sections.ld).

Use the same registry mode for the whole target. Check the final link map
when a registered callback or driver is missing, especially if providers
are in a static archive. A symbol marked `used` in its source file does
not, by itself, cause an archive member to be linked. Handlers and
descriptors must live for as long as they remain registered.

`system_Get_Item()` is a separate low-level helper for a bounded table of
pointers. Its `start` and `end` arguments delimit the table, and it steps
by a pointer's width, not a `uint32_t`'s width. Do not confuse a registry
slot, a logical list index, and a hardware/device index. The version and
build date/time getters are currently placeholders, not configuration probes.

## Event loop

`system_Startup()` calls `system_Events()` repeatedly while the system is
running. A `DECLARE_PROCESS_SECTION()` callback should do bounded work and
return. It can poll one event, service a state machine, or idle the board.
An unbounded process callback prevents the other registered callbacks from
running. Recursive process dispatch is suppressed.

In a polling build, the event loop is the dispatcher. In a fiber build, the
current kernel dispatches process callbacks only on the main fiber and
yields after dispatch. A worker calling `system_Events()` yields instead
of running the main callbacks. The `SYSTEM_EVENTS()` compatibility macro
expands to the call when `TIMA_OS` is selected; otherwise it is a no-op.

`USE_FIBER` is a build-wide choice. In the polling path the kernel guards
its shared run/shutdown state with platform `DI()` and `EI()`. The fiber
path uses the scheduler's paired critical-section functions. Neither
path makes arbitrary application code thread-safe or supplies a global
multicore lock.

## Shutdown

`System_PowerDown()` guards against duplicate and recursive requests. If
the system is running, it dispatches the shutdown phases in this order:

1. `SYSTEM_RUN_POWERDOWN_CRITICAL`
2. `SYSTEM_RUN_POWERDOWN_DEVICE`
3. `SYSTEM_RUN_POWERDOWN_MODULE`
4. `SYSTEM_RUN_POWERDOWN_APPLICATION`

`DECLARE_POWERDOWN_SECTION(fn)` registers an application-phase shutdown
callback. Where a board or module needs a different phase, the low-level
registration is `SYSTEM_SECTION_CALL(fn, phase)`. This is not reverse
startup order. Do not defer flushing files until after the storage driver
may be shut down. Finish work that needs active devices explicitly before
requesting power-down, or arrange the appropriate phase.

The function clears the run flag, and the startup loop returns. It does
not automatically reboot, power off physical hardware, unmount volumes,
or reclaim every application resource. Own those actions in the appropriate
layer. See the [application development reference](../application-development.md#shutdown-and-recovery)
for an application shutdown sequence.
