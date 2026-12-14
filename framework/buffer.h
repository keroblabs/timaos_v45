#ifndef TIMA_BUFFER_H
#define TIMA_BUFFER_H

#include "types.h"

#if defined(BUFFER_CRITICAL_START) != defined(BUFFER_CRITICAL_END)
#error "Define BUFFER_CRITICAL_START() and BUFFER_CRITICAL_END() together"
#endif

#ifndef BUFFER_CRITICAL_START
#ifdef USE_FIBER
#include "fiber.h"
#define BUFFER_CRITICAL_START() fiber_critical_enter()
#define BUFFER_CRITICAL_END() fiber_critical_exit()
#else
#define BUFFER_CRITICAL_START() DI()
#define BUFFER_CRITICAL_END() EI()
#endif
#endif

typedef struct
{
    uint32_t pointer_in;
    uint32_t pointer_out;
    uint32_t size;
    uint8_t * buffer;
} buffer_data_t;

// Caller owns the storage. At least two bytes are required; capacity is size - 1.
// Invalid storage leaves an empty, non-writable buffer.
void buffer_init(buffer_data_t * buffer_data, uint8_t * buffer_ptr, uint32_t size);

// Returns zero when empty or when a zero byte was read. Use the bulk read to distinguish them.
uint8_t buffer_read(buffer_data_t * buffer_data);

// A write to a full buffer replaces its oldest unread byte.
bool_t buffer_write(buffer_data_t * buffer_data, uint8_t in_data);

// Bulk operations return bytes transferred. Other operations may interleave between bytes.
uint32_t buffer_write_buffer(buffer_data_t * buffer_data, uint8_t * in_data, uint32_t size);
uint32_t buffer_read_buffer(buffer_data_t * buffer_data, uint8_t * out_data, uint32_t size);

bool_t buffer_is_full(buffer_data_t * buffer_data);
bool_t buffer_is_empty(buffer_data_t * buffer_data);
uint32_t buffer_get_size_in_use(buffer_data_t * buffer_data);

#endif // TIMA_BUFFER_H
