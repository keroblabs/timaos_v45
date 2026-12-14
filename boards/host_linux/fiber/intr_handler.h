#ifndef TIMA_HOST_LINUX_INTR_HANDLER_H
#define TIMA_HOST_LINUX_INTR_HANDLER_H

#include "types.h"

#ifdef __cplusplus
extern "C"
{
#endif

    void intr_handler_call_crash(uint32_t cause) __attribute__((noreturn));
    void intr_global_set_enabled(bool_t enabled);
    bool_t intr_global_is_enabled(void);

    void hosted_fiber_dispatch_pending(void);

#ifdef __cplusplus
}
#endif

#endif // TIMA_HOST_LINUX_INTR_HANDLER_H
