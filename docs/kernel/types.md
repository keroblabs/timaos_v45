# Kernel: types and platform configuration

[`system/types.h`](../../system/types.h) is the central portability header for
types, constants, and low-level declarations shared by TIMA modules. It is
not a place to allocate board state or publish every module's private
structure. The architecture separates the shared contract from the
platform that fulfills it.

## Platform selection, not compiler inference

Choose the board and application configuration in the build. With
`TIMA_USE_CONFIG`, `types.h` includes `config_tima.h` from the selected include
path. For example, the [console project configuration](../../applications/console_test/source/config_tima.h)
defines `TIMA_OS` and selects a console path for the board. A path constant in
that file does not create a device; a linked driver must register it.

Platform choices such as IRQ behavior, RAM layout, device names, time sources,
and peripheral pins come from the board and project. Do not infer them from
the compiler vendor, redefine a standard typedef with `-D`, or add a new
board-name conditional to portable application logic to choose a peripheral.
When a compiler flag selects a **board configuration**, the build is making
the choice explicitly; the compiler is not the source of the hardware policy.

The current header has some legacy portability machinery: conditional
Windows includes, a disabled block of old integer typedefs, and GCC
attribute mappings. Those are not evidence of a maintained Windows target
or instructions for introducing new compiler-specific types. GCC with C11
is the working toolchain in the documented hosted and embedded build paths.
Keep unavoidable compiler and ABI differences at the portability and
board boundaries.

## Shared types and declarations

| Item | Meaning and usage |
|---|---|
| `uint8_t`, `uint16_t`, `uint32_t`, `uint64_t` and signed variants | Exact-width integer types from `<stdint.h>`. Use fields of a stated width when the device, file, or driver API requires one. |
| `size_t`, `ptrdiff_t`, `uintptr_t` | Standard native-width types for sizes, pointer differences, and representing an object pointer as an integer, respectively. Do not cast an address to `uint32_t` to make it work on one board. |
| `bool_t`, `TRUE`, `FALSE` | TIMA's `unsigned char` boolean convention. Use boolean returns where the interface specifies them, not as a substitute for a byte count or status code. |
| `handler_t`, `HANDLE` | Opaque `void *` aliases. Neither specifies the lifetime or type of the pointed-to object; neither is a `device_t`. |
| `ptr_module_t` | A `void (*)(void)` lifecycle callback. Its lack of arguments and return value are part of the registration contract. |
| `ptr_event_t` | A callback accepting opaque sender and data pointers. The owning module documents their meaning and lifetime. |
| `ptr_print_t` | A printf-style output callback returning `int`. For uses such as a heap diagnostic, respect the caller's locking and allocation restrictions. |
| `NULL` and `__IO` | Compatibility definitions if not supplied already. `__IO` is `volatile`; it does not make operations atomic or replace any lock or hardware memory barrier. |
| `NEG_U32` | The unsigned all-ones value. Use it as a sentinel only where a caller and provider agree on that convention. |

`types.h` also includes common C runtime headers such as `<string.h>`,
`<stdio.h>`, `<stdarg.h>`, `<time.h>` and `<stddef.h>`. Use the type required
by each public signature. In particular, native `size_t` and `time_t` do not
define a portable wire or disk format, and the in-memory layout of `device_t`
or a driver function table is not a persistent ABI.

## IRQ, events, and diagnostics hooks

- `DI()` and `EI()` name `_cpu_disable_irq()` and `_cpu_enable_irq()`.
  The selected board or host adapter supplies the implementations. Pair
  calls in the same context. Document whether the port preserves a
  previously masked state; older polling hooks are not interchangeable
  with the Fiber driver's explicit save/restore token.
- `_cpu_pio()` and `CPU_pio_reset()` are legacy board-hook declarations.
  Their presence in the header is not a complete implementation or a
  portable GPIO API for applications.
- `SYSTEM_EVENTS()` is a compatibility wrapper around `system_Events()` when
  `TIMA_OS` is defined; otherwise it is a no-op. Include `system.h` to use
  the declared function on TIMA. The wrapper is not a generic sleep,
  timer, or synchronization operation.
- `DEBUG_PRINTK` defaults to an empty macro. The optional Debug header
  routes it to `debug_printk` unless `_NO_DEBUG` is selected. Never put
  state changes or required calls inside its arguments; they may not be
  evaluated. Debug output also requires a usable registered device.

Compiler attributes `NAKED`, `WEAK`, and `INLINE` are spelling adapters in
the current header, not permission to implement assembly startup, weak
overrides, or platform-specific policies throughout the kernel. A board
port owns hardware-specific entry points and tests the actual compiler
and ABI it uses.

`ABS` and `MIN` are arithmetic macros that can evaluate an argument more
than once; do not pass an increment or other side effect. `APP_RGB(r,g,b)`
packs a value in RGB565. A display driver still owns any byte ordering
or wire-format conversion needed by its peripheral.

## Placement rules

1. Put shared portable types and platform-facing hook declarations in the
   common header. Keep target settings in the selected `config_tima.h` or
   board-owned headers.
2. Keep storage and device objects in an owning source file. Do not
   define global storage in `types.h` to share a value between translation
   units. Use a module header for a required `extern` declaration or, where
   practical, expose a function or device API instead.
3. Keep `device_t` and descriptor types in [device.h](../../system/device.h).
   Put standard driver tables in [std_driver.h](../../system/std_driver.h),
   and private APIs in the providing module's header. Do not turn
   `types.h` or `system.h` into an include aggregator for optional modules.
4. Use explicitly sized values, explicit units, and checked conversions at
   driver boundaries. Validate both the hosted and target builds when
   changing shared types, especially pointer, size, alignment, and timing
   assumptions.

See [build composition](../modules/composition.md) for selecting one consistent
configuration per target.
