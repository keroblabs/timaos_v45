#include "pipe.h"
#include "heap.h"

typedef struct pipe_item_t_
{
    void * buffer;
    uint32_t size;
    struct pipe_item_t_ * p_next;
} pipe_item_t;

static pipe_item_t * pipe_take_head(pipe_data_t * pipe)
{
    pipe_item_t * item = pipe->item_list;
    if (item != NULL)
    {
        pipe->item_list = item->p_next;
    }
    return item;
}

void pipe_global_init(void)
{
}

bool_t pipe_init(pipe_data_t * pipe, uint8_t max_size)
{
    if (pipe == NULL) return FALSE;

    PIPE_CRITICAL_START();
    pipe->max_size = max_size;
    pipe->item_list = NULL;
    PIPE_CRITICAL_END();
    return max_size != 0;
}

bool_t pipe_send(pipe_data_t * pipe, void * buffer, uint32_t size, void ** evicted_buffer)
{
    if (evicted_buffer != NULL) *evicted_buffer = NULL;
    if (pipe == NULL || buffer == NULL || size == 0) return FALSE;

    PIPE_CRITICAL_START();
    if (pipe->max_size == 0)
    {
        PIPE_CRITICAL_END();
        return FALSE;
    }

    pipe_item_t * item = heap_malloc(sizeof(*item));
    if (item == NULL)
    {
        PIPE_CRITICAL_END();
        return FALSE;
    }
    *item = (pipe_item_t){.buffer = buffer, .size = size};

    uint8_t count = 0;
    pipe_item_t ** tail = &pipe->item_list;
    while (*tail != NULL)
    {
        tail = &(*tail)->p_next;
        count++;
    }

    *tail = item;
    if (count == pipe->max_size)
    {
        pipe_item_t * oldest = pipe_take_head(pipe);
        if (evicted_buffer != NULL) *evicted_buffer = oldest->buffer;
        heap_free(oldest);
    }
    PIPE_CRITICAL_END();
    return TRUE;
}

void * pipe_get(pipe_data_t * pipe, uint32_t * size)
{
    if (size != NULL) *size = 0;
    if (pipe == NULL) return NULL;

    PIPE_CRITICAL_START();
    pipe_item_t * item = pipe_take_head(pipe);
    void * buffer = NULL;
    if (item != NULL)
    {
        buffer = item->buffer;
        if (size != NULL) *size = item->size;
        heap_free(item);
    }
    PIPE_CRITICAL_END();
    return buffer;
}

bool_t pipe_is_empty(pipe_data_t * pipe)
{
    if (pipe == NULL) return TRUE;

    PIPE_CRITICAL_START();
    bool_t empty = pipe->item_list == NULL;
    PIPE_CRITICAL_END();
    return empty;
}

bool_t pipe_is_full(pipe_data_t * pipe)
{
    if (pipe == NULL) return TRUE;

    PIPE_CRITICAL_START();
    uint8_t remaining = pipe->max_size;
    const pipe_item_t * item = pipe->item_list;
    while (remaining != 0 && item != NULL)
    {
        remaining--;
        item = item->p_next;
    }
    PIPE_CRITICAL_END();
    return remaining == 0;
}
