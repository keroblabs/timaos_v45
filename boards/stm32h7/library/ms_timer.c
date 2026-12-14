#include "system.h"
#include "stm32h7xx.h"

///////////////////////////////////////////////////////////////////////////
// Millisecond / microsecond timer for the STM32H7 board.
//
// Two hardware resources are used:
//
//   * SysTick (via the HAL 1 kHz tick) -> millisecond counter.
//     The existing SysTick_Handler in boot/Startup/stm32h7xx_it.c already
//     dispatches HAL_SYSTICK_IRQHandler(), which in turn invokes the weak
//     HAL_SYSTICK_Callback() overridden below.  That callback bumps the
//     32-bit s_ms_ticks counter every 1 ms.
//
//   * TIM2 (32-bit general-purpose timer on APB1) -> microsecond counter.
//     TIM2 is programmed as a free-running 32-bit up-counter clocked at
//     1 MHz.  No timer interrupt is enabled -- every read of the us value
//     is just a couple of register loads, so the microsecond path stays
//     lock-free and cheap (which is the whole point of using a separate
//     hardware timer for it).
//
// 64-bit microsecond reads reconstruct the high 32 bits from s_ms_ticks
// (which is bumped by SysTick) and take the low 32 bits from TIM2->CNT.
// Because both counters are zeroed together at init and both track real
// time, ms_ticks * 1000 must stay within a very small drift of the true
// microsecond count, and that correspondence is used to pick the right
// high-half without disabling interrupts or needing a TIM update ISR.
//
// The file talks to the SoC directly through CMSIS register definitions
// (stm32h7xx.h + stm32h750xx.h) to avoid pulling in the full HAL header
// tree and its module-config dependencies.
///////////////////////////////////////////////////////////////////////////

#define MS_TIMER_DRV_INDEX_MS       0
#define MS_TIMER_DRV_INDEX_US       1

// TIM2 is a 32-bit general purpose timer on the APB1 bus.
#define MS_TIMER_TIM_INSTANCE       TIM2

// Target counter rate: 1 tick = 1 microsecond.
#define MS_TIMER_US_HZ              1000000UL

///////////////////////////////////////////////////////////////////////////

// Millisecond counter, incremented by HAL_SYSTICK_Callback() below.
static volatile uint32_t s_ms_ticks = 0;

static bool_t is_init = FALSE;

///////////////////////////////////////////////////////////////////////////

// Returns the clock feeding the timers on APB1 (TIM2/3/4/5/6/7/12/13/14).
//
// SystemCoreClock is the CM7 CPU clock (SYSCLK / D1CPRE).  HCLK is derived
// from it via the HPRE divider, PCLK1 from HCLK via the D2PPRE1 divider.
// The timer clock on APB1 equals PCLK1 when the APB1 prescaler is 1 and
// 2*PCLK1 otherwise (default RCC_CFGR.TIMPRE = 0, unchanged in this port).
//
// D1CorePrescTable is provided by CMSIS in system_stm32h7xx.c and maps the
// 4-bit RCC prescaler encoding to a right-shift amount.
static uint32_t ms_timer_apb1_tim_clk(void)
{
    uint32_t hpre_field   = (RCC->D1CFGR & RCC_D1CFGR_HPRE)     >> RCC_D1CFGR_HPRE_Pos;
    uint32_t d2ppre_field = (RCC->D2CFGR & RCC_D2CFGR_D2PPRE1)  >> RCC_D2CFGR_D2PPRE1_Pos;

    uint32_t hclk  = SystemCoreClock >> (D1CorePrescTable[hpre_field]   & 0x1FU);
    uint32_t pclk1 = hclk            >> (D1CorePrescTable[d2ppre_field] & 0x1FU);

    // D2PPRE1 field: values 0..3 all mean "divide by 1"; 4/5/6/7 mean /2, /4, /8, /16.
    return (d2ppre_field < 4U) ? pclk1 : (pclk1 * 2U);
}

///////////////////////////////////////////////////////////////////////////

void ms_timer_hw_init(void)
{
    if (is_init == TRUE)
    {
        return;
    }

    // Enable TIM2 peripheral clock on APB1 (and read back to synchronise).
    RCC->APB1LENR |= RCC_APB1LENR_TIM2EN;
    (void)RCC->APB1LENR;

    // Prescale the APB1 timer clock down to 1 MHz so CNT ticks in microseconds.
    // If the clock is not an integer multiple of 1 MHz the small residue is
    // acceptable (all STM32H7 clock trees used here are clean MHz values).
    uint32_t tim_clk   = ms_timer_apb1_tim_clk();
    uint32_t prescaler = (tim_clk >= MS_TIMER_US_HZ) ? ((tim_clk / MS_TIMER_US_HZ) - 1U) : 0U;

    // Configure TIM2 as a free-running 32-bit up-counter, no interrupts.
    MS_TIMER_TIM_INSTANCE->CR1  = 0;                    // stop and clear config
    MS_TIMER_TIM_INSTANCE->PSC  = prescaler;
    MS_TIMER_TIM_INSTANCE->ARR  = 0xFFFFFFFFUL;         // full 32-bit period
    MS_TIMER_TIM_INSTANCE->EGR  = TIM_EGR_UG;           // latch PSC/ARR into the shadow regs
    MS_TIMER_TIM_INSTANCE->DIER = 0;                    // no timer interrupts

    // Zero the millisecond counter and TIM2->CNT together, atomically, so
    // the two counters stay phase-aligned for the lock-free us reconstruction.
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    MS_TIMER_TIM_INSTANCE->CNT = 0;
    MS_TIMER_TIM_INSTANCE->SR  = 0;                     // clear the UG-generated UIF
    s_ms_ticks                 = 0;
    MS_TIMER_TIM_INSTANCE->CR1 = TIM_CR1_CEN;           // start counting

    if (primask == 0U)
    {
        __enable_irq();
    }

    is_init = TRUE;
}

// Invoked from SysTick_Handler -> HAL_SYSTICK_IRQHandler() every 1 ms.
// Overrides the __weak default in stm32h7xx_hal_cortex.c.
void HAL_SYSTICK_Callback(void)
{
    s_ms_ticks++;
}

uint64_t ms_timer_get_us(void)
{
    if (is_init == FALSE)
    {
        return 0;
    }

    // Sample s_ms_ticks first, then TIM2->CNT.  The volatile accesses are
    // ordered by the compiler; __DMB() also enforces ordering between the
    // read of s_ms_ticks (Normal memory) and the read of the peripheral
    // register (Device memory) on Cortex-M7.
    uint32_t ms = s_ms_ticks;
    __DMB();
    uint32_t lo = MS_TIMER_TIM_INSTANCE->CNT;

    // Reconstruct the 64-bit microsecond count.  ms * 1000 is the best
    // estimate of the true us value; the actual low 32 bits come from CNT.
    // A signed difference between CNT and the expected low-32 tells us
    // whether we crossed a 2^32-us boundary that ms hadn't caught up to.
    uint64_t us_from_ms = (uint64_t)ms * 1000ULL;
    uint32_t hi         = (uint32_t)(us_from_ms >> 32);
    uint32_t exp_lo     = (uint32_t)us_from_ms;

    // Threshold at 2^30 (~1073 seconds) leaves an enormous margin versus
    // any conceivable read latency or clock drift between the two counters.
    int32_t diff = (int32_t)(lo - exp_lo);
    if (diff < -(int32_t)0x40000000)
    {
        // CNT already wrapped past the 2^32 boundary that ms hasn't yet reflected.
        hi++;
    }
    else if (diff > (int32_t)0x40000000)
    {
        // CNT hasn't reached the boundary ms already predicted.
        hi--;
    }

    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

uint32_t ms_timer_get_ms(void)
{
    if (is_init == FALSE)
    {
        return 0;
    }

    return s_ms_ticks;
}

///////////////////////////////////////////////////////////////////////////

void ms_timer_drv_init(uint32_t index)
{
    (void)index;
    ms_timer_hw_init();
}

uint32_t ms_timer_drv_input(uint32_t index, uint8_t * buffer, uint32_t size)
{
    if (buffer == NULL || !is_init) return 0;

    if (size == sizeof(uint32_t) && (index == MS_TIMER_DRV_INDEX_MS))
    {
        uint32_t milliseconds = ms_timer_get_ms();
        memcpy(buffer, &milliseconds, sizeof(milliseconds));
    }
    else if (size == sizeof(uint64_t) && (index == MS_TIMER_DRV_INDEX_US))
    {
        uint64_t microseconds = ms_timer_get_us();
        memcpy(buffer, &microseconds, sizeof(microseconds));
    }
    else
    {
        return 0;
    }

    return size;
}

static bool_t ms_timer_validate(uint32_t index)
{
    if ((index == MS_TIMER_DRV_INDEX_MS) || (index == MS_TIMER_DRV_INDEX_US)) return TRUE;
    return FALSE;
}

///////////////////////////////////////////////////////////////////////////

static const device_data_t ms_timer_device =
{
    .name = "timer*",
    .init = ms_timer_drv_init,
    .validate = ms_timer_validate,
    .rx_channel = ms_timer_drv_input,
};

DECLARE_DEVICE_SECTION(ms_timer_device);
