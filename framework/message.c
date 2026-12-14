#include "message.h"

static uint8_t message_next_index(uint8_t index)
{
    index++;
    return index == MESSAGE_MAX ? 0 : index;
}

void message_init(message_data_t * msg)
{
    if (msg == NULL) return;

    MESSAGE_CRITICAL_START();
    memset(msg, 0, sizeof(*msg));
    MESSAGE_CRITICAL_END();
}

uint16_t message_get(message_data_t * msg)
{
    if (msg == NULL) return Message_NoMessage;

    MESSAGE_CRITICAL_START();
    uint16_t value = Message_NoMessage;
    if (msg->pointer_in != msg->pointer_out)
    {
        value = msg->message_buffer[msg->pointer_out];
        if (value < Message_Exit_Priority)
        {
            msg->pointer_out = message_next_index(msg->pointer_out);
        }
    }
    MESSAGE_CRITICAL_END();
    return value;
}

uint16_t message_read(message_data_t * msg)
{
    if (msg == NULL) return Message_NoMessage;

    MESSAGE_CRITICAL_START();
    uint16_t value = msg->pointer_in == msg->pointer_out ? Message_NoMessage
                                                         : msg->message_buffer[msg->pointer_out];
    MESSAGE_CRITICAL_END();
    return value;
}

void message_remove(message_data_t * msg)
{
    if (msg == NULL) return;

    MESSAGE_CRITICAL_START();
    if (msg->pointer_in != msg->pointer_out)
    {
        msg->pointer_out = message_next_index(msg->pointer_out);
    }
    MESSAGE_CRITICAL_END();
}

void message_post(message_data_t * msg, uint16_t in_data)
{
    if (msg == NULL || in_data == Message_NoMessage) return;

    MESSAGE_CRITICAL_START();
    msg->message_buffer[msg->pointer_in] = in_data;
    msg->pointer_in = message_next_index(msg->pointer_in);
    if (msg->pointer_in == msg->pointer_out)
    {
        msg->pointer_out = message_next_index(msg->pointer_out);
    }
    MESSAGE_CRITICAL_END();
}
