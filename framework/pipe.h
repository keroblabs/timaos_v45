#ifndef TIMA_PIPE_H
#define TIMA_PIPE_H

#include "types.h"

#if defined(PIPE_CRITICAL_START) != defined(PIPE_CRITICAL_END)
#error "Define PIPE_CRITICAL_START() and PIPE_CRITICAL_END() together"
#endif

#ifndef PIPE_CRITICAL_START
#ifdef USE_FIBER
#include "fiber.h"
#define PIPE_CRITICAL_START() fiber_critical_enter()
#define PIPE_CRITICAL_END() fiber_critical_exit()
#else
#define PIPE_CRITICAL_START() DI()
#define PIPE_CRITICAL_END() EI()
#endif
#endif

struct pipe_item_t_;

typedef struct
{
    uint8_t max_size;
    struct pipe_item_t_ * item_list;
} pipe_data_t;

// Reserved for a future pipe-specific heap. The platform allocator needs no pipe setup.
void pipe_global_init(void);

// Initialize a new or drained pipe before sharing it. Zero capacity disables the pipe.
bool_t pipe_init(pipe_data_t * pipe, uint8_t max_size);

// Queue a nonempty payload by pointer, without copying or owning it. Keep it valid
// until read or evicted. On overflow, optionally return the oldest payload through
// evicted_buffer (NULL otherwise). On failure the queue is unchanged.
bool_t pipe_send(pipe_data_t * pipe, void * buffer, uint32_t size, void ** evicted_buffer);

// Remove and return the oldest payload, or NULL if empty. size is optional and
// receives the payload length (zero if empty). Drain before reinitializing the pipe.
void * pipe_get(pipe_data_t * pipe, uint32_t * size);

bool_t pipe_is_empty(pipe_data_t * pipe);
bool_t pipe_is_full(pipe_data_t * pipe);

#endif // TIMA_PIPE_H
