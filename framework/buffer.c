#include "buffer.h"

static bool_t buffer_is_valid(const buffer_data_t * buffer_data)
{
    return buffer_data->buffer != NULL && buffer_data->size >= 2 &&
           buffer_data->pointer_in < buffer_data->size &&
           buffer_data->pointer_out < buffer_data->size;
}

static uint32_t buffer_next_index(const buffer_data_t * buffer_data, uint32_t index)
{
    index++;
    return index == buffer_data->size ? 0 : index;
}

void buffer_init(buffer_data_t * buffer_data, uint8_t * buffer_ptr, uint32_t size)
{
    if (buffer_data == NULL) return;

    BUFFER_CRITICAL_START();
    *buffer_data = (buffer_data_t){0};
    if (buffer_ptr != NULL && size >= 2)
    {
        buffer_data->buffer = buffer_ptr;
        buffer_data->size = size;
    }
    BUFFER_CRITICAL_END();
}

static bool_t buffer_read_byte(buffer_data_t * buffer_data, uint8_t * out_data)
{
    if (buffer_data == NULL) return FALSE;

    BUFFER_CRITICAL_START();
    if (!buffer_is_valid(buffer_data) || buffer_data->pointer_in == buffer_data->pointer_out)
    {
        BUFFER_CRITICAL_END();
        return FALSE;
    }

    *out_data = buffer_data->buffer[buffer_data->pointer_out];
    buffer_data->pointer_out = buffer_next_index(buffer_data, buffer_data->pointer_out);
    BUFFER_CRITICAL_END();
    return TRUE;
}

uint8_t buffer_read(buffer_data_t * buffer_data)
{
    uint8_t value = 0;
    buffer_read_byte(buffer_data, &value);
    return value;
}

bool_t buffer_write(buffer_data_t * buffer_data, uint8_t in_data)
{
    if (buffer_data == NULL) return FALSE;

    BUFFER_CRITICAL_START();
    if (!buffer_is_valid(buffer_data))
    {
        BUFFER_CRITICAL_END();
        return FALSE;
    }

    buffer_data->buffer[buffer_data->pointer_in] = in_data;
    buffer_data->pointer_in = buffer_next_index(buffer_data, buffer_data->pointer_in);
    if (buffer_data->pointer_in == buffer_data->pointer_out)
    {
        buffer_data->pointer_out = buffer_next_index(buffer_data, buffer_data->pointer_out);
    }
    BUFFER_CRITICAL_END();
    return TRUE;
}

uint32_t buffer_write_buffer(buffer_data_t * buffer_data, uint8_t * in_data, uint32_t size)
{
    if (buffer_data == NULL || in_data == NULL) return 0;

    uint32_t count = 0;
    while (count < size && buffer_write(buffer_data, in_data[count]))
    {
        count++;
    }
    return count;
}

uint32_t buffer_read_buffer(buffer_data_t * buffer_data, uint8_t * out_data, uint32_t size)
{
    if (buffer_data == NULL || out_data == NULL) return 0;

    uint32_t count = 0;
    while (count < size && buffer_read_byte(buffer_data, &out_data[count]))
    {
        count++;
    }
    return count;
}

bool_t buffer_is_full(buffer_data_t * buffer_data)
{
    if (buffer_data == NULL) return FALSE;

    BUFFER_CRITICAL_START();
    bool_t full =
        buffer_is_valid(buffer_data) &&
        buffer_next_index(buffer_data, buffer_data->pointer_in) == buffer_data->pointer_out;
    BUFFER_CRITICAL_END();
    return full;
}

bool_t buffer_is_empty(buffer_data_t * buffer_data)
{
    if (buffer_data == NULL) return TRUE;

    BUFFER_CRITICAL_START();
    bool_t empty =
        !buffer_is_valid(buffer_data) || buffer_data->pointer_in == buffer_data->pointer_out;
    BUFFER_CRITICAL_END();
    return empty;
}

uint32_t buffer_get_size_in_use(buffer_data_t * buffer_data)
{
    if (buffer_data == NULL) return 0;

    BUFFER_CRITICAL_START();
    uint32_t used = 0;
    if (buffer_is_valid(buffer_data))
    {
        uint32_t in = buffer_data->pointer_in;
        uint32_t out = buffer_data->pointer_out;
        used = in >= out ? in - out : buffer_data->size - out + in;
    }
    BUFFER_CRITICAL_END();
    return used;
}
