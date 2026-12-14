# C library helpers

The sources use the [framework's Allman style](../framework/README.md).

- `sprintk(out, capacity, format, ...)` requires the destination capacity
  including the terminator. It and `vsnprintk()` return the untruncated
  length; check for a negative result or a count at least as large as the
  buffer. The formatter supports `d i u o x X c s p % n`, integer lengths
  `hh h l ll z` (and legacy `L` and `Z`), and the usual width, precision and
  flags. `%n` supports `int *` and `long *`. Floating-point and wide-character
  formats are not supported. Integer formatting does not depend on Newlib
  Nano's `printf` support.
- `tima_atoi()` and `tima_atoi_n()` detect malformed and overflowing input;
  clear `errno` first if you need to distinguish valid zero from failure.
  IPv4 parsing leaves the output unchanged on failure.
- The legacy `tima_itoa*()` and `tima_ftoa()` helpers still require
  caller-sized output buffers. The UTC date helpers use static result
  storage; serialize calls and copy out any result you need to retain.

Run the host regression test from the repository root:

```sh
gcc -std=c11 -Wall -Wextra -Werror -Isystem -Ic_lib \
  c_lib/*.c c_lib/tests/libc_test.c -o /tmp/tima-libc-test
/tmp/tima-libc-test
```
