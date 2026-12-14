# Adding an independent module

Add a module when it gives an application a useful new capability without
requiring the kernel to know about it. A codec, protocol parser, or signal
processor should remain usable outside TIMA where practical. The integration
should be explicit and optional.

## Split the algorithm from the integration

| Part | Owns | Must not require |
|---|---|---|
| Portable or vendor core | Algorithm, state, buffer requirements, format, validation, and contract with its caller | TIMA paths, startup phases, board registers, global application state, or an assumption that Fiber is linked |
| TIMA adapter or service | Translates calls, connects device handles, manages lifetime, and exposes a bounded processing step or a selected worker | Kernel modifications or an unconditional dependency on unrelated services |
| Board providers | Hardware/host I/O, DMA/interrupt handling, storage regions, clocks, and device registration | A dependency on the application or its codec/parser policy |
| Application | Selects the module and adapter, chooses devices and timing, budgets resources, and handles errors | A need to edit the kernel or vendor sources to change boards |

Use build-level source and target selection for the optional pieces. Keep
hardware mechanisms in the board; use [standard APIs](../kernel/standard-drivers.md)
where suitable or a typed private table outside the kernel. Do not make a
consumer include a board header just to use a documented operation.
Register service callbacks for the phases they need; do not call the
module from `system.c`.

## Worked design: Speex audio codec

This is an integration example, **not** a description of a shipped
Speex port. The codec API, build flags, and licensing must be verified
against the version selected by a real project.

```text
 Capture provider (board or host) -> PCM buffers
                                         |
                               TIMA-side codec adapter
                                         |
                                   Speex core
                                         |
                            encoded frames -> sink or transport
```

### Portable part

- Keep the chosen upstream sources and license notices together. Build
  them as an independent library or an explicit source set. Do not fork
  the algorithm just to replace a device name or start a scheduler.
- Define the adapter's input/output contract: PCM representation, rate,
  frame size, output capacity, ownership, and what happens on malformed
  input or insufficient output space. Choose those from the actual
  codec configuration. Do not assume one frame size fits all modes.
- Measure codec state, configuration lifetime, allocation requirements,
  and buffering. If the chosen version supports supplied allocation
  hooks, bridge them at the adapter boundary. If it requires an allocator
  that the target cannot afford, choose a supported alternative or leave
  the codec out. Do not insert an unannounced heap dependency during
  critical startup.

### TIMA adapter and execution

1. Select the input and output providers in configuration. A project may
   define a private typed PCM capture API; do not add a shared kernel
   audio API until independent drivers and consumers agree on the
   contract and its units.
2. Open and validate those providers after the necessary startup phases.
   Allocate or prepare codec state where permitted. Do not hold an
   interrupt mask while initializing, encoding, decoding, or writing to
   a potentially blocking sink.
3. Have the capture ISR or DMA completion path publish a bounded event
   or buffer reference. A foreground step or a worker invokes the codec.
   Define who owns queued buffers, when they can be reused, and what
   happens when the encoder or sink cannot keep up. Do not block an ISR
   waiting for output capacity.
4. Provide a bounded `process_one_frame`-style operation that can be used
   by a process callback. If a fiber adapter is also useful, select it
   separately and have it call the same operation. The codec core needs
   neither callback registration nor fiber knowledge.
5. On stop, quiesce capture, finish or explicitly discard queued frames,
   release codec and buffer state, and close the providers. If the sink
   is FatFs, finish file operations before unmount or device shutdown.

For example, a project's build can select one codec adapter only when
voice support is requested. These names represent files and a library in
that future project, not a new target in this checkout:

```cmake
if(APP_ENABLE_VOICE)
    target_sources(my_app PRIVATE voice_service.c voice_polling.c)
    target_link_libraries(my_app PRIVATE project_speex)
endif()
```

A fiber-based profile would select its worker adapter in place of
`voice_polling.c`, without adding a fiber conditional to every encode
operation. The absence of the voice feature should remove the vendor
sources, adapter, registration, and exclusive dependencies from the
linked application.

## Other integration examples

- **Packet parser:** Put length, framing, and checksum processing in
  standalone code that consumes a byte span. A TIMA adapter takes bytes
  from a UART or socket channel, retains incomplete input, and schedules
  bounded parse steps. Fuzz or unit-test malformed and partial input
  without opening a device. Device and transport changes do not require
  changes to the framing algorithm.
- **Display renderer:** Let the renderer produce tiles or scan lines into
  caller storage. The board owns the display controller and declares its
  private device API. The adapter handles pixel format, transfer
  completion, buffering, and the decision to use synchronous or
  deferred output. Selecting an application without a display should not
  link that board driver or framebuffer.

## Checklist for every new module

Add a new document under `docs/` **with the module**, and link it from
the [manual index](../README.md) or an existing section that introduces
it. Do not defer the documentation until after the module becomes a
default dependency. Include:

1. **Purpose and boundary:** distinguish portable code, TIMA adapter,
   platform providers, and application policy. For third-party code,
   identify the selected source/version and license.
2. **Build choice:** which sources or target enable it, what is omitted
   when it is off, required and optional dependencies, and a sample
   build/profile. Explain any unavoidable conditional compilation.
3. **Runtime contract:** initialization phase, public headers and device
   paths, arguments and units, readiness and failure behavior, and
   shutdown order.
4. **Resource and execution contract:** static RAM, stack and heap
   requirements, buffer ownership and maximum sizes, supported call
   contexts, contention and overflow behavior, and any timing limits.
5. **How to verify it:** tests for the portable core, integration tests
   against a test provider, and board-level checks that a hosted test
   cannot cover.

Verify that an enabled target works, a disabled target has no unresolved
references or hidden startup registrations, and an alternative execution
profile does not require algorithm changes. If a consumer needs only
an algorithm, it should not need to link device drivers, Fiber, or a
filesystem to use it. See [build composition](composition.md) for the
general feature-selection rules.
