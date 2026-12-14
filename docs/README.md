# TIMAOS manual

Start with the [architecture introduction](introduction.md) for a map of the
repository and the responsibilities of each layer.

## Kernel

| Guide | Covers |
|---|---|
| [System and startup](kernel/system.md) | Registration, boot phases, the event loop, shutdown, and kernel dependency rules |
| [Devices from the kernel perspective](kernel/device.md) | Naming, lookup, indices, open handles, channels, and driver APIs |
| [Types and platform configuration](kernel/types.md) | The common portability header, board hooks, and configuration ownership |
| [Standard driver APIs](kernel/standard-drivers.md) | Mass storage, memory, fiber ports, and the extension contract for private APIs |
| [Device driver development](kernel/device-driver-reference.md) | Writing and registering drivers, choosing an initialization phase, and testing them |

## Building around the kernel

| Guide | Covers |
|---|---|
| [Build composition](modules/composition.md) | Source selection, dependency closure, memory budgets, and minimal conditional compilation |
| [Fiber reference](modules/fiber.md) | Creating, synchronizing, and stopping fibers in any layer that opts in |
| [Interface and framework reference](modules/interface-framework.md) | Device-facing services and reusable primitives |
| [FatFs reference](modules/fatfs.md) | Storage registration, mount aliases, file access, and formatting |
| [Independent module integration](modules/integration.md) | Isolation rules and a worked design for adding a Speex codec adapter |

## Applications

The [application development reference](application-development.md) covers
project layout, startup hooks, polling and fiber-based designs, and shutdown.

The manual distinguishes an **architecture rule** (the boundary new work must
follow) from the **current implementation** (including exceptions). Code
snippets are examples unless a source link identifies an existing implementation.
