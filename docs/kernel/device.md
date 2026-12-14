# Devices from the kernel perspective

The device layer maps a case-sensitive name to a registered
[`device_data_t`](../../system/device.h) and an index. It does not allocate
handles, manage a file namespace, or know how a driver initializes its
hardware. This chapter explains the behavior in
[device.c](../../system/device.c). See the [driver development reference](device-driver-reference.md)
to implement a descriptor.

## Names and indices

A caller uses an exact `/dev/` prefix. A driver descriptor stores the name
**without** that prefix. Only the **last** character of the registered name
selects a matching rule.

| Registered `name` | Caller path | Resolution |
|---|---|---|
| `"memory0"` | `/dev/memory0` | Literal match; index `0` |
| `"fiber"` | `/dev/fiber` | Literal match; index `0` |
| `"flash"` | `/dev/flash` | Literal match; index `0`; a filesystem may later expose `/flash` as a volume alias |
| `"tty*"` | `/dev/tty3` | A nonempty decimal suffix parsed as index `3`, then checked by `validate(3)` |
| `"socket?"` | `/dev/socket?listen:1200` | The driver receives `"?listen:1200"` and returns the endpoint index |

A literal name ending in digits does not parse the digits. `/dev/memory0`
matches the literal `"memory0"`; a separate indexed family named `"memory*"`
would have different rules. Use stable, descriptive names and keep them
unique across the selected board and application. Avoid registering both
a literal `"tty3"` and an indexed family that accepts `3`. Matching order
is registration order, not a specificity ranking.

For `*` names:

- The suffix must contain only `0` through `9`. A plus or minus sign, a
  hexadecimal prefix, whitespace, and trailing data are invalid. Leading
  zeroes resolve to the same numeric index.
- The parser detects overflow beyond `UINT32_MAX`. The actual hardware
  range is set by the driver's `validate` callback, which is required for
  this pattern. `MAX_DEVICE_INDEX` in the header is not a check performed
  by the current parser.
- One descriptor can serve many channels. The index is not the descriptor's
  position in the registry. A sparse board mapping such as TTY 10 and TTY 14
  is valid if its validator accepts just those indices.

For `?` names:

- The requested suffix must include `?`. It is passed to `get_index()` as
  a writable copy starting at `?`, with a terminator. The copy must fit
  the current 128-byte buffer including the terminator.
- The driver owns the rest of the grammar and returns a nonnegative `int`
  on success or a negative value to reject the candidate. It must not retain
  the copy beyond the callback. The kernel does not resolve a host name or
  allocate an endpoint on its own.

These are device names, not directory paths. There is no generic `/dev`
directory enumeration, path normalization, or mount alias in the kernel.
`/flash/log.txt` is interpreted by [FatFs](../modules/fatfs.md#device-paths-and-aliases),
not by `device_open()`.

## What open does

1. Reject a null output pointer. For a non-null output, clear the handle
   before search. Close any existing open handle before using that storage
   again; `device_open()` does not implicitly close it.
2. Require `/dev/` and scan entry slots from `system_Get_Device_Driver()`.
   Ignore descriptors without names. Try a literal or patterned lookup as
   described above; a rejected pattern lets the scan continue.
3. On the first match, call the optional `is_open` callback with the
   **resolved, unmapped** index. A false result fails this open. It does
   not restart search at another descriptor with the same name.
4. Apply `update_index(resolved)` if supplied. Store that value as
   `device_index` and call the optional `init(mapped)` callback.
5. Store the descriptor pointer and return `TRUE`. Otherwise the output
   remains cleared and the call returns `FALSE`.

The pre-open `is_open` check can express availability, but its name does not
mean that the driver has already been initialized by this handle. If a
driver implements both index translation and `is_open`, it must account for
the difference: the public `device_is_open()` call uses the **stored,
mapped** index. The per-handle `init` callback returns `void`; a true open
result is not a report of successful media initialization, TCP connection,
or a successful operation on the channel. See the
[standard API](standard-drivers.md) for later readiness checks.

`device_t` holds the descriptor pointer and resolved index in **caller-owned
storage**. Keep the handle alive as long as it is needed, and treat its
descriptor as driver-owned. There is no kernel lock, ownership count, or
exclusive-open flag on the descriptor. Serialize shared operations, and
do not make a struct copy and close both copies as if they were independent
opens. `device_close()` calls the optional `disable(mapped)` and clears
the handle; it does not free the handle. Closing a null or cleared handle
does nothing.

## Control, channels, and extension tables

| Call | Kernel behavior | What the caller checks |
|---|---|---|
| `device_read_buffer()` | Calls `rx_channel(index, buffer, size)` for nonempty buffers | Actual bytes read, including zero and short reads |
| `device_write_buffer()` | Calls `tx_channel(index, buffer, size)` for nonempty buffers | Actual bytes accepted; short writes are possible |
| `device_is_rx_pending()` | Calls RX with `(NULL, 0)`. `device_read_buffer(dev, NULL, 0)` is the same query. | Pending byte count if supported |
| `device_is_tx_pending()` | Uses `device_ioctrl(dev, DEVICE_IS_TX_BUSY, NULL)` | Driver's busy result, not a guaranteed byte count |
| `device_ioctrl()` | Passes the mapped index, request, and pointer to `io_ctrl`; returns `0` if absent or no handle | The request's documented argument and return contract |
| `device_get_api()` | Returns the descriptor's borrowed `p_api`, or `NULL` without a table | The expected type or standard `api_type`, then required callbacks |
| `device_is_open()` | Checks the handle and optional backend readiness predicate | Whether the handle and backend are usable according to that driver |

Channels may be absent on API-only devices. `device_read()` returns one byte
or `0` when none was received, so use the counted read to distinguish a
received zero byte. `device_write()` discards the transfer count. Prefer
counted I/O when data delivery matters. Control codes in
[device.h](../../system/device.h) give conventional ranges for configuration
and runtime operations, not a universal success convention. `0` alone
cannot distinguish an unsupported control from a supported control whose
result is zero.

For example, the Linux console driver routes `/dev/tty3` to stdout. This
function reports whether the whole message was accepted:

```c
#include "device.h"

bool_t write_ready_message(void)
{
    uint8_t message[] = "ready\n";
    device_t console;
    if (!device_open("/dev/tty3", &console)) return FALSE;

    uint32_t written = device_write_buffer(&console, message, sizeof(message) - 1u);
    device_close(&console);
    return written == sizeof(message) - 1u;
}
```

For another target, obtain the console device name from project
configuration rather than hard-coding the Linux example.

## Socket endpoints

The socket helpers are name builders and handle adapters, not a network
stack. `device_socket_open`, `device_socket_open_url`, and
`device_socket_listen` build `/dev/socket?...` names and call `device_open()`.
A selected backend must register `"socket?"` and implement that grammar.
A host name in that grammar is not a full HTTP URL.

`device_socket_accept()` asks the listening driver for a pending endpoint
through `DEVICE_GET_RUNTIME_VALUE + 1u`. Values at or above `SOCKET_ACCEPTED`
are status values, not endpoint IDs. A successful accept fills a **different,
unused** caller handle with the same descriptor and the accepted index; it
does not reopen or reinitialize the listener. If the caller passes a null
output after a connection is obtained, the helper requests that the driver
drop that connection via `DEVICE_SET_RUNTIME_VALUE` and returns `FALSE`.
Close the accepted handle and listener separately. The
[F446 ESP8266 implementation](../../boards/stm32f446/library/socket_library.c)
is a backend example; not every board supplies sockets.
