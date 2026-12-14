# Building around the kernel

Select the implementation that your project can afford and use. Linking a
service often creates both code costs and runtime prerequisites: for example,
linking the heap service installs a startup callback that requires
`/dev/memory0`. Omitting the service should remove its code, static storage,
registrations, and required providers when nothing else uses them.

## Select a profile

| Profile | Select | Normally leave out |
|---|---|---|
| Minimal polling | Kernel, platform IRQ hooks, and only the required board drivers and application process callbacks | Fiber, FatFs, heap, Debug, Timer, or Framework components unless the application needs them |
| Polling with services | Minimal profile plus an explicit service such as Timer, Debug, or a framework queue; add heap and its region if an allocator is needed | Fiber and filesystem if they do not justify their footprint |
| Fiber-based | Kernel, `USE_FIBER`, Fiber sources, a `/dev/fiber` provider, and only the required services. Use caller-owned stacks or explicitly fund port-owned stacks. | Unused queues, storage, and drivers |
| Storage-enabled | A polling or fiber profile plus the TIMA FatFs sources and a supported `DEVICE_API_MSD` device | Storage adapters or volumes the product does not use |

These are composition choices, not four prepackaged build presets. The
current console project is a particular **fiber-based test application**. It
selects Fiber, Debug, Heap, and Timer, and optionally adds hosted FatFs.
There is no current console CMake switch that turns it into a polling
application; create a polling target with its own profile instead.

## Dependency closure

Select the sources and providers together:

| Component | Source and provider requirements |
|---|---|
| Kernel | [`system.c`](../../system/system.c) and [`device.c`](../../system/device.c), the shared `system/` headers, and platform IRQ hooks in polling builds. The [current kernel dependency exceptions](../kernel/system.md#kernel-dependency-boundary) still require access to `debug.h` at compile time and Fiber when `USE_FIBER` is set. |
| Debug | [`debug.c`](../../interface/debug.c), device registry, and `DEV_PRINTK` naming a usable output driver. Callers that use `debug_printk` directly require the implementation. |
| Timer | [`timer.c`](../../interface/timer.c), registry, and suitable timer/optional RTC devices. For a profile that omits Debug, make the `DEBUG_PRINTK` routing inactive (for example with `_NO_DEBUG`); explicit logging calls still need a provider. |
| Heap | [`heap.c`](../../interface/heap.c) and exactly one `/dev/memory0` provider. Only select the heap if your workload needs it or one of its selections does. |
| Byte buffer / message queue | Select [`buffer.c`](../../framework/buffer.c) and/or [`message.c`](../../framework/message.c) as needed. Supply shared types and guard hooks. These do not require a heap. |
| Pipe | [`pipe.c`](../../framework/pipe.c), guard hooks, and an allocator implementing the selected `heap.h` contract. The TIMA implementation needs initialized heap storage for its queue nodes. |
| Fiber | Include [`fiber.cmake`](../../fiber/fiber.cmake) or select its two sources, link one board port that registers `/dev/fiber`, and apply `USE_FIBER` consistently to affected translation units. Bootstrap does not require a heap; the H750 port requires it for dynamically owned stacks. |
| FatFs | [`ff.c`](../../fatfs/ff.c), [`ffunicode.c`](../../fatfs/ffunicode.c) for the supplied long-file-name configuration, device dispatch, and a registered storage provider. Storage and filesystem do not require Fiber. |
| C helpers | Select the required [`c_lib`](../../c_lib/README.md) functions. Do not add a different formatting library merely to select the kernel. |

If a driver uses a framework module, it pulls that module into the profile.
For example, the H750 UART build includes the byte buffer. If an application
uses Timer for a polling deadline, Timer and the board clock become required
even though the application did not choose Fiber.

## Keep conditional compilation at boundaries

Use the project or board build configuration to select sources and
providers. An application feature should have an explicit dependency or
a deliberately supported no-feature path. Do not leave an undeclared,
uninitialized placeholder that appears to work.

**Prefer:**

- Select `logger_to_file.c` **or** `logger_to_console.c` in the target;
  publish one logger contract to callers.
- Select the UART implementation with the board source list and choose
  the target device path in project configuration. Do not put board names
  in the caller's logic.
- Set a stack, tick, or cache policy once in a configuration header or
  target compile definition. Apply it consistently to all files sharing
  the affected ABI or locking contract.
- Check feature availability where you obtain an optional service or
  open a device, then either provide the documented alternative or fail
  clearly. Do not turn a missing driver into a successful operation.

**Avoid:** a new `#ifdef` around every call, multiple opposing “want”
and “don't want” macros, compile-time branches in a portable algorithm for
board selection, or relying on link-time dead-code removal to exclude an
always-registered module. Keep necessary ABI, CPU, linker, or upstream
configuration conditionals local to the boundary that owns them.

For example, a **new project's** polling target would start with a source
list like this, assuming `main.c` and `board_port.c` are its own files:

```cmake
add_executable(polling_app main.c board_port.c)
target_compile_features(polling_app PRIVATE c_std_11)
target_sources(polling_app PRIVATE
    "${TIMA_ROOT}/system/system.c"
    "${TIMA_ROOT}/system/device.c"
)
target_include_directories(polling_app PRIVATE
    "${TIMA_ROOT}/system"
    "${TIMA_ROOT}/interface" # Current system.c include of debug.h.
)
```

In that example `board_port.c` supplies the board's IRQ hooks and any
selected driver registrations. It does not import a Fiber port when the
target does not use Fiber. On a linker-table target also select the proper
script and `USE_SECTIONS`. Add modules and their providers to the target
only when the application uses them.

`USE_FIBER`, `USE_SECTIONS`, and `TIMA_USE_CONFIG` are presence-based
switches in the current code. Omitting a definition is different from
writing `-DUSE_FIBER=0` when source uses `#ifdef USE_FIBER`.

## Memory-constrained builds

Start with the least capable profile that meets the product requirements,
then measure the linked image and the running application's high-water
usage. Consider separately:

- **Protocol and feature code:** Flash/ROM for driver stacks, FatFs, library
  tables, formatting, and synchronization.
- **Permanent RAM:** `.data` and `.bss`, registered device state, driver
  queues, filesystem volume objects and windows, heap arena, and static
  scheduler pools.
- **Stack peaks:** main/IRQ stacks and each live worker, including library
  calls, temporary buffers, interrupt context, and optional long-file-name
  working space. Fiber's static control blocks are not the same cost as
  worker stacks.
- **Runtime allocations and bursts:** pipe queue nodes, dynamic worker
  stacks on H750, driver buffers, and simultaneous open files. The H750
  heap serves both application allocations and dynamic stacks; budgeting
  their sum matters.

For a small product, replace long-lived worker tasks with bounded process
callbacks where possible, prefer caller-owned rings/messages to a heap
pipe when payload lifetimes allow it, and omit FatFs if raw block storage
or no storage meets the requirement. If FatFs is selected, configure and
test the features and number of volumes actually needed. Consult the
[Fiber budget](fiber.md#resources-and-configuration) and
[FatFs configuration limits](fatfs.md#configuration-and-limits) before
reducing those allocations.

## Build the existing reference targets

Run these commands from the TIMAOS repository root. The
[console CMake project](../../applications/console_test/cmake/README.md)
requires CMake 3.18 or later. Give each board its own build directory.

**Linux (native GCC):**

```sh
cmake -S applications/console_test/cmake -B build-console-linux \
  -DTIMA_TARGET=host_linux -DBUILD_TESTING=ON
cmake --build build-console-linux
ctest --test-dir build-console-linux --output-on-failure
```

The board defaults to the C library's `ucontext`. If the development headers
and library for `libucontext` are already installed, you can configure
`-DFIBER_USE_LIBUCONTEXT=ON`. Set the optional `TIMA_HOST_DISK_IMAGE` path
for [hosted FatFs](fatfs.md#linux-file-backed-device).

**STM32H750 (Arm GNU toolchain on `PATH`):**

```sh
cmake -S applications/console_test/cmake -B build-console-h750 \
  -DTIMA_TARGET=stm32h750 -DCMAKE_BUILD_TYPE=Release
cmake --build build-console-h750
```

The board fragment supplies the toolchain flags, startup code, IRQ/context
port, and linker script. The outputs include `console_test.elf`,
`console_test.map`, and `console_test.bin`. A linked image verifies the
build, not runtime behavior on physical hardware. STM32F446 is separate:
its [board directory](../../boards/stm32f446) contains legacy make fragments
and drivers, not another `TIMA_TARGET` value for this CMake project.

When adding a module, test a build **with** and **without** it so the
choice remains real. The [integration checklist](integration.md) describes
what to document for every new independent module.
