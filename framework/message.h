#ifndef _MESSAGE_H_
#define _MESSAGE_H_

///////////////////////////////////////////////////////////////////////////////////////

#include "types.h"

#if defined(MESSAGE_CRITICAL_START) != defined(MESSAGE_CRITICAL_END)
#error "Define MESSAGE_CRITICAL_START() and MESSAGE_CRITICAL_END() together"
#endif

#ifndef MESSAGE_CRITICAL_START
#ifdef USE_FIBER
#include "fiber.h"
#define MESSAGE_CRITICAL_START() fiber_critical_enter()
#define MESSAGE_CRITICAL_END() fiber_critical_exit()
#else
#define MESSAGE_CRITICAL_START() DI()
#define MESSAGE_CRITICAL_END() EI()
#endif
#endif

///////////////////////////////////////////////////////////////////////////////////////

enum
{
    Message_NoMessage = 0x0000,

    /* add here kernel messages */

    Message_User_Space = 0x2000,
    Message_Redraw_Screen,
    Message_Update_Screen,
    Message_KeyPressed,
    Message_KeyLongPres,
    Message_KeyReleased,
    Message_Encoder,

    Message_GPIO_Update = 0x2100,

    Message_User_Defined = 0x3000,

    Message_Exit_Priority = 0xB000,
    Message_Exit,

    Message_User_Priority = 0xB100,

    Message_MAX = 0xFFFF
};

///////////////////////////////////////////////////////////////////////////////////////

#define MESSAGE_MAX 64

typedef struct
{
    uint8_t pointer_in;
    uint8_t pointer_out;
    uint16_t message_buffer[MESSAGE_MAX];

} message_data_t;

///////////////////////////////////////////////////////////////////////////////////////

// Initialize before sharing the queue. Posting to a full queue drops the oldest entry.
void message_init(message_data_t * msg);
// Get consumes ordinary entries. Priority entries stay at the head until removed.
uint16_t message_get(message_data_t * msg);
uint16_t message_read(message_data_t * msg);
void message_remove(message_data_t * msg);
void message_post(message_data_t * msg, uint16_t in_data);

///////////////////////////////////////////////////////////////////////////////////////

#endif // _MESSAGE_H_
