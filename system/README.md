# System services

The system, device and heap modules use the same Allman,
four-space style as the [framework](../framework/README.md).

The toolchain is GCC: Linux for hosted builds and Arm GCC for STM32F446 and
STM32H750. macOS with GCC is unverified. RP2350B is a future target; MSVC is
not supported.

- System startup uses either the `USE_SECTIONS` linker registry or GCC
  constructors on hosted builds. Call `system_Startup()` once from main.
  The heap registers a critical startup callback to attach to
  `/dev/memory0`. With `USE_FIBER`, the fiber module registers its own
  critical callback. Neither has a direct call in the dispatcher.
  They can run in either order: fiber bootstrap does not allocate,
  and `/dev/fiber` supplies IRQ hooks before the scheduler starts.
- The [Linux](../boards/host_linux/library/system_heap.c),
  [STM32H7](../boards/stm32h7/library/system_heap.c), and
  [STM32F446](../boards/stm32f446/library/cpu_driver.c) boards each register
  one `/dev/memory0` using the `memory_driver_t` API in
  [std_driver.h](std_driver.h). The heap uses that region for its lifetime
  and does not allocate fallback storage.
- Include [heap.h](../interface/heap.h) for heap functions. Allocations are
  zeroed and fundamentally aligned. Invalid or repeated frees return
  `FALSE` without modifying the heap. `USE_FIBER` selects nestable
  fiber critical sections; polling builds use the platform IRQ hooks.
  Error and debug callbacks must not block, yield, or mutate the heap.
- In fiber builds, process callbacks run only on the main fiber and
  recursive dispatch is suppressed. Override `FIBER_DEFAULT_PREEMPTION_MS`
  in [fiber_config.h](../fiber/fiber_config.h) or with a compiler definition.
- Devices use names such as `/dev/tty12` for indexed drivers and
  `/dev/socket?192.168.1.2:1200` for parameterized drivers. Open and accept
  into caller-owned storage; `device_close()` closes the device and clears
  the handle without freeing that storage. Drivers manage their own open
  state when needed. Serialize operations on the same handle or driver.
- Register a `device_data_t` with `DECLARE_DEVICE_SECTION`. All devices use
  channel callbacks that transfer buffers and return byte counts. An RX call
  with `NULL` and size zero queries the number of pending bytes.
- A driver can publish a function table of a documented, driver-specific
  type through `p_api`. Applications call `device_get_api()` on the open
  handle and must check for `NULL` before using the table. The pointer is
  borrowed from the driver. Generic consumers can check `api_type` before
  interpreting standard API tables from [std_driver.h](std_driver.h), such as
  `DEVICE_API_MSD` for storage.
- The [STM32F446 ESP8266 driver](../boards/stm32f446/library/socket_library.c)
  accepts `/dev/socket?HOST:PORT` (IPv4 address or hostname) and
  `/dev/socket?listen:PORT` when built with `TIMA_OS`. Opening queues an AT
  command; it does not wait for the TCP connection to complete. The driver
  uses `/dev/tty5` and requires the module to join Wi-Fi.

## FatFs on TIMA storage devices

```mermaid
flowchart LR
    app["Application"] --> fs["FatFs"]
    fs -->|"mount: device_open('/dev/flash')"| registry["TIMA device registry"]
    registry -->|"device_get_api()"| api["msd_driver_t"]
    fs -->|"sector I/O to byte addresses"| api
    api --> media["Storage backend"]
```

Include [std_driver.h](std_driver.h) and register storage with
`DECLARE_DEVICE_SECTION`, for example with `name = "flash"`,
`api_type = DEVICE_API_MSD` and `p_api` pointing to an `msd_driver_t`. The name
lives only in the device descriptor. The backend uses byte addresses and
synchronous I/O; its block count is measured in 512-byte sectors starting
at `addr_offset`. A missing `write_block` makes the volume read-only.

Link [ff.c](../fatfs/ff.c) and [ffunicode.c](../fatfs/ffunicode.c) and include
[ff.h](../fatfs/ff.h). Mount with `f_mount(&fs, "/dev/flash", 1)` and use paths
such as `/flash/log.txt` or `/dev/flash/log.txt`. Dropping `/dev` gives a short
alias for the same mounted volume; `/dev` itself is reserved. Mode `0` binds
the device but delays media initialization until the first filesystem
operation. Numeric paths such as `0:/log.txt` also work after binding. Device
names are case-sensitive, and `FF_VOLUMES` bounds the number of open volumes.
Close files before unmounting by either name; unmount releases the device
handle and removes the alias. Use
`f_mkfs("/dev/flash", ...)` only when intentionally formatting the media.

FatFs calls the device's storage API directly. Do not mix raw writes with
filesystem access on the same mounted medium.

## Host regression tests

Run the system regression tests from the repository root:

```sh
gcc -std=c11 -Wall -Wextra -Werror -Isystem -Iinterface \
  system/system.c system/device.c interface/heap.c \
  system/tests/system_test.c -o /tmp/tima-system-test
/tmp/tima-system-test
```

For the linker registry, add `-DUSE_SECTIONS -Wl,-T,system/tests/sections.ld`.
For fiber, add `-DUSE_FIBER -Ifiber` and compile
`fiber/fiber.c` and `fiber/fiber_sync.c` too. The system tests supply a
test `/dev/memory0` and, with fiber enabled, a test `/dev/fiber`. This
models IRQ masking, not real exception entry.

The FatFs integration test creates a fresh disk image and refuses to overwrite
an existing one:

```sh
test_dir=$(mktemp -d)
gcc -std=c11 -Wall -Wextra -Werror -Isystem -Iinterface -Ifatfs \
  -DTIMA_HOST_DISK_IMAGE="\"$test_dir/flash.img\"" \
  system/system.c system/device.c interface/heap.c \
  boards/host_linux/library/system_heap.c boards/host_linux/library/file_disc.c \
  fatfs/ff.c fatfs/ffunicode.c fatfs/tests/fatfs_test.c -o "$test_dir/fatfs-test"
"$test_dir/fatfs-test"
rm -- "$test_dir/fatfs-test" "$test_dir/flash.img"
rmdir -- "$test_dir"
```

To exercise the STM32F446 socket registration, open, accept and I/O paths with
a mocked UART:

```sh
gcc -std=c11 -Wall -Wextra -Werror -DTIMA_OS -Isystem -Iinterface -Iframework \
  system/system.c system/device.c interface/heap.c interface/timer.c framework/pipe.c \
  boards/host_linux/library/system_heap.c boards/stm32f446/library/socket_library.c \
  boards/stm32f446/tests/socket_test.c -o /tmp/tima-esp8266-test
/tmp/tima-esp8266-test
/tmp/tima-esp8266-test join-later
```
