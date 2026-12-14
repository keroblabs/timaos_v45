#ifndef TIMA_HEAP_H
#define TIMA_HEAP_H

#include "types.h"

typedef void (*heap_handler_t)(uint8_t cause);

enum
{
    HEAP_ERROR_NO_MEMORY,
    HEAP_ERROR_CORRUPTED,
    HEAP_ERROR_INVALID
};

// Error and debug callbacks run under the heap guard. Do not block, yield or use this heap.
void heap_set_error_handler(heap_handler_t handler);
bool_t heap_list_debug(ptr_print_t print);
bool_t heap_check(void);

uint32_t heap_in_use(void);
uint32_t heap_size(void);

// With USE_FIBER, heap metadata is protected by the fiber critical section.
void * heap_malloc(uint32_t size);
// Returns FALSE for invalid pointers or heap corruption.
bool_t heap_free(void * memory);

#endif // TIMA_HEAP_H
