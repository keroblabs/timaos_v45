#ifndef TIMA_STM32H7_INTR_HANDLER_H
#define TIMA_STM32H7_INTR_HANDLER_H

#include "types.h"

#ifdef __cplusplus
extern "C"
{
#endif

    void intr_handler_call_crash(uint32_t code) __attribute__((noreturn));
    void intr_global_set_enabled(bool_t enabled);

#ifdef __cplusplus
}
#endif

#endif
