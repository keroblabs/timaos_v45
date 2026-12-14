# Interface and Framework reference

These directories serve different kinds of reuse. Select individual modules
instead of assuming that an application needs everything in either
directory.

| Layer | Role | Examples |
|---|---|---|
| [Interface](../../interface) | Adapt TIMA devices to application-oriented services | Clock and software timers, console diagnostics, heap |
| [Framework](../../framework) | Reusable state and algorithms that do not discover or open devices | Byte rings, fixed-size message queues, pointer FIFO |

A hardware driver can use a framework ring without depending on the console,
and an application can use the timer interface without linking that ring.
Dependency direction matters: the framework should not reach upward into
an application or bind an arbitrary `/dev/...` device to implement a
generic queue.

## Interface services

### Debug console

[`debug.c`](../../interface/debug.c) registers a debug-phase callback. When a
project defines `DEV_PRINTK`, the callback opens that device and requests
115200 baud through `DEVICE_SET_CONFIG_DATA`. The Linux stdout backend
does not need to implement serial configuration. Supply a real console
device for a board that does.

- [`debug_printk()`](../../interface/debug.h) formats into a shared 2048-byte
  buffer and writes up to 2047 bytes. Check the returned byte count if
  output must be complete. A null format or a call before initialization
  returns a negative result, and a missing usable output channel can
  give a zero or short write.
- `debug_read_input(out)` is a nonblocking one-byte poll. It only updates
  `*out` when it reads a byte; zero is a valid received byte.
- Use Debug from task/fiber context, not an ISR or a long IRQ-masked
  section. The current implementation shares one buffer and does not
  provide a per-call serialization lock. Use a single logging owner or
  serialize callers. Do not assume recursive calls or simultaneous output
  are safe.
- In a profile without Debug, exclude its implementation and callers of
  its explicit functions. If a compiled service uses `DEBUG_PRINTK` for
  optional diagnostics, select a logging provider or keep the macro
  disabled, for example via `_NO_DEBUG`.

### Hardware clock and software timers

[`timer.c`](../../interface/timer.c) has its own critical startup hook.
It opens `/dev/timer0` for `uint32_t` milliseconds, `/dev/timer1` for
`uint64_t` microseconds, and `/dev/rtc0` for `time_t` if present. A board
without `/dev/timer1` may support the microsecond request on
`/dev/timer0` based on the requested read size. A short read is an
unavailable value, not evidence that the hardware supports that width.

The clock getters (`timer_get_ms()`, `timer_get_us()`, `timer_now()`) return
zero if the clock read is invalid. If zero could be a valid time, do not
interpret it on its own as proof of hardware readiness. `timer_set_rtc()`
reports a short write through Debug when enabled. Software deadlines
use monotonic milliseconds, not wall-clock time.

A [`timer_data_t`](../../interface/timer.h) is caller-owned:

| Operation | Usage |
|---|---|
| `timer_start(&timer, period_ms)` | Starts a deadline in milliseconds. Check `timer.status == TIMER_RUN`. Invalid periods or a failed clock read leave it stopped. |
| `timer_check(&timer)` | Tests expiry, which is inclusive and latched once observed. This does not sleep or dispatch a callback. |
| `timer_reload(&timer)` | Starts a new deadline using the saved period. Check that the restart succeeded. |
| `timer_get_counter(&timer)` | Returns remaining milliseconds, or zero when stopped, expired, or unreadable. |
| `timer_stop()` / `timer_expire()` | Explicitly stop or mark the entry expired. |

Use at most `TIMER_MAX_PERIOD_MS` and check deadlines within the modular
half-range needed to distinguish a future tick from an old expiry. Start
or zero-initialize each entry before use, and serialize access if more than
one context can change it. An application can test a timer in a bounded
process callback or yield from a worker until it expires. Neither approach
requires reading the RTC or creating a timer fiber.

### Heap

[`heap.c`](../../interface/heap.c) registers a private critical callback.
It opens `/dev/memory0`, checks the memory table and any optional
initializer, and attaches to that provider's region. This is not a
general-purpose multi-arena API. Other code should include
[`heap.h`](../../interface/heap.h), not call `heap_init()` or refer to a
board's static arena.

- `heap_malloc(size)` takes a 32-bit byte count and returns a zeroed,
  fundamentally aligned allocation, or `NULL` on failure. Check size
  conversions and the result.
- `heap_free(ptr)` returns `TRUE` when the block was freed, or `FALSE` for
  an invalid release or heap corruption. A null or repeated release is
  not a valid deallocation.
- `heap_size()` and `heap_in_use()` report region capacity and usage.
  Allocator metadata and alignment affect usable capacity, so usage is
  not just the sum of application payload sizes.
- `heap_check()` and `heap_list_debug()` walk the allocator's state.
  An error handler installed with `heap_set_error_handler()` and any
  heap-walk printer run under the heap guard. Do not block, yield,
  reenter allocation, or mutate the heap in those callbacks.

With Fiber selected, the guard uses nestable fiber critical sections;
a polling target supplies its own IRQ hooks. Use static storage for
anything required before the heap critical callback, and favor bounded
non-allocating structures in timing-sensitive paths. A missing usable
memory provider is a startup fault when the heap module is linked.

## Framework primitives

| Module | Storage and semantics | Use when |
|---|---|---|
| [Byte buffer](../../framework/buffer.h) | Caller-owned storage with capacity `size - 1`. A write to a full ring replaces its oldest unread byte. Bulk I/O is counted but may interleave between bytes. A single-byte read cannot distinguish empty from a stored zero. | You need a bounded byte stream, for example between an interrupt receiver and a polling consumer. Choose an explicit overflow policy. |
| [Message queue](../../framework/message.h) | Fixed storage in the descriptor for `uint16_t` messages. A full queue drops the oldest entry. `message_read()` peeks; `message_get()` consumes ordinary entries; priority entries stay at the head until explicitly removed. | You want lightweight event IDs rather than ownership of variable-length data. |
| [Pipe](../../framework/pipe.h) | FIFO of payload pointers and 32-bit byte lengths. The queue allocates bookkeeping nodes from the heap, not copies of payloads. On eviction, `pipe_send()` can return the evicted pointer. On allocation failure the queue is unchanged. | You need to hand off a buffer without copying, and can define its lifetime and handle allocation failure. |

The producer of a pipe payload keeps it valid until it is consumed or
evicted. If a queue is full and the caller must reclaim an evicted payload,
request the eviction pointer. `pipe_get()` frees the node but returns the
original payload pointer to its owner. Drain a pipe before reinitializing
it, and do not enqueue a pointer to a local buffer whose lifetime ends
before the consumer runs. `pipe_global_init()` currently adds no setup;
it does not initialize the heap.

### Guards and contexts

Each framework module has a paired guard interface:
`BUFFER_CRITICAL_START` / `BUFFER_CRITICAL_END`, `MESSAGE_CRITICAL_START` /
`MESSAGE_CRITICAL_END`, and `PIPE_CRITICAL_START` / `PIPE_CRITICAL_END`.
The defaults use fiber critical sections in a `USE_FIBER` build, and
`DI()` / `EI()` otherwise. Set both macros consistently for a customized
port, including when building the framework's own source files. A guard
around one operation is not a transaction around several calls; for
example a separate `is_empty()` check does not reserve the next item.

Guarded operations still have costs. Pipe operations scan short lists
and can allocate or free under the guard. Use preallocated buffering or
deferred work in a latency-sensitive ISR. On H750 the fiber guard
preserves the previous mask in normal maskable interrupt contexts; it
does not imply safety from NMI, fault handlers, arbitrary POSIX threads,
or other cores.

## Using framework code in another project

Framework independence means that the algorithm does not open a TIMA device
or depend on an application. It does not mean the existing TIMA
translation units build without headers or a platform adapter:

1. Select the framework sources you actually need.
2. Provide compatible shared types/macros through `types.h` and a matched
   lock pair for each selected module. Make the pair fit the new execution
   model (single thread, ISR and foreground, or OS threads). A no-op guard
   is valid only when there truly is no concurrent access.
3. If you select Pipe, provide the `heap.h` allocator contract as well.
   The current source calls `heap_malloc()` and `heap_free()` directly; it
   does not expose a per-queue allocator injection API. Buffer and Message
   do not require the TIMA heap.
4. Do not copy the whole device registry or Fiber runtime solely to get a
   ring buffer if the new platform already provides these contracts.
   Test the supplied guards, queue saturation, zero values, payload
   lifetimes, and allocator failure independently.

For more examples, see the [framework tests](../../framework/tests/framework_test.c)
and [interface tests](../../interface/tests/interface_test.c). See
[build composition](composition.md) for selecting their TIMA implementations.
