# Console test

The test prints `Console test` at startup, then `counter = 0`, `counter = 1`,
and so on at one-second intervals. The heartbeat runs in a fiber and uses
the platform millisecond timer. Build the two targets in separate directories.
Use fresh build directories if you previously configured from the old source
location.

From the repository root, for Linux with GCC:

```sh
cmake -S applications/console_test/cmake -B build-console-linux \
  -DTIMA_TARGET=host_linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-console-linux
./build-console-linux/console_test
```

Linux routes `/dev/tty3` to stdout. Press Ctrl+C to stop the test.

For STM32H750, put `arm-none-eabi-gcc` and its binutils on `PATH`:

```sh
cmake -S applications/console_test/cmake -B build-console-h750 \
  -DTIMA_TARGET=stm32h750 -DCMAKE_BUILD_TYPE=Release
cmake --build build-console-h750
```

The H750 build produces `console_test.elf`, `console_test.bin`, and
`console_test.map`. The image is linked for internal flash at `0x08000000`.
It uses the nominal 64 MHz reset HSI clock and the HAL's 1 ms SysTick;
it does not require the external crystal or an audio codec.
`/dev/tty10` selects USART1 (PA9 TX, PA10 RX), at **115200 baud, 8N1**.
When the board is ready, use a 3.3 V serial adapter with a common ground.

The application selects the [Linux](../../../boards/host_linux/cmake/board.cmake)
or [STM32H750](../../../boards/stm32h7/cmake/board.cmake) board fragment. The
[Linux port guide](../../../boards/host_linux/fiber/README.md) covers the optional
disk image, libucontext and host regression test. A disk image enables FatFs on
`/dev/flash`.
Each build directory also has `compile_commands.json` for editor diagnostics.
