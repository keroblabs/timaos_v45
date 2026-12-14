#include "system.h"
#include "std_driver.h"
#include "stm32f4xx.h"
#include "stm32f4xx_conf.h"

#include <stddef.h>

static int intr_cnt = 0;

#define SYSTEM_HEAP_SIZE 		32768

static _Alignas(max_align_t) uint8_t heap_storage[SYSTEM_HEAP_SIZE];

static size_t memory_size(void)
{
    return sizeof(heap_storage);
}

static void * memory_get(void)
{
    return heap_storage;
}

static memory_driver_t memory_api = {.size = memory_size, .get = memory_get};
static const device_data_t memory_device = {
    .name = "memory0",
    .p_api = &memory_api,
    .api_type = DEVICE_API_MEMORY,
};
DECLARE_DEVICE_SECTION(memory_device);


//#define EEPROM_SECTION 		    	__attribute__ ((section(".eeprom_section")))

//EEPROM_SECTION const uint8_t eeprom_buffer_page0[256];
//EEPROM_SECTION const uint8_t eeprom_buffer_page1[256];

void _cpu_pio_init( void )
{
	/*
	RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);

	GPIO_InitStructure.GPIO_Pin = GPIO_Pin_5;
	GPIO_InitStructure.GPIO_Mode = GPIO_Mode_OUT;
	GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
	GPIO_InitStructure.GPIO_PuPd = GPIO_PuPd_NOPULL;
	GPIO_InitStructure.GPIO_Speed = GPIO_High_Speed;
	GPIO_Init(GPIOA, &GPIO_InitStructure);

	GPIO_ResetBits( GPIOA, GPIO_Pin_5 );
	*/
}

void _cpu_pio( bool_t state )
{
	//if( !state ) GPIO_ResetBits( GPIOA, GPIO_Pin_5 );
	//else GPIO_SetBits( GPIOA, GPIO_Pin_5 );
}

void _cpu_disable_irq( void )
{
	if( intr_cnt == 0 ) __disable_irq();
	intr_cnt++;
}

void _cpu_enable_irq( void )
{
	if( intr_cnt == 1 )
	{
		__enable_irq();
		intr_cnt = 0;
	}
	else
	{
		intr_cnt--;
	}
}

void _cpu_critical_init( void )
{
	_cpu_pio_init();
}

void _cpu_normal_init( void )
{
	_cpu_pio(1);
}

DECLARE_INIT_CRITICAL_SECTION( _cpu_critical_init );
DECLARE_INIT_MODULE_SECTION( _cpu_normal_init );

