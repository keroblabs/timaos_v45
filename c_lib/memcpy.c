#include "tima_libc.h"

#include <errno.h>

void * memcpy_be(void * dst, const void * src, long count)
{
    if (count == 0) return dst;
    if (count < 0 || dst == NULL || src == NULL)
    {
        errno = EINVAL;
        return NULL;
    }

    uint8_t * bytes = memmove(dst, src, (size_t)count);
    size_t last = (size_t)count - 1u;
    for (size_t first = 0; first < last; first++, last--)
    {
        uint8_t byte = bytes[first];
        bytes[first] = bytes[last];
        bytes[last] = byte;
    }
    return dst;
}
