# Fiber Private BSS — Proposal, Architecture Update & Implementation Plan

**Status:** Proposal — awaiting implementation
**Scope:** `firmware_bringup` — extends the fiber runtime with a
per-fiber zero-initialized memory block carved out of the fiber's
existing stack buffer.
**Source of truth (to be updated):** [`fiber.c`](../fiber.c),
[`fiber.h`](../fiber.h), [`fiber_internal.h`](../fiber_internal.h),
[`fiber_config.h`](../fiber_config.h).
**Companion docs:** [fiber-architecture.md](fiber-architecture.md) ·
[fiber-user-reference-guide.md](fiber-user-reference-guide.md) ·
[fiber-implementation-plan.md](fiber-implementation-plan.md) ·
[fiber-synchronization-implementation-plan.md](fiber-synchronization-implementation-plan.md)

---

## 1. Summary

Add a single new concept — **private BSS** — to every non-main fiber: a
zero-initialized memory region of caller-defined size that is owned by,
and reachable only from, the fiber it belongs to. It is carved out of
the **same buffer** used for the fiber's stack (no extra allocation,
no extra heap pressure), exposed through a single accessor
`fiber_private_bss(void)`, and reclaimed automatically together with
the stack when the fiber terminates.

The feature targets the "static globals, but per-fiber" use case —
parser state, scratch buffers, FSM context — without requiring a
second allocator pool or any synchronization.

---

## 2. Motivation

Today an application that needs per-fiber state has three choices,
each unsatisfying:

1. **True global state.** Works when only one instance of the worker
   runs at a time. Breaks the moment two fibers want to run the same
   entry function with independent state.
2. **`arg` plus a caller-supplied struct.** Forces every call site to
   own and lay out a struct; tangles construction order with fiber
   creation; the worker still has to reach back through `arg` for
   every access.
3. **Local variables on the stack.** Lifetime is correct (per-fiber)
   but the memory is consumed by stack frames and disappears across
   blocking calls' frame boundaries; no stable address.

Private BSS gives the worker a **stable, zero-initialized pointer**
that is the same on every invocation, sized at creation, and bound to
the fiber's own lifetime — exactly the ergonomics of a C `static`
or BSS-scope global, but private to the instance.

### Typical use cases

- Per-fiber FSM scratch (current state, retry counters, captured
  fields) without needing a stack frame to outlive a yield.
- Per-fiber DMA / I/O buffers whose addresses must survive across
  blocking calls.
- Two or more fibers running the same parser/handler with isolated
  state.

---

## 3. Goals & Non-Goals

### Goals

1. **One pointer per FCB cost.** No second pool, no second heap.
2. **Single allocation.** Private BSS lives inside the existing stack
   buffer; `fiber_create_static_ex` consumes the caller-supplied
   buffer; `fiber_create_ex` carves one block out of `fiber_heap[]`.
3. **Zero-initialized on creation.** The `_ex` variants memset the
   entire stack buffer (canary excluded) so both the stack working
   area and the private BSS start at `0x00`.
4. **Privacy by API shape.** The accessor takes no parameters and
   always returns the **caller's own** block. No `_of(other)` accessor
   ships in v1 (see §17 for future-work note).
5. **No scheduler / sync interaction.** The pointer is set at create
   time and immutable thereafter; reads need no lock.
6. **Backwards compatible.** Every existing `fiber_create*` call
   continues to behave identically; the feature is opt-in through new
   `_ex` variants.

### Non-Goals

- **Dynamic resize.** The block is sized once at create.
- **Lazy allocation.** No `fiber_local_alloc()`-style API — keeps the
  failure mode at one well-defined point (fiber creation).
- **Main-fiber support.** Main runs on the boot stack and already has
  access to the real BSS; granting it a private BSS adds complexity
  for no benefit. `fiber_private_bss()` from main returns `NULL`.
- **Cross-fiber access.** Cannot ask for another fiber's block in v1.
- **Stack-overflow protection for private BSS.** The block sits inside
  the stack buffer; the caller is responsible for sizing the buffer
  large enough to hold (BSS + stack working set). The canary still
  detects stack underflow into the canary word (see §5).

---

## 4. Public API

A single new accessor plus two new `_ex` create variants. Nothing
else in `fiber.h` changes.

```c
/* --------------------------------------------------------------------
 * Lifecycle - extended variants with private BSS
 * -------------------------------------------------------------------- */

/* Heap-backed variant of fiber_create() that additionally reserves
 * `private_bss_size` bytes of zero-initialized memory inside the
 * fiber's stack buffer.  The full buffer is zeroed before the canary
 * is written.  Pass private_bss_size = 0 to opt out (equivalent to
 * fiber_create() except for the memset). */
fiber_t  *fiber_create_ex(fiber_func_t func, void *arg,
                          size_t stack_size,
                          size_t private_bss_size);

/* Static-buffer variant.  `stack_buf`/`stack_size` describe the whole
 * buffer; `private_bss_size` bytes are carved off the high end of
 * that same buffer for the BSS region.  The full buffer is zeroed
 * before the canary is written. */
fiber_t  *fiber_create_static_ex(fiber_func_t func, void *arg,
                                 void *stack_buf, size_t stack_size,
                                 size_t private_bss_size);

/* --------------------------------------------------------------------
 * Private-BSS accessor - takes no parameters by design
 * -------------------------------------------------------------------- */

/* Returns the calling fiber's private-BSS base pointer, or NULL when
 * the fiber was created without one (or the caller is main).  The
 * pointer is stable for the fiber's lifetime; the memory is zero-
 * initialized at creation. */
void     *fiber_private_bss(void);
```

### Why an accessor and not a field on `fiber_t`?

`fiber_t` is opaque to application code — its definition lives in
`fiber_internal.h` and is not in the public surface. An accessor keeps
the encapsulation invariant.

### Why no `fiber_private_bss_size()`?

The fiber's own author knows the size — it was passed to the create
call. Exposing it from the runtime is unnecessary and would weaken
the "by design, you only know what's yours" guarantee. Can be added
later if a generic helper actually needs it (see §17).

---

## 5. Memory Layout

The private BSS lives at the **high address end** of the stack buffer,
immediately below the initial stack pointer. The stack working area
grows downward from a reduced top, just as before, but stops sooner.

```
high address
 ┌───────────────────────────────┐  ← stack_buf + stack_size (aligned down)
 │                               │
 │  private BSS (caller-sized,   │  ← fiber_private_bss() returns this base
 │   rounded up to port align)   │
 │                               │
 ├───────────────────────────────┤  ← initial SP (also FCB::sp at first dispatch)
 │                               │
 │  stack working area           │     grows ↓ on call frames
 │  (frames push downwards)      │
 │                               │
 │             …                 │
 │                               │
 ├───────────────────────────────┤  ← stack_base + 4
 │  canary word (0xDEADBEEF)     │  ← checked every dispatch
 └───────────────────────────────┘  ← stack_buf (low address)
low address
```

### Rationale for "BSS at the top" (versus "BSS just above the canary")

Two layouts were considered; we choose **BSS at the top** for three
reasons:

| Concern | BSS at top (chosen) | BSS above canary |
|---|---|---|
| Stack-overflow detection | Canary still catches it — the stack grows toward the canary, away from BSS | Stack overflow corrupts BSS **first**, silently; canary trips only on a much deeper overflow |
| Canary semantics | Unchanged (`f->canary == stack_base[0]`) | Canary moves to `stack_base + bss_size` — requires the ABI rule to change |
| Address computation | `bss = aligned(stack_top) − aligned(bss_size)` | `bss = stack_base + 4 (canary)` |

The "at the top" layout preserves the existing canary contract
verbatim and keeps the stack-overflow detection semantically the same
as for fibers without a private BSS.

### Alignment

- The private BSS base is guaranteed aligned to
  `FIBER_PORT_STACK_ALIGN` (16 B on RV32, 8 B on ARMv6-M). This is a
  side-effect of aligning the initial SP down to the port boundary
  after subtracting the BSS region. Application structs of any C
  scalar type can be placed at offset 0 without further padding.
- The reserved BSS region size used internally is
  `aligned_bss_size = round_up(private_bss_size, FIBER_PORT_STACK_ALIGN)`.
  The few padding bytes (0–15) are also zero-initialized.

### Minimum stack guarantee

`fiber_create*_ex` returns `NULL` when
`stack_size − aligned_bss_size < FIBER_MIN_STACK_BYTES` (256 B, same
constant the existing path enforces). Catches the obvious "I asked
for 512 B of BSS in a 1 KiB buffer" footgun at the API boundary.

---

## 6. FCB Extension

`struct fiber` in [`fiber_internal.h`](../fiber_internal.h) gains
one field. The hard ABI rule (`sp` at offset 0) is **not** disturbed.

```c
struct fiber {
    /* ---- HARD ABI: assembly hard-codes sp at offset 0 ---- */
    void           *sp;
    /* ---- end ABI ---- */

    void           *stack_base;
    size_t          stack_size;
    uint32_t       *canary;
    struct fiber   *next;
    struct fiber   *wait_next;
    struct fiber   *joiners_head;
    struct fiber   *joiners_tail;
    fiber_func_t    entry;
    void           *arg;
    uint8_t         state;
    uint8_t         is_main;
    uint8_t         owns_stack;
    uint8_t         pad;
    /* --- new field --- */
    void           *private_bss;   /* NULL when size == 0 */
};
```

- Memory cost: one pointer (4 B on 32-bit) × `FIBER_MAX` (default 8) =
  **32 B** of static FCB pool growth.
- No `owns_private_bss` flag is needed — the block lives inside the
  stack buffer, so its lifetime is governed entirely by `owns_stack`.
- `private_bss` is set during `fiber_create*_ex` and is read-only
  thereafter. No locking required for reads.

---

## 7. Lifecycle Integration

### 7.1 Creation

Existing `fiber_create_common` is generalised to take two extra
parameters (`private_bss_size`, `zero_init`) and absorbs both the
existing and the new code paths:

```text
fiber_create_static(func, arg, buf, size)
    → fiber_create_internal(..., bss=0,   owns=0, zero=FALSE)

fiber_create_static_ex(func, arg, buf, size, bss)
    → fiber_create_internal(..., bss=bss, owns=0, zero=TRUE)

fiber_create(func, arg, size)
    → heap_malloc(...)
    → fiber_create_internal(..., bss=0,   owns=1, zero=FALSE)

fiber_create_ex(func, arg, size, bss)
    → heap_malloc(...)
    → fiber_create_internal(..., bss=bss, owns=1, zero=TRUE)
```

`fiber_create_internal` performs, in order, under the IRQ lock:

1. Argument validation:
   - `func != NULL`, `stack_buf != NULL`.
   - `stack_buf` aligned to `FIBER_PORT_STACK_ALIGN`.
   - `aligned_bss_size = round_up(private_bss_size, FIBER_PORT_STACK_ALIGN)`.
   - `stack_size − aligned_bss_size ≥ FIBER_MIN_STACK_BYTES` (256 B).
2. `if (zero_init) memset(stack_buf, 0, stack_size);` — covers both
   the stack working area and the BSS region in a single pass.
3. Compute layout:
   - `buf_top = (uintptr_t)stack_buf + stack_size` rounded **down** to
     `FIBER_PORT_STACK_ALIGN`.
   - `bss_base = buf_top − aligned_bss_size`.
   - `sp_top = bss_base` (already aligned).
4. FCB pool allocation (`fcb_alloc_locked`) — unchanged.
5. Field initialisation:
   - `f->stack_base = stack_buf`
   - `f->stack_size = stack_size`
   - `f->canary = (uint32_t *)stack_buf; *f->canary = FIBER_CANARY;`
     (written **after** the memset so it isn't zeroed away)
   - `f->private_bss = (aligned_bss_size > 0) ? (void *)bss_base : NULL`
   - `f->owns_stack = owns_stack`
   - `f->sp = fiber_port_init_stack((void *)sp_top, func, arg)`
6. Ring splice and return — unchanged.

### 7.2 Termination & reclaim

`zombie_reclaim_locked` in [`fiber.c`](../fiber.c) is **unchanged**:

```c
static void zombie_reclaim_locked(struct fiber *z)
{
    if (z->owns_stack && z->stack_base) {
        heap_free(fiber_heap, z->stack_base);
    }
    ring_unlink_locked(z);
    fcb_release_locked(z);
}
```

Because the BSS lives inside the stack buffer, the existing
`heap_free(stack_base)` releases both regions in one call. The
`fcb_release_locked` path NULLs the FCB (including the new
`private_bss` field) via `memset` in `fcb_alloc_locked` when the FCB
is next reused.

### 7.3 Access

```c
void *fiber_private_bss(void)
{
    /* g_current is per-fiber; preemption between read and return is
     * harmless because the calling fiber resumes with the same value
     * it read. */
    struct fiber *cur = g_current;
    return cur ? cur->private_bss : NULL;
}
```

No IRQ lock needed: `private_bss` is immutable for the fiber's
lifetime. The single-word read of `g_current` is atomic on both
supported 32-bit cores.

---

## 8. Concurrency & Safety Invariants

In addition to the existing invariants in
[fiber-architecture.md §9](fiber-architecture.md):

- **§9.8 (new).** `f->private_bss` is set exactly once during
  `fiber_create*_ex`, before `f` becomes reachable through the ring,
  and is never mutated afterwards. Readers therefore need no lock.
- **§9.9 (new).** The private-BSS region lives within `[stack_base,
  stack_base + stack_size)` for the fiber's entire lifetime. A
  stack-overflow that reaches into BSS is silent (no canary in the
  middle of the buffer); the developer must size the buffer
  defensively. The canary still detects overflow past the bottom
  word of the stack.

---

## 9. Configuration

No new tunables in `fiber_config.h` for v1. The feature is always
compiled in; cost is the per-FCB pointer plus the few hundred bytes
of new code in `fiber.c`.

Optional future knob (deferred): `FIBER_PRIVATE_BSS_DEFAULT` — a
default BSS size used when `_ex` callers pass `0`. We see no current
demand; omitted to keep the API explicit.

---

## 10. Error Handling

`fiber_create*_ex` returns `NULL` (matching the existing
`fiber_create*` convention) on:

| Cause | New vs existing |
|---|---|
| `func == NULL` / `stack_buf == NULL` | existing |
| Stack buffer mis-aligned | existing |
| FCB pool exhausted | existing |
| `stack_size − aligned_bss_size < 256` | **new** |
| Heap allocation failure (heap variant only) | existing |

No new `FIBER_ERR_*` codes are introduced. The "BSS too large for the
stack" case is structurally identical to "stack too small" — the
caller sees `NULL` and inspects its inputs.

`fiber_private_bss()` is total: it returns `NULL` from main or from a
fiber that opted out. It never produces an error.

---

## 11. Worked Example

```c
#include "fiber.h"

/* One layout used by two independent worker fibers. */
typedef struct {
    uint32_t   ticks_seen;
    uint8_t    fsm_state;
    char       scratch[64];
} worker_ctx_t;

static void worker_entry(void *arg)
{
    worker_ctx_t *ctx = (worker_ctx_t *)fiber_private_bss();
    /* ctx is zero-initialized; the same pointer on every iteration. */

    for (;;) {
        ctx->ticks_seen++;
        if (ctx->fsm_state == 0) {
            /* … */
            ctx->fsm_state = 1;
        }
        fiber_yield();
    }
}

/* Two static buffers, two fibers, two independent ctx instances. */
static uint8_t worker_a_buf[1024] __attribute__((aligned(16)));
static uint8_t worker_b_buf[1024] __attribute__((aligned(16)));

int main(void)
{
    /* board init … */
    fiber_runtime_init(DEFAULT_PREEMPTION_TIME_MS);

    fiber_create_static_ex(worker_entry, (void *)"A",
                           worker_a_buf, sizeof worker_a_buf,
                           sizeof(worker_ctx_t));
    fiber_create_static_ex(worker_entry, (void *)"B",
                           worker_b_buf, sizeof worker_b_buf,
                           sizeof(worker_ctx_t));

    for (;;) fiber_yield();
}
```

Both fibers share the same `worker_entry` code path but each sees an
independent, zero-initialized `worker_ctx_t` at the address returned
by `fiber_private_bss()`.

---

## 11.1 Hidden gem — private BSS as a private heap

The private-BSS accessor returns a `(base, size)` pair the fiber owns
exclusively. That is exactly the contract
[`heap_init`](../../lib_c/heap.h) takes:

```c
bool_t heap_init(uint8_t *heap_buffer, uint32_t heap_size);
void  *heap_malloc(uint8_t *heap_buffer, uint32_t size, void **p_parent);
void   heap_free  (uint8_t *heap_buffer, void *data);
```

So a fiber that wants a **private heap** — not a private struct —
can simply hand its private-BSS region to `heap_init` and use the
returned arena from that fiber only. No new runtime support, no new
config knob; the feature falls out of the existing `heap.c` and the
private-BSS plumbing for free.

```c
static void worker_with_private_heap(void *arg)
{
    uint8_t *arena = (uint8_t *)fiber_private_bss();

    /* The fiber entry function runs exactly once per fiber lifetime,
     * so initialising the arena here is correct without any guard.
     * (heap_init re-initialises the arena to a single free block,
     * so do NOT call it again from inside the loop.)              */
    heap_init(arena, /* size = */ 512);

    char *line = heap_malloc(arena, 80, NULL);
    /* … work with `line`, never visible to any other fiber …      */
    heap_free(arena, line);
}

static uint8_t worker_buf[1024 + 512] __attribute__((aligned(16)));
fiber_create_static_ex(worker_with_private_heap, NULL,
                       worker_buf, sizeof worker_buf,
                       /* private_bss_size = */ 512);
```

### Why it works

| Requirement of `heap_init` / `heap_malloc` | What private BSS provides |
|---|---|
| Caller-owned backing buffer with stable address | `fiber_private_bss()` returns a stable pointer for the fiber's lifetime |
| Buffer not concurrently mutated | Private BSS is unreachable from any other fiber — no concurrency |
| Buffer aligned to at least the heap header alignment | Private BSS is aligned to `FIBER_PORT_STACK_ALIGN` (16 B RV32, 8 B ARMv6-M), exceeding `heap.c`'s requirements |
| Caller passes the *same* `heap_buffer` to every subsequent `_malloc` / `_free` / `_info` | Fiber always reads it back from `fiber_private_bss()` — the API shape (no params) makes this hard to get wrong |

### Properties

- **Single allocator instance per fiber.** No interaction with the
  firmware's `fiber_heap[]` (which backs `fiber_create()` stacks),
  nor with any application heap. Heap fragmentation in one fiber
  cannot affect any other fiber.
- **Bounded blast radius.** A buggy allocator client corrupts only
  its own arena. Other fibers' state — including their own private
  heaps — is structurally untouched.
- **Cleaned up automatically.** Because the arena lives inside the
  stack buffer, `zombie_reclaim_locked` frees it together with the
  stack when the fiber terminates. No `heap_destroy()` needed
  (there isn't one).
- **No lock cost.** `heap.c` is not thread-safe, but the private heap
  is single-fiber by definition, so the missing lock is exactly the
  right answer.

### Sizing rule

The same caveat as plain private-BSS use (§15, risk #1) applies, with
one addition: the heap's own bookkeeping per allocated block must be
budgeted on top of the user payload. From
[heap.c](../../lib_c/heap.c) the per-block header is ~12 B — round to
16 B for safety. Plan the buffer as:

```text
sizeof(stack working area)
  + worst-case sum of (allocation_payload + 16)
  + FIBER_PORT_STACK_ALIGN  (alignment slack)
```

A stack overflow that reaches into the heap arena will corrupt
heap-block headers; the next `heap_malloc` / `heap_free` may then
walk a corrupted free list. The mid-buffer canary parked in §17 as
future work mitigates this; until then, oversize the stack working
area defensively when a private heap is in use.

### When to prefer the heap shape over a plain struct

- The fiber needs **many short-lived allocations** of varying size
  (e.g. building a frame, parsing IEs into temporary nodes).
- The peak working set is bounded but the *individual* allocations
  are not known at compile time.
- A scratch arena would otherwise be passed into `fsm_heap_*` and
  contend with every other producer.

For state with **known, fixed layout** (the `worker_ctx_t` shape in
§11) the struct form remains the right choice — same memory cost,
zero allocator overhead, no header bytes, no fragmentation.

---

## 12. Architecture Document Deltas

The following sections of
[fiber-architecture.md](fiber-architecture.md) need updates when the
feature ships. They are listed here so the implementation PR can
include them as one atomic change.

| Section | Change |
|---|---|
| §3.1 `fiber.h` listing | Add `fiber_create_ex`, `fiber_create_static_ex`, `fiber_private_bss` to the public API table |
| §5 FCB layout | Add the `private_bss` field to the `struct fiber` listing and update the byte budget |
| §6.4 Termination | Add a sentence: "The private BSS region is reclaimed together with the stack — no separate step." |
| §8 Memory & performance budget | Update the per-FCB size from "≈ 56 B" to "≈ 60 B" and add a line item "Per-fiber private BSS — caller-defined; carved from the stack buffer; no separate pool" |
| §9 Concurrency & safety invariants | Add invariants 9.8 and 9.9 as defined in §8 above |
| §11 Resolved design decisions | Add a new entry: "**Private BSS — IN.** A per-fiber zero-initialized region carved out of the stack buffer. Exposed via `fiber_private_bss()` (no parameters)." |

The companion-doc list at the top of the architecture document gains
a link to this file.

---

## 13. User Reference Guide Deltas

The following additions need to land in
[fiber-user-reference-guide.md](fiber-user-reference-guide.md):

| Section | Change |
|---|---|
| §3 Creating fibers | Add §3.3 "Creating a fiber with a private BSS" demonstrating both `_ex` variants and the layout caveat (BSS is carved from the stack buffer; size the buffer accordingly) |
| §10 What each call returns | Add rows for `fiber_create_ex`, `fiber_create_static_ex`, `fiber_private_bss` |
| §13 Pitfalls | Add a row: "Stack overflow silently corrupts private BSS" → "Size the stack buffer for the worst-case stack frames **plus** the BSS region" |
| §14 Quick API cheat-sheet | Add the three new calls |

The header block at the top of the guide gains a "See also" link to
this file.

---

## 14. Implementation Plan

Land in five short, independently reviewable steps. Each step ends
with a green build on RV32 (the default) and ARMv6-M.

### Phase 0 — Internal scaffolding (no behaviour change)

| # | Task | Files | Done when |
|---|---|---|---|
| 0.1 | Add `void *private_bss;` field to `struct fiber` (after the `pad` byte) | `fiber/fiber_internal.h` | Compiles; per-FCB size grows by one pointer; `fcb_alloc_locked`'s existing `memset` zeroes the new field |
| 0.2 | No public-header changes in this phase | — | Existing tests still pass |

### Phase 1 — Common allocator refactor

| # | Task | Files | Done when |
|---|---|---|---|
| 1.1 | Rename `fiber_create_common` to `fiber_create_internal`; add `size_t private_bss_size` and `bool_t zero_init` parameters | `fiber/fiber.c` | Existing two callers updated to pass `0, FALSE`; behaviour unchanged |
| 1.2 | Compute `aligned_bss_size`; validate `stack_size − aligned_bss_size ≥ 256` | `fiber/fiber.c` | Returns `NULL` on undersized buffer |
| 1.3 | If `zero_init`, `memset(stack_buf, 0, stack_size)` **before** writing the canary | `fiber/fiber.c` | Canary still passes on first dispatch |
| 1.4 | Compute `bss_base = aligned_top − aligned_bss_size`; set `f->private_bss` and pass `bss_base` (cast to `void *`) as the `stack_top` argument to `fiber_port_init_stack` | `fiber/fiber.c` | Stack frames forge correctly at the reduced top |

### Phase 2 — Public API surface

| # | Task | Files | Done when |
|---|---|---|---|
| 2.1 | Add `fiber_create_ex`, `fiber_create_static_ex` prototypes to `fiber.h` (just below the existing `fiber_create_static` declaration) | `fiber/fiber.h` | Builds |
| 2.2 | Implement `fiber_create_ex` and `fiber_create_static_ex` in `fiber.c` as thin wrappers around `fiber_create_internal` | `fiber/fiber.c` | Builds |
| 2.3 | Add `fiber_private_bss` prototype to `fiber.h` (next to the other accessors) | `fiber/fiber.h` | Builds |
| 2.4 | Implement `fiber_private_bss` as `return g_current ? g_current->private_bss : NULL;` | `fiber/fiber.c` | Returns NULL from main, the configured pointer from worker fibers |

### Phase 3 — Documentation update

| # | Task | Files |
|---|---|---|
| 3.1 | Apply the deltas listed in §12 of this document | `fiber/docs/fiber-architecture.md` |
| 3.2 | Apply the deltas listed in §13 of this document | `fiber/docs/fiber-user-reference-guide.md` |
| 3.3 | Cross-link this file from the architecture doc's "Companion docs" header and from the user-guide's "See also" footer | both docs |

### Phase 4 — Demo / smoke test

| # | Task | Files |
|---|---|---|
| 4.1 | Add a two-fiber demo in `source_apps/terminal/` (or a new minimal app) where two fibers share a single `worker_entry` and verify each sees its own `ticks_seen` counter via `fiber_private_bss()` | `source_apps/…` |
| 4.2 | Run on RV32 emulator; confirm independent per-fiber counters in the log | — |
| 4.3 | Cross-build for ARMv6-M; confirm same output | — |

### Phase 5 — Optional follow-up (NOT in v1)

| # | Task |
|---|---|
| 5.1 | Add `fiber_private_bss_size()` if a real client surfaces |
| 5.2 | Add `fiber_private_bss_of(other)` if a supervisor pattern surfaces |
| 5.3 | Add a mid-buffer canary that detects stack overflow into BSS |

---

## 15. Risk Register

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| Stack overflow silently corrupts private BSS | M | M | Document loudly in the user guide (§13 row); plan §5.3 follow-up if it bites |
| Caller forgets that BSS eats stack and passes too-small `stack_size` | M | L | `fiber_create*_ex` returns `NULL` when `stack_size − aligned_bss_size < 256`; pitfall row in user guide |
| Per-FCB pointer breaks struct-size assumptions elsewhere | L | L | The FCB is opaque to application code; only `fiber.c` / `fiber_sync.c` see it. The hard ABI (sp at offset 0) is unchanged |
| `memset(stack_buf, 0, stack_size)` cost grows fiber-creation latency | L | L | One memset of ≤ 2 KiB per fiber creation; runs once per lifetime, not on the hot path. Only the `_ex` paths pay it |
| Developer expects main to have private BSS | L | L | `fiber_private_bss()` returns `NULL` from main; documented |

---

## 16. Acceptance Criteria

The work is "done" when **all** of:

1. `fiber.h` exposes `fiber_create_ex`, `fiber_create_static_ex`, and
   `fiber_private_bss`.
2. The demo from §14.4 prints two independent per-fiber counters on
   RV32 and ARMv6-M.
3. The existing `fiber_create` / `fiber_create_static` callers
   continue to compile and run with no behaviour change.
4. The canary check still trips on stack overflow that reaches the
   bottom word, for both `_ex`-created and legacy fibers.
5. `fiber_private_bss()` returns `NULL` from main and a stable
   non-NULL pointer from any fiber created with `private_bss_size > 0`.
6. Architecture document and user reference guide carry the deltas
   from §12 and §13.

---

## 17. Open Questions / Future Work

- **Size accessor.** Add `fiber_private_bss_size()` if a generic
  helper needs it. v1 deliberately omits it to keep the "you know
  what you asked for" contract clean.
- **Cross-fiber access.** A `fiber_private_bss_of(fiber_t *)` is
  intentionally left out. It would be useful for a supervisor that
  wants to inspect a child's state, but it weakens the privacy
  guarantee and we have no concrete demand yet.
- **Mid-buffer canary.** A second canary at the BSS / stack boundary
  would catch stack overflow before it corrupts the BSS. Cheap to
  add but doubles the per-dispatch canary check; deferred until the
  risk in §15 row 1 materialises.
- **Compile-time disable.** A `FIBER_PRIVATE_BSS_ENABLED=0` knob
  could save the per-FCB pointer (32 B with default `FIBER_MAX`).
  Not worth the `#ifdef` clutter today.
- **Heap-side private BSS pool.** Allocating BSS from a separate
  region (so stack overflow can't corrupt it) was considered and
  rejected — adds a second pool, a second failure mode, and breaks
  the "single allocation" goal.
