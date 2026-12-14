# FatFs reference

The TIMA port of FatFs provides filesystem algorithms and a device-facing
volume binding. It is an optional module, not part of kernel startup. It
combines reusable filesystem code with an interface to registered TIMA
storage devices.

```text
 f_mount("/dev/flash") -> device_open -> DEVICE_API_MSD table
 file operation       -> FatFs       -> sector-to-byte mapping
                      -> read_block or write_block -> media
```

In the TIMA port, the binding is inside [ff.c](../../fatfs/ff.c). There is
no separate `disk_unit` registry, external `diskio` adapter, or MAL layer to
link. An STM32 vendor example with its own FatFs integration is a separate
project; do not mix its headers or low-level disk layer into a TIMA target.

## Select the sources

Link [`ff.c`](../../fatfs/ff.c) and, for the supplied long-file-name
configuration, [`ffunicode.c`](../../fatfs/ffunicode.c). Include
[`ff.h`](../../fatfs/ff.h) from the TIMA `fatfs/` directory, and use that
directory's [`ffconf.h`](../../fatfs/ffconf.h). The port needs kernel device
dispatch and the standard storage table, plus at least one linked storage
driver you intend to use. It does not need Fiber. The default configuration
uses caller-owned objects and stack long-name working space instead of
requiring a system heap for the FatFs binding itself; individual backends
and applications can have other dependencies.

## Add a storage device

1. Implement synchronous byte-addressed I/O using `msd_driver_t` from
   [std_driver.h](../../system/std_driver.h). FatFs needs media `init`,
   `read_block`, and a usable block count. Implement `write_block` for
   write access; omit it for a read-only device.
2. Set `get_block_count` or the fixed `page_count` to the number of
   512-byte sectors accessible **within** the exposed region. Set
   `addr_offset` to that region's byte offset if needed. The adapter will
   add it once and check that each transfer fits the geometry.
3. Give a regular descriptor a name such as `"flash"` or `"card0"`,
   set `api_type = DEVICE_API_MSD`, and point `p_api` at the table.
   Register it with `DECLARE_DEVICE_SECTION()` and include its source
   in this target. The name belongs to the descriptor, not to the storage
   API table.
4. Ensure that the driver's `init` can verify readiness and that it reports
   nonzero failures. Do not mount an uninitialized region based only on
   the fact that its descriptor can be opened.
5. Test formatting, mounting, multi-sector I/O, failure propagation,
   write protection, and remount on isolated test media before using real
   data. See the [driver development guide](../kernel/device-driver-reference.md#4-add-a-storage-device)
   for a registration template.

The byte calculation is:

```text
address = addr_offset + (sector * MSD_BLOCK_SIZE)
size    = sector_count * MSD_BLOCK_SIZE
```

The adapter passes a 64-bit byte address and a 32-bit byte count. The
backend must finish operations before returning `0`; the adapter does
not have another device flush operation to call. Provide independent
API tables and backend state for independent volumes. The storage
callbacks themselves receive no device index or per-handle context.

### Linux file-backed device

In the [Linux board fragment](../../boards/host_linux/cmake/board.cmake),
`TIMA_HOST_DISK_IMAGE` enables the
[file-backed driver](../../boards/host_linux/library/file_disc.c) at
`/dev/flash`. When configured in the console project it also builds FatFs:

```sh
cmake -S applications/console_test/cmake -B build-console-disk \
  -DTIMA_TARGET=host_linux -DTIMA_HOST_DISK_IMAGE=/path/to/existing.img
cmake --build build-console-disk
```

Supply an existing writable raw image of at least 16 MiB. The driver
exposes the first 32,768 sectors; it does not create, resize, or format
the image. The console heartbeat does not mount it automatically.
For filesystem testing, use a scratch copy. On other targets supply a
backend for that hardware; a portable port does not create an actual
flash, SD, or USB block driver on every board.

## Mount, operate, unmount

Use one persistent `FATFS` object per mounted volume. Use a separate
`FIL` per open file and a `DIR` per open directory. Keep these objects
valid while FatFs holds or uses them; do not mount a volume using an
automatic `FATFS` in a function that returns while the volume remains
mounted. The device handle lives in FatFs's bounded volume binding.

| Call | Effect |
|---|---|
| `f_mount(&fs, "/dev/flash", 1)` | Open and bind the named device, verify its storage API, initialize the medium, and try to load its filesystem. |
| `f_mount(&fs, "/dev/flash", 0)` | Bind the device and filesystem object, but defer media initialization and filesystem loading until an operation needs them. This is not a readiness test. |
| `f_open`, `f_read`, `f_write` | Use a path within a bound volume. Check the `FRESULT` and actual transferred bytes. |
| `f_sync` | Flush filesystem updates for a file you intend to keep open. Check the result; storage writes rely on the synchronous backend contract. |
| `f_close`, `f_closedir` | Release open objects. Check `f_close()` for delayed write errors. |
| `f_unmount("/flash")` | After closing outstanding objects, invalidate the filesystem object, close the TIMA device, and free the volume slot. Either name of the mounted volume works. |

An immediate mount can bind a device and then fail when media initialization
or FAT detection fails. Keep the `FATFS` object valid for a retry, or unmount
the binding if abandoning it. Do not remount a volume or replace its
`FATFS` object while other contexts hold open objects on it.

### Device paths and aliases

- Start a new mount using the full device path, for example `/dev/flash`.
  The mount names the device itself, not a file or subdirectory.
- After binding, both `/dev/flash/LOGS/report.txt` and
  `/flash/LOGS/report.txt` select the **same** volume. The short alias is
  automatic: it drops `/dev`. It does not open a second device. `/dev`
  itself is reserved. The port does not provide an arbitrary alias
  assignment such as mapping `/dev/card0` to `/reports`.
- The device component is case-sensitive. File and directory matching
  inside that component follows FatFs rules. Use a single device name
  component, with no colon or path separator inside it.
- A numeric path such as `0:/LOGS/report.txt` selects an already-bound
  logical slot, not the physical device index. Slots are allocated as
  volumes are opened and can be reused; do not assume volume 0 always
  means flash when several devices are bound.
- Relative paths use FatFs's current drive/directory. `f_getcwd()` emits
  the device path as its prefix. Prefer qualified paths in libraries and
  workers so changes to the current drive do not redirect their I/O.

### Example: append to a mounted volume

Call the mount function once the driver is ready. This example maps a
short write to an application-visible error even when `f_write` itself
returns `FR_OK`.

```c
#include "ff.h"

static FATFS log_volume;

FRESULT mount_log_volume(void)
{
    return f_mount(&log_volume, "/dev/flash", 1);
}

FRESULT append_log(const char *data, UINT size)
{
    FIL file;
    UINT written = 0;
    FRESULT result = f_open(&file, "/flash/log.txt", FA_WRITE | FA_OPEN_APPEND);
    if (result != FR_OK) return result;

    result = f_write(&file, data, size, &written);
    if (result == FR_OK && written != size) result = FR_DENIED;
    FRESULT close_result = f_close(&file);
    return result != FR_OK ? result : close_result;
}
```

Check `mount_log_volume()` before appending. For a read, a shorter count may
mean end of file; do not consume unfilled bytes. For directory traversal,
pair `f_opendir()` with `f_closedir()`. To create a directory, use
`f_mkdir()` on the mounted path and handle a pre-existing directory according
to application policy.

## Errors and provisioning

| Result | A useful first check |
|---|---|
| `FR_INVALID_DRIVE` / `FR_INVALID_NAME` | Full `/dev/...` path for a new binding, correct case and tag, required callbacks, a free volume slot, and no subdirectory in a mount or format path |
| `FR_NOT_READY` | Media present, backend `init` succeeded, device remains usable, and block count is nonzero |
| `FR_NO_FILESYSTEM` | The medium is readable but has no recognized FAT volume; verify partition/offset and format before concluding the disk is blank |
| `FR_WRITE_PROTECTED` | The driver did not expose a write callback |
| `FR_DISK_ERR` | Backend read or write error, or a request rejected by the block adapter; inspect medium and geometry instead of retrying an unsafe write blindly |
| `FR_INVALID_OBJECT` | A file or directory object may outlive its mount or have been closed or replaced |

**Formatting is deliberate and destructive.** Do not call `f_mkfs()`
automatically in response to a mount failure. Verify the device and obtain
the application's authorization before provisioning it. Close files and
unmount first. With the current configuration the caller supplies a writable
workspace of at least one sector. For example, on a positively identified
scratch image:

```c
static BYTE work[2048];
static const MKFS_PARM options = {.fmt = FM_ANY | FM_SFD};

/* Deliberate provisioning of a verified scratch device only. */
FRESULT result = f_mkfs("/dev/flash", &options, work, sizeof(work));
```

`FM_SFD` requests a volume without a partition table. `f_mkfs()` can open a
named device temporarily even before any mount exists and releases that
temporary binding afterward. Formatting does not make file paths usable
until `f_mount()` binds a filesystem object.

## Configuration and limits

- The TIMA adapter currently requires Unix-style volume IDs
  (`FF_STR_VOLUME_ID = 2`), fixed 512-byte sectors, and no multi-partition
  volume mapping (`FF_MULTI_PARTITION = 0`). It can locate a supported
  FAT partition but does not expose several logical partitions through
  one device binding.
- `FF_VOLUMES` is 4 in the supplied configuration. Volume slots, caller
  `FATFS`/`FIL` objects, filesystem windows, and long-name work areas all
  cost RAM. `FF_USE_MKFS` and write support are currently enabled; select
  a smaller, tested profile or omit the module when they are not needed.
  exFAT and 64-bit LBA support are disabled in the supplied configuration;
  that is distinct from 64-bit byte addresses in the driver API.
- `FF_FS_REENTRANT` and `FF_FS_LOCK` are disabled. Serialize filesystem
  calls, including mount/unmount, current directory changes, and formatting.
  A single storage owner is often simpler than multiple fibers sharing
  file objects. Do not use filesystem operations in ISRs or with IRQs
  masked. Do not mix raw writes with a mounted filesystem, even if raw
  callers and filesystem callers use different device handles.
- The included [Unicode helper](../../fatfs/ffunicode.c) is minimal,
  not full Unicode or CP932 conversion. ASCII names are the safe baseline.
  The default no-RTC configuration supplies fixed timestamps rather than
  reading TIMA's RTC. If changing filename encoding or timestamps, verify
  that the accompanying port support is present.

The [integration regression](../../fatfs/tests/fatfs_test.c) covers scratch
images, aliases, mounting more than one device, offset regions, and
read-only and failing paths. Use a fresh image when validating a backend,
and verify the resulting filesystem independently when possible.
