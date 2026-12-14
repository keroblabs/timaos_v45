# STM32H7 fiber port

The [board CMake fragment](../cmake/board.cmake) selects the Arm toolchain
and adds the Cortex-M7 port. The application adds the shared scheduler and
selects `USE_FIBER`. The scheduler and heap initialize in separate
critical callbacks. `/dev/fiber` provides IRQ save and restore even if
the heap attaches to `/dev/memory0` first. Scheduler bootstrap does not
allocate; owned stacks created afterward use the shared heap. The board must enable the FPU in
`SystemInit` and run the HAL 1 ms SysTick before startup.
The existing SysTick handler forwards the tick to the port; the port does
not reprogram the timer period. Set `FIBER_DEFAULT_PREEMPTION_MS` at build
time to change the number of ticks per scheduling slice.

Thread mode uses PSP. The assembly handoff preserves the live main stack
and assigns a separate 8-byte-aligned MSP for exception handlers
(`FIBER_STM32H7_IRQ_STACK_SIZE`, 2 KiB by default). Keep PendSV at the
lowest priority. It saves the callee-saved integer and floating-point
registers; the port selects eager FP stacking for the hardware-saved
registers. Do not change FP stacking or mask state behind the port.

Critical sections and the legacy `DI()` / `EI()` hooks nest and restore the
previous `PRIMASK`. They work from normal maskable interrupt handlers, not
NMI or fault handlers. Blocking fiber operations are for thread mode.
On a port/scheduler failure, inspect `fiber_port_crash_code` in the
debugger.
