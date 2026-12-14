# Framework

Use Allman braces, four-space indentation without tabs, and a space before
control-statement parentheses (`if (ready)`), but none before function
parentheses (`pipe_is_empty(pipe)`). The directory-local `.clang-format` encodes
this style while allowing a one-line guard such as `if (pipe == NULL) return;`.

## Queues

- [Pipe](pipe.h) is a FIFO of caller-owned payload pointers and byte lengths.
  `pipe_send()` allocates a private list node from the generic heap, not a
  copy of the payload. When full, it drops the oldest node and, if requested,
  returns that payload pointer to the caller. Allocation failure leaves the
  queue unchanged. `pipe_get()` removes and frees the oldest node, then
  returns the original payload pointer and optionally its length.
  Keep payload storage valid until read or evicted; the pipe never frees it.
  Request the evicted pointer if you need it to reclaim the payload.
  `pipe_global_init()` needs no setup with the system heap. Drain with
  `pipe_get()` before reinitializing the pipe or releasing the descriptor.
- [Byte buffer](buffer.h) uses only caller-owned storage. It reserves one
  slot, replaces the oldest unread byte on overflow, and reports unread
  bytes through `buffer_get_size_in_use()`. Bulk operations are not atomic
  across bytes. A bulk read returns the number read, including zero bytes
  stored as data.

## Critical sections

Fiber is the only multithread backend. Compile with `USE_FIBER` and include the
[fiber sources](../fiber/fiber.cmake) and the target's fiber port. Use the same
setting for the system and heap so pipe send/get cannot interrupt an
in-progress heap allocation or free. System startup initializes fiber before
device and application initialization. With fiber, `SYSTEM_EVENTS()` dispatches
process callbacks on the main fiber and then yields; a worker only yields.
Standalone builds without `USE_FIBER` keep polling.

Each module uses its own `*_CRITICAL_START()` / `*_CRITICAL_END()` pair,
prefixed with `PIPE`, `MESSAGE`, or `BUFFER`. With `USE_FIBER` they call
`fiber_critical_enter()` and `fiber_critical_exit()` from
[fiber.h](../fiber/fiber.h). Without it, they default to `DI()`/`EI()`. To reuse
a module on another platform, define both macros before including its header.

On the single-core STM32H7 fiber port, normal maskable IRQ handlers can use
these queues. The final exit restores the previous interrupt mask; PendSV
cannot switch fibers inside the critical section or preempt an IRQ using the
default priorities. Do not call the queue APIs from NMI or fault handlers.
The legacy non-fiber IRQ hooks do not necessarily preserve the previous
mask. Initialize the [heap](../interface/heap.h) from `/dev/memory0` before
using the pipe. Pipe send/get still
allocate or free nodes, and send/fullness checks scan the list. Keep
ISR-facing pipes short and measure the worst-case latency; use a preallocated
byte buffer if the IRQ has a tight deadline.

The board UART, CAN and Wi-Fi Click code still needs to migrate from the retired
APIs. The optional STM32F446 stepper now uses a fiber but still needs its
board-specific hardware headers and a fiber port for that target.

## Host tests

Run the framework regression tests from the repository root:

```sh
cc -std=c11 -Wall -Wextra -Werror \
  -Iframework -Isystem -Iinterface \
  system/system.c system/device.c interface/heap.c \
  boards/host_linux/library/system_heap.c \
  framework/buffer.c framework/message.c framework/pipe.c \
  framework/tests/framework_test.c \
  -o /tmp/tima-framework-test
/tmp/tima-framework-test
```

This tests the heap and queues with polling hooks. To test the fiber
runtime with a mock `/dev/fiber`, add `-DUSE_FIBER -Ifiber` and compile
`fiber/fiber.c` and `fiber/fiber_sync.c` as well. Host tests do not
exercise actual exception entry or board peripherals.
