/*
 * fiber.h - Portable cooperative + preemptive fiber API.
 *
 * Application code only ever includes this header.  See
 * fiber/docs/fiber-architecture.md and
 * fiber/docs/fiber-implementation-plan.md.
 */
#ifndef _fiber_h_
#define _fiber_h_

#include <stddef.h>
#include <stdint.h>

#include "fiber_config.h"
#include "fiber_types.h"

/* Default preemption time passed to fiber_runtime_init().  Applications
 * may override by defining before including this header or via build
 * flag.  Value is in milliseconds (number of 1 ms ticks).            */
#ifndef DEFAULT_PREEMPTION_TIME_MS
#define DEFAULT_PREEMPTION_TIME_MS  FIBER_DEFAULT_PREEMPTION_MS
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fiber fiber_t;
typedef void (*fiber_func_t)(void *arg);

/* Error / status codes (negative = error). */
#define FIBER_OK             0
#define FIBER_ERR_NOMEM     -1
#define FIBER_ERR_IMMORTAL  -2   /* attempt to destroy main */
#define FIBER_ERR_INVALID   -3
#define FIBER_ERR_OVERFLOW  -4   /* stack canary tripped */

/* --------------------------------------------------------------------
 * Lifecycle
 * -------------------------------------------------------------------- */

/* Binds /dev/fiber and creates the main fiber without heap allocation.
 * Returns FALSE if there is no usable driver. On preemptive ports,
 * preemption_ms is the number of 1 ms ticks per slice. */
bool_t    fiber_runtime_init(uint32_t preemption_ms);

/* Dynamically allocate FCB-from-pool + heap stack.  Returns NULL on
 * exhaustion.                                                        */
fiber_t  *fiber_create(fiber_func_t func, void *arg, size_t stack_size);

/* Use a caller-supplied stack of at least FIBER_MIN_STACK bytes,
 * aligned to FIBER_STACK_ALIGNMENT. */
fiber_t  *fiber_create_static(fiber_func_t func, void *arg,
                              void *stack_buf, size_t stack_size);

/* Cooperative yield.  Round-robin: main -> f1 -> f2 -> ... -> main.  */
void      fiber_yield(void);

/* Terminate a fiber. Successful self-termination does not return and
 * is not allowed in a critical section. Main cannot be terminated. */
int       fiber_destroy(fiber_t *target);

/* --------------------------------------------------------------------
 * Critical section - suppress preemptive scheduling
 * -------------------------------------------------------------------- */

/* Mask normal interrupts and defer preemption. On the single-core Cortex-M
 * port, this pair is safe in a normal (maskable) ISR as well as in a fiber.
 * Pair calls in the same context; do not block, yield or use from NMI/faults. */
void      fiber_critical_enter(void);

/* Only the outermost exit restores the interrupt mask saved on entry. */
void      fiber_critical_exit(void);

/* --------------------------------------------------------------------
 * Accessors
 * -------------------------------------------------------------------- */
fiber_t  *fiber_self(void);
fiber_t  *fiber_main(void);
bool_t    fiber_is_main(const fiber_t *f);

#ifdef __cplusplus
}
#endif

#endif /* _fiber_h_ */
