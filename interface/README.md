# Interface services

- [Debug](debug.h) uses `DEV_PRINTK` from the build configuration. One caller
  at a time formats or accesses the console, without masking interrupts.
  Concurrent or recursive calls do not wait. Check the return value if the
  caller must detect a busy console or short write. Do not log from ISRs.
- [Timer](timer.h) uses `/dev/timer0` for milliseconds and `/dev/timer1` for
  microseconds. A legacy driver can provide both values on `/dev/timer0`
  using the requested read size. `/dev/rtc0` is optional. Software timers use
  the monotonic millisecond clock, not the RTC, and support periods up to
  `TIMER_MAX_PERIOD_MS` with wraparound.
- [Heap](heap.h) manages the memory region exposed by `/dev/memory0`.
  The heap module attaches to it through its registered critical
  startup callback. Use `heap_malloc()` and `heap_free()` after startup.

## Host regression tests

Run from the repository root. The test uses the real system registry and
device dispatch with test console and clock drivers:

```sh
gcc -std=c11 -Wall -Wextra -Werror -DDEV_PRINTK='"/dev/test-console"' \
  -Iinterface -Isystem \
  interface/debug.c interface/timer.c interface/tests/interface_test.c \
  system/system.c system/device.c interface/heap.c \
  boards/host_linux/library/system_heap.c -o /tmp/tima-interface-test
/tmp/tima-interface-test
/tmp/tima-interface-test legacy-clock
```
