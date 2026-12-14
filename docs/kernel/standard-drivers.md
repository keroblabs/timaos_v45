# Standard driver APIs

[std_driver.h](../../system/std_driver.h) is the home of standard driver
function tables shared across TIMA modules. The kernel's
[device descriptor](../../system/device.h) carries an optional `p_api`
pointer and `api_type` tag, but does not implement any of these tables.
A driver that only needs ordinary byte channels can leave `p_api` unset.

## Publishing and consuming a table

1. A driver defines a long-lived table of the appropriate type. It sets
   `device_data_t.p_api` to that table, sets the corresponding `api_type`,
   and registers the descriptor with `DECLARE_DEVICE_SECTION`.
2. The consumer opens the device, verifies the tag for a standard table,
   gets the pointer with `device_get_api()`, and checks the callbacks it
   requires. A device can be open without offering a table.
3. Keep the handle open while using the API. The pointer is borrowed; do not
   free it, replace its callbacks, or keep it as a substitute for an open
   handle. On failure after a successful open, close the handle you acquired.

| Tag | Table | In-tree consumer | Typical path |
|---|---|---|---|
| `DEVICE_API_MSD` | `msd_driver_t` | FatFs or an explicitly authorized raw block consumer | `/dev/flash` |
| `DEVICE_API_MEMORY` | `memory_driver_t` | Heap service | `/dev/memory0` |
| `DEVICE_API_FIBER` | `fiber_driver_t` | Fiber runtime | `/dev/fiber` |
| `DEVICE_API_UNSPECIFIED` | A private table, or no table | Code that knows the driver's separate contract | Driver-defined |

The tag is not size, version, or ABI negotiation. The caller must know the
type defined by the shared header. `device_get_api()` neither checks that
type nor calls a table's initializer. The `init` field in a standard table
is also distinct from the descriptor's per-open `init(index)` callback.

## Mass storage: `msd_driver_t`

TIMA exposes storage as byte-addressed synchronous block I/O. The
filesystem above it works in 512-byte logical sectors (`MSD_BLOCK_SIZE`).
The table has no embedded device name or LUN: the descriptor supplies the
name and the device registry supplies the lookup.

| Field | Contract |
|---|---|
| `init()` | Initialize or check the medium. Return `0` on success and a nonzero result on failure. FatFs requires this callback. Be prepared to reinitialize after a remount. |
| `read_block(address, buffer, size)` | Fill the entire buffer, or report failure. Address and size are in **bytes**. FatFs requires this callback. |
| `write_block(address, buffer, size)` | Complete the whole write synchronously, or report failure. The input buffer is read-only. A missing callback makes the volume read-only. |
| `get_block_count()` | Optional query for the number of sectors accessible to this descriptor. |
| `page_count` | Fixed sector count used when the query is absent. It is not a physical flash erase-page count. `msd_get_block_count()` implements the choice. |
| `addr_offset` | Byte address where the exposed region begins. Sector count is relative to that region. |

If a volume has `addr_offset = 4096`, reading sector 2 at a count of 3
requests a read at byte address `4096 + 2 * 512 = 5120`, with a size of
`3 * 512 = 1536` bytes. The FatFs adapter performs that conversion. Do not
add the offset again in the callback. A driver must still bounds-check
against the medium or partition it owns. Geometry must be nonzero for
the volume to become ready.

The current [FatFs adapter](../../fatfs/ff.c) assumes synchronous storage
writes. There is no separate flush callback in `msd_driver_t`. A buffered
or DMA-based backend must wait for completion or surface the error within
its public operation; it must not report successful completion while
silently leaving a pending transfer. Do not infer a power-loss durability
guarantee beyond what the backend actually provides.

`msd_driver_t` callbacks take no handle, descriptor, or device index. If a
board exposes multiple regions, give each descriptor a table and callbacks
that address its own backend. Do not rely on an implicit global "last
opened volume" or on the kernel passing the mapped index to table calls.
See [add a storage device](../modules/fatfs.md#add-a-storage-device) and the
[Linux disk-image provider](../../boards/host_linux/library/file_disc.c).

## Memory: `memory_driver_t`

The heap binds a writable RAM region through `/dev/memory0`. This is a
memory provider, not an allocator or an I/O channel.

| Field | Contract |
|---|---|
| `init()` | Optional early setup. Return `0` on success. A static RAM region can omit this callback. Do not allocate from the system heap here. |
| `size()` | Required. Return the backing region size in bytes as `size_t`. |
| `get()` | Required. Return the writable base address, or `NULL` if unavailable. The region must remain valid and reserved for the consumer's lifetime. |

The heap's private critical callback validates this provider, aligns the
usable base, and reserves its own metadata within the region. Sizes that
cannot be represented by the heap's 32-bit bookkeeping, wrapping address
ranges, and regions too small for the allocator are rejected. The usable
size may be smaller than the provided region. Do not use any part of the
arena as a second buffer pool or advertise it simultaneously to another
owner.

Linux and F446 provide 32 KiB of static storage by default. The H750
provider includes the configured fiber stack budget when `USE_FIBER` is
selected. See their providers in
[Linux](../../boards/host_linux/library/system_heap.c),
[F446](../../boards/stm32f446/library/cpu_driver.c), and
[H750](../../boards/stm32h7/library/system_heap.c).

## Fiber ports: `fiber_driver_t`

The fiber device separates the scheduler from the platform's context
mechanism. An application creates workers through [fiber.h](../../fiber/fiber.h);
it should not drive a fiber port table directly.

| Field | Port responsibility |
|---|---|
| `init(period_ms, callbacks)` | Prepare the main context and switch machinery. Do not allocate from the system heap. Retain the pointer to the runtime's read-only, long-lived callback table. |
| `stack(op, descriptor)` | Allocate, prepare, or free a stack according to `stack_op_t`. Return `TRUE` on success and leave the descriptor unchanged on failure. |
| `request_switch()` | Request a context switch, preserving a pending request while the port's IRQ mask is held. Do not dispatch a switch against partially initialized context state. |
| `irq_lock()` | Save and mask the prior interrupt/scheduler state, returning a `uint32_t` token. Must work before the port initializer runs. |
| `irq_unlock(previous)` | Restore the saved state. Do not unconditionally enable interrupts. A cooperative port may dispatch a pending switch when restoring an enabled state. |
| `fatal(code)` | Report a fatal port/scheduler error using platform facilities and do not return. |

Stack operations have different ownership rules:

- `FIBER_STACK_ALLOCATE`: read `stack_size`, return an aligned usable
  `stack_base`, and record an ownership handle in `allocation`.
- `FIBER_STACK_INIT`: create the saved context within the supplied stack and
  replace `stack_base` with the saved context. Leave room for the canary at
  the original low address. The runtime passes a copy of the descriptor, so
  the original bounds and allocation remain available for cleanup.
- `FIBER_STACK_FREE`: free only the owned allocation and clear the descriptor
  on success. A caller-owned static stack is not freed by the port. `INIT`
  and `FREE` run with scheduling masked.

The runtime gives the port `tick_isr` for a 1 ms tick, `sched_swap` for
selecting the next context while masked, `current_is_terminating` for a
port that needs to know whether the outgoing context is ending, and
`trampoline` as the entry point of a new context. The trampoline does not
return. The preemption period is a count of 1 ms ticks per slice; the
cooperative Linux port does not start an asynchronous timer.

The [Linux port](../../boards/host_linux/fiber/fiber_port.c) maps owned
stacks with a guard page. The [H750 port](../../boards/stm32h7/fiber/fiber_port.c)
uses PSP/PendSV for contexts and uses the system heap for dynamically created
stacks **after** bootstrap. The heap and Fiber critical callbacks can run in
either order: `init` is allocation-free and IRQ save/restore can run first.

## Private APIs and future standards

A module can publish its own table in a module-owned header. For example, an
LCD module can define `lcd_api_t` for pixels, drawing, and configuration,
store its table in a descriptor for `/dev/lcd0`, and document which
callers may use it. It need not edit `system.h` or `std_driver.h` just to
publish that table. With `DEVICE_API_UNSPECIFIED`, the kernel does not know
its type: do not cast the result of opening an arbitrary path to `lcd_api_t`.
An application that allows selection of drivers must agree a private type
or version contract separately.

Promote a private table to `std_driver.h` only when independent providers and
consumers need a common standard. Define the tag, units, ownership, required
and optional callbacks, validity and error semantics, and initialization
requirements. Add a guide for the new API and test at least one provider
through ordinary registration and lookup. Keep driver-specific code out of
the kernel. The [driver development guide](device-driver-reference.md)
shows how to register and test a provider.
