# Device driver development reference

This guide is for board and module developers implementing a device.
Callers should start with [device lookup and handles](device.md). A driver
is a regular descriptor with a name and a set of operations. Its source is
selected by the board or project; it registers itself without an entry in
`system.c`.

## 1. Design the public contract

1. **Name the device.** A literal name represents one device. Use a
   trailing `*` if callers choose a decimal channel, or `?` if the provider
   parses endpoint parameters. Store the name without `/dev/` in the
   descriptor and choose a name that will not overlap another provider.
2. **Choose the operation surface.** Use channels for counted byte
   transfers. Use `io_ctrl` for documented control requests. Use
   `p_api` for a typed API, such as a standard storage table or an
   application-owned display API. A driver can have both channels and
   a table, or just a table.
3. **Choose the owner.** The board owns hardware resources and interrupt
   implementation. The driver owns backend state. The caller owns its
   handle and input/output buffers unless a documented operation hands them
   off. State what stays valid after a short transfer, failure, or close.
4. **Define readiness and failure.** Write down what open, initialization,
   successful transfer, and shutdown each mean. Do not report a successful
   byte count for data the driver did not read or accept.

The device layer does not serialize operations for the driver. If two
handles can reach the same register bank or media, define access policy:
single owner, explicit exclusion, or shared references. A close invokes
`disable` for **that** handle's index; it is not automatically a last-close
notification. Manage reference counting in the driver if the hardware needs it.

## 2. Implement and register the descriptor

Use a file-scope descriptor and functions whose lifetime covers the
application. Designated initializers are preferable to positional ones,
especially for the optional fields.

```c
#include "system.h"

/* Illustrative two-channel driver; there is no hardware in this example. */
static uint8_t levels[2];

static bool_t level_validate(uint32_t index)
{
    return index < sizeof(levels);
}

static uint32_t level_read(uint32_t index, uint8_t *data, uint32_t size)
{
    if (!level_validate(index) || data == NULL || size == 0) return 0;
    data[0] = levels[index];
    return 1;
}

static uint32_t level_write(uint32_t index, uint8_t *data, uint32_t size)
{
    if (!level_validate(index) || data == NULL || size == 0) return 0;
    levels[index] = data[0];
    return 1;
}

static const device_data_t level_device = {
    .name = "level*",
    .validate = level_validate,
    .rx_channel = level_read,
    .tx_channel = level_write,
};
DECLARE_DEVICE_SECTION(level_device);
```

If this translation unit is linked, callers open `/dev/level0` or
`/dev/level1`. Each read returns a snapshot, not queued input; the RX
`(NULL, 0)` pending query therefore returns zero. The known zero value
is still distinguishable from no read through the returned count.
Operations on these values would need serialization if shared.

| Descriptor field | Provider guidance |
|---|---|
| `init(index)` / `disable(index)` | Per-open/per-close hooks on the mapped index. Make repeat opens and partial initialization safe according to your ownership model. Global setup belongs in a registered phase, not in every open. |
| `validate(index)` | Required for `*`; check bounds or sparse membership without reserving hardware. |
| `get_index(param)` | Required for `?`; the temporary mutable string starts with `?`. Validate the whole parameter. If an endpoint is reserved here, plan how failure and close release it. Do not keep the parameter pointer. |
| `update_index(index)` | Optional logical-to-backend mapping. Use earlier checks for invalid inputs; there is no kernel-recognized error result from this callback. The stored index is passed to channels, control, and close. |
| `is_open(index)` | Optional readiness/availability check. It sees an unmapped index before open and a mapped index on `device_is_open()`. Design it for both uses, or put checkable readiness behind your typed API. |
| `rx_channel` / `tx_channel` | Typed callbacks with byte counts. An RX call with a null buffer and size zero queries pending input; make it non-consuming. Write zero, short, and full counts mean different things. |
| `io_ctrl` | Document each supported request, argument type and ownership, return result, and whether it can block. An unsupported request conventionally returns zero; do not use that as a universal success indicator. |
| `p_api` / `api_type` | Publish an optional long-lived typed table. Standard APIs use their assigned tag. A private table can use `DEVICE_API_UNSPECIFIED` with a separate application contract. |

For example, `/dev/tty10` and `/dev/tty14` could share one `"tty*"`
descriptor, with validation accepting 10 and 14 and mapping those labels
to two backend slots. Validate before indexing a register or state table.
Do not treat the number after `tty` as the position of the descriptor in
the kernel registry.

## 3. Choose the correct initialization phase

The [system chapter](system.md#startup-sequence) defines all available
phases. Select a phase based on **what your implementation requires**,
not the directory containing the code.

| Need | Recommended boundary |
|---|---|
| Static defaults, low-level setup that depends on no service | Power-up callback, or earlier board reset code if required before TIMA starts |
| A provider used during critical boot (memory, context switching, early clock) | Register the device before boot; make its early callbacks self-contained. If it needs a prerequisite, make that prerequisite available before the dependent critical callback, not by guessing order within the phase. |
| Device setup that uses the heap, clock service, or scheduler | Device or module phase, with the corresponding services selected in the build |
| Application-specific policy or workers | Application initialization or start, after the device/module prerequisites |

`DECLARE_DEVICE_SECTION()` publishes the descriptor. It is not a callback
that runs in `SYSTEM_INIT_DEVICE`. If you also need an initialize-once
function, register it separately, using a file-local `void` function and
the correct phase macro. Handle errors at that boundary, since the registry
does not interpret a callback return value. Do not add a direct call to
`system.c` to force a driver to run.

### Critical providers, heap, and fiber

- **Memory and heap:** `/dev/memory0` supplies a stable writable region
  using `memory_driver_t`. A board can publish aligned static RAM without
  an initialization function. A controller-backed region must be usable
  before the heap installs its metadata; any setup it performs cannot
  allocate from that heap. The heap owns its critical startup hook.
  Allocating drivers include [heap.h](../../interface/heap.h), check
  `heap_malloc()` for `NULL`, and free only their owned blocks. A failed
  `heap_free()` signals an invalid release or corrupted metadata.
- **Fiber:** `/dev/fiber` implements the board port table. Bootstrap uses
  static scheduler state; no heap or dynamic worker stack is needed.
  Save/restore hooks must work before the port's `init` starts scheduling,
  because the heap critical callback may run first.
- **Later workers:** a driver can own a fiber. Start it only after its
  dependencies are ready, choose where stack and context live, handle
  creation failure, and provide cooperative stop/cleanup. Do not make a
  reusable channel driver depend on Fiber just because one application
  uses a background worker; a bounded `poll` operation can support both
  profiles. See [the Fiber reference](../modules/fiber.md#where-fibers-can-live).

## 4. Add a storage device

A storage backend is a regular driver with `api_type = DEVICE_API_MSD`.
The [standard storage contract](standard-drivers.md#mass-storage-msd_driver_t)
defines geometry and the synchronous byte operations. This is the shape
of a registration using functions supplied by a board backend:

```c
#include "system.h"
#include "std_driver.h"

/* Implement these in the selected backend. */
int board_media_init(void);
int board_media_read(uint64_t address, uint8_t *data, uint32_t size);
int board_media_write(uint64_t address, const uint8_t *data, uint32_t size);
uint32_t board_media_blocks(void);

static msd_driver_t media_api = {
    .init = board_media_init,
    .read_block = board_media_read,
    .write_block = board_media_write,
    .get_block_count = board_media_blocks,
};

static const device_data_t media_device = {
    .name = "flash",
    .p_api = &media_api,
    .api_type = DEVICE_API_MSD,
};
DECLARE_DEVICE_SECTION(media_device);
```

- Publish the accessible region's capacity in 512-byte sectors. Use
  `addr_offset` only to select a region at a nonzero byte address; do not
  apply the offset twice. Reject addresses and counts outside the declared
  region and report real I/O errors.
- Do not add a second storage-name table, a legacy disk dispatcher,
  or a manual LUN mapping. FatFs mounts the name by
  `f_mount(&fs, "/dev/flash", 1)` and calls the table directly.
- Design the backend to finish operations before returning, including any
  required device completion or data-cache handling. A separate writable
  path to a mounted volume can corrupt its filesystem. Serialize filesystem
  access and do not mix it with raw writes.
- Omit `write_block` for read-only access. Do not fake a write by passing a
  success code without updating the medium. For removable or failing media,
  document readiness and retry rules and verify unmount/reopen behavior.

The [Linux file-backed driver](../../boards/host_linux/library/file_disc.c)
is an existing implementation; its build option and image limits are in
the [FatFs guide](../modules/fatfs.md#linux-file-backed-device).

## 5. Bound interrupt and concurrency behavior

- An ISR may capture hardware status, update a bounded queue using the
  supported port guard, or request deferred processing. Avoid logging,
  blocking on a worker, formatting strings, or doing disk I/O in an ISR.
- Only use locks and callbacks supported for the current context. In
  particular, do not yield, block, or take an unbounded path with IRQs
  masked. Saving and restoring a previous mask is different from always
  re-enabling interrupts.
- Make shared-state rules explicit in the driver documentation. Register
  one logical device with multiple indices if appropriate, but keep
  independent state for those indices. Indices do not automatically
  provide locking or per-handle custom API state.
- Keep error paths as explicit as success paths. Return short counts or
  typed errors as the API requires, release partially acquired resources,
  and make cleanup safe to call only on the resources actually acquired.

## 6. Build and verify the provider

- Link the driver source into the owning target and use the same registry
  mode as the kernel. A successful compilation does not prove that the
  registration object made it into the final image. Inspect the map or
  test actual `device_open()` with the linked image.
- Test open and close for every supported index class, including invalid
  suffixes and unavailable hardware. Exercise repeated open/close, missing
  callbacks, pending RX, zero data bytes, short I/O, and errors that must
  propagate to the consumer.
- For an early provider, test initialization with the heap unavailable and
  all supported critical hook orders. For storage, mount an isolated scratch
  medium, write/read/unmount/remount, and test read-only and failing paths.
  Never format a user's existing image merely to prove a build works.
- Add a real board check for interrupts, pin assignments, DMA/IRQ timing,
  alignment and memory capacity. Host mocks and cross-linking do not prove
  the physical peripheral works. Existing examples include the
  [system tests](../../system/tests/system_test.c),
  [FatFs tests](../../fatfs/tests/fatfs_test.c), and
  [mocked ESP8266 tests](../../boards/stm32f446/tests/socket_test.c).
- Document the device names, units, control/API types, dependencies,
  contexts, and a way to verify the driver. Keep that documentation
  with this manual as new providers are added.
