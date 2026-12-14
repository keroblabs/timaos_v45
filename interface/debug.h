#ifndef TIMA_DEBUG_H
#define TIMA_DEBUG_H

#include "types.h"

#define DEBUG_ENABLED
#define TIMA_DEBUG

#ifndef _NO_DEBUG
#undef DEBUG_PRINTK
#define DEBUG_PRINTK debug_printk
#endif

// Console I/O is for task or fiber context, not an ISR or an IRQ-masked section.
// Returns bytes written (up to 2047), zero without a console, or a negative
// result if busy or on error.
int debug_printk(const char * fmt, ...);

// Polls the console. Leaves out unchanged if no byte was read or the console is busy.
bool_t debug_read_input(char * out);

#endif // TIMA_DEBUG_H
