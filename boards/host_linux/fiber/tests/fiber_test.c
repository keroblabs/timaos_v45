#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "debug.h"
#include "fiber.h"
#include "fiber_sync.h"
#include "heap.h"
#include "intr_handler.h"
#include "pipe.h"
#include "system.h"
#include "timer.h"

#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if (!(condition))                                                                          \
        {                                                                                          \
            fprintf(stderr, "fiber test:%d: %s\n", __LINE__, #condition);                          \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static _Alignas(16) uint8_t static_stack[FIBER_DEFAULT_STACK];
static fiber_t * target;
static fiber_mutex_t * mutex;
static fiber_cond_t * condition;
static pipe_data_t pipe;
static uint8_t payload = 42;
static bool_t worker_started;
static bool_t join_started;
static bool_t worker_waiting;
static bool_t worker_done;
static bool_t joined;
static unsigned finished;

static void worker(void * arg)
{
    worker_started = TRUE;
    fiber_critical_enter();
    CHECK(fiber_destroy(fiber_self()) == FIBER_ERR_INVALID);
    fiber_critical_exit();
    CHECK(fiber_mutex_lock(mutex) == FIBER_OK);
    CHECK(arg == &payload);
    CHECK(fiber_mutex_unlock(mutex) == FIBER_OK);

    worker_waiting = TRUE;
    CHECK(fiber_cond_wait(condition) == FIBER_OK);
    uint32_t size;
    CHECK(pipe_get(&pipe, &size) == &payload && size == sizeof(payload));
    worker_done = TRUE;
}

static void join_worker(void * arg)
{
    join_started = TRUE;
    CHECK(fiber_join(arg) == FIBER_OK);
    CHECK(worker_done);
    joined = TRUE;
}

static void finish(void * arg)
{
    (void)arg;
    finished++;
}

static void run_tests(void)
{
    CHECK(fiber_is_main(fiber_self()));
    CHECK(heap_size() != 0);
    mutex = fiber_mutex_create();
    condition = fiber_cond_create();
    CHECK(mutex != NULL && condition != NULL && pipe_init(&pipe, 1));
    CHECK(fiber_mutex_trylock(mutex) == FIBER_OK);
    CHECK(fiber_create_static(worker, NULL, static_stack, FIBER_MIN_STACK - 1u) == NULL);

    target = fiber_create_static(worker, &payload, static_stack, sizeof(static_stack));
    CHECK(target != NULL && fiber_create(join_worker, target, 0) != NULL);

    fiber_critical_enter();
    fiber_critical_enter();
    fiber_yield();
    CHECK(!worker_started && !join_started && !intr_global_is_enabled());
    fiber_critical_exit();
    CHECK(!worker_started && !join_started && !intr_global_is_enabled());
    fiber_critical_exit();
    CHECK(worker_started && join_started && !worker_waiting && !joined && intr_global_is_enabled());

    CHECK(fiber_mutex_unlock(mutex) == FIBER_OK);
    fiber_yield();
    CHECK(worker_waiting && !worker_done);
    CHECK(pipe_send(&pipe, &payload, sizeof(payload), NULL));
    CHECK(fiber_cond_signal(condition) == FIBER_OK);
    fiber_yield();
    fiber_yield();
    CHECK(worker_done && joined && pipe_is_empty(&pipe));
    CHECK(fiber_cond_destroy(condition) == FIBER_OK && fiber_mutex_destroy(mutex) == FIBER_OK);

    for (unsigned i = 0; i <= FIBER_MAX; i++)
    {
        CHECK(fiber_create(finish, NULL, 0) != NULL);
        fiber_yield();
        CHECK(finished == i + 1u);
    }
    fiber_yield(); // Reclaim the last finished stack.

    uint64_t before_us = timer_get_us();
    uint32_t before_ms = timer_get_ms();
    const struct timespec pause = {.tv_nsec = 5000000L};
    CHECK(nanosleep(&pause, NULL) == 0);
    CHECK(timer_get_us() - before_us >= 1000u && timer_get_ms() - before_ms >= 1u);
    CHECK(debug_printk("%s", "Linux fiber tests passed (100%)\n") ==
          (int)sizeof("Linux fiber tests passed (100%)\n") - 1);
    System_PowerDown();
}
DECLARE_APPLICATION_SECTION(run_tests);

int main(void)
{
    fiber_yield(); // Safe before startup.
    CHECK(fiber_create_static(worker, NULL, static_stack, sizeof(static_stack)) == NULL);
    device_t driver;
    CHECK(device_open("/dev/fiber", &driver));
    CHECK(driver.device_ptr->api_type == DEVICE_API_FIBER && device_get_api(&driver) != NULL);
    device_close(&driver);
    CHECK(fiber_main() == NULL && heap_size() == 0);
    system_Startup();
    CHECK(finished == FIBER_MAX + 1u);
    return 0;
}
