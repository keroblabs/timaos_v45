# Introduction and architecture

TIMAOS is a small C runtime for projects that select the services they need at
build time. It is not a single firmware image or a requirement to use threads
and a filesystem. An application and a board profile choose source files,
publish named devices, and register lifecycle callbacks. The kernel provides
the registry, device dispatch, and the startup and event machinery that connect
those pieces.

## Repository map

| Directory | Responsibility |
|---|---|
| [`system/`](../system) | Kernel and device registry, shared types and platform contracts, and the definitions of standard driver API tables |
| [`boards/`](../boards) | Target-specific startup, linker scripts, interrupt/context-switch code, hardware drivers, and build fragments |
| [`applications/`](../applications) | Application entry points, project configuration and source selection, and product-level behavior |
| [`interface/`](../interface) | Services that use registered devices: timer, debug console, and heap |
| [`framework/`](../framework) | Data structures and reusable logic, currently byte rings, message queues, and pointer-based pipes |
| [`fiber/`](../fiber) | Optional scheduler, synchronization, and worker lifecycle; machine context handling stays in the board's `/dev/fiber` provider |
| [`fatfs/`](../fatfs) | Optional FAT implementation with TIMA device binding for block access |
| [`c_lib/`](../c_lib) | Selectable C helpers, including integer formatting, parsing, networking helpers, and date conversion; not a mandatory application library |

## Layers and dependency direction

An application should depend on public interfaces appropriate to its work:
file operations for files, a timer service for deadlines, and a device API
for direct control of a known peripheral. The board supplies the implementation
behind those interfaces.

```text
 Application                         Board / target
     |                                  |
     | choose and use modules           | provide devices, IRQ hooks,
     v                                  | startup code and linker layout
 Interface services, Fiber, FatFs       |
     |                                  |
     +-------- use kernel contracts ----+
                       |
              system registry + device API

 Framework and portable libraries provide reusable logic to these layers.
 Their dependencies on locks, buffers, and allocation are explicit.
```

In the diagram, the arrows into the kernel are dependencies on its public
contracts. At runtime, calls also flow the other way: the kernel invokes a
registered callback or a driver's function pointer. This is not a source
dependency on that driver. For example, the kernel need not include a UART
header to open `/dev/tty10`.

The intended kernel boundary is `system/`. Code there must not know which
optional service implements a feature. [System and startup](kernel/system.md#kernel-dependency-boundary)
lists the current Debug and Fiber exceptions to that rule. An existing
exception is not a precedent for adding another include.

## Registration and composition

The board and application are brought together at link time. A descriptor
registered with `DECLARE_DEVICE_SECTION()` becomes discoverable by
`device_open()`. A function registered for a startup phase is called when that
phase is dispatched. Registration is not initialization: a descriptor can be
visible before the hardware or service behind it is ready.

The [boot sequence](kernel/system.md#startup-sequence) defines *when*
initialization runs; individual modules own *what* initializes. For example:

- The heap service's critical callback opens `/dev/memory0` and takes its
  backing region from the board. The kernel does not allocate or initialize
  the heap directly.
- The Fiber module, when selected, starts its scheduler from its own critical
  callback and opens `/dev/fiber`. It can do this before heap initialization.
- FatFs opens a storage device only when the application requests a mount or
  format. `/dev/flash` is a device name; `/flash/report.txt` is a filesystem
  path once that volume is mounted.

The intended build is a set of selected sources and providers, not one
program in which every feature is compiled and then disabled by conditionals.
See [build composition](modules/composition.md) for minimal and richer profiles.

## Interfaces versus frameworks

An **interface service** adapts a general application need to platform
devices. For example, Timer opens the board's timer channels and turns clock
readings into software deadlines. A **framework primitive** implements a
reusable operation independent of device discovery. A byte ring needs caller
storage and a guard, not a TIMA device name. A pointer pipe also needs an
allocator for its nodes. The current framework provides TIMA defaults for
these dependencies; [the reuse guide](modules/interface-framework.md#using-framework-code-in-another-project)
explains what a standalone consumer must supply.

FatFs spans the two categories: its filesystem algorithms are generic, but
the TIMA version deliberately adapts volume operations to the device registry.
The same boundary applies to future third-party modules: keep portable code
and platform integration separable and compile only the integration selected
by the application.

## Current targets and examples

| Target | What the repository currently provides |
|---|---|
| [Hosted Linux](../boards/host_linux) | Native console and timer devices, a RAM heap provider, a cooperative Fiber port, and optional `/dev/flash` backed by a raw disk image |
| [STM32H750](../boards/stm32h7) | A console firmware build, USART and timer devices, a RAM heap provider, and a Cortex-M7 Fiber port driven by SysTick and PendSV |
| [STM32F446](../boards/stm32f446) | A RAM heap provider and older board drivers and make fragments. This is not a target of the console CMake project. Check the dependencies of each older driver before selecting it. |

Linux and STM32H750 use the [console test project](../applications/console_test/cmake/README.md)
as a smoke test. Its heartbeat is a useful source example, not a production
application template or a demonstration of every module. The
[application guide](application-development.md) is the growing reference for
new projects.

## Where to go next

- Understand [system registration and boot phases](kernel/system.md) before
  designing a dependency between services.
- Read [device lookup](kernel/device.md) to use an existing peripheral and
  the [driver development guide](kernel/device-driver-reference.md) to add one.
- Select modules using [build composition](modules/composition.md). For new
  independent code, follow the [module integration checklist](modules/integration.md).
