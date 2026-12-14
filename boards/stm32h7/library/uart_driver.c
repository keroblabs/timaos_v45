#include "system.h"
#include "buffer.h"
#include "stm32h7xx_hal.h"

///////////////////////////////////////////////////////////////////////////

#if defined(ENABLE_UART_1A) && defined(ENABLE_UART_1B)
#error "ENABLE_UART_1A and ENABLE_UART_1B select the same USART1 peripheral"
#endif

#if defined(ENABLE_UART_2A) && defined(ENABLE_UART_2B)
#error "ENABLE_UART_2A and ENABLE_UART_2B select the same USART2 peripheral"
#endif

#if (defined(ENABLE_UART_3A) && defined(ENABLE_UART_3B)) || \
    (defined(ENABLE_UART_3A) && defined(ENABLE_UART_3C)) || \
    (defined(ENABLE_UART_3B) && defined(ENABLE_UART_3C))
#error "Only one of ENABLE_UART_3A, ENABLE_UART_3B, or ENABLE_UART_3C may be selected"
#endif

#if defined(ENABLE_UART_4A) && defined(ENABLE_UART_4B)
#error "ENABLE_UART_4A and ENABLE_UART_4B select the same UART4 peripheral"
#endif

#if defined(ENABLE_UART_1A) || defined(ENABLE_UART_1B) || \
    defined(ENABLE_UART_2A) || defined(ENABLE_UART_2B) || \
    defined(ENABLE_UART_3A) || defined(ENABLE_UART_3B) || defined(ENABLE_UART_3C) || \
    defined(ENABLE_UART_4A) || defined(ENABLE_UART_4B) || \
    defined(ENABLE_UART_5)  || defined(ENABLE_UART_6)

///////////////////////////////////////////////////////////////////////////

#define UART_FIRST_DEVICE_INDEX         10u
#define UART_DEFAULT_BAUD_RATE          115200U

#ifndef STM32H7_UART_BUFFER_SIZE
#define STM32H7_UART_BUFFER_SIZE        256U
#endif

#ifndef STM32H7_UART_IRQ_PRIORITY
#define STM32H7_UART_IRQ_PRIORITY       5U
#endif

#if STM32H7_UART_BUFFER_SIZE < 2
#error "STM32H7_UART_BUFFER_SIZE must be at least 2"
#endif

typedef struct
{
    USART_TypeDef     *instance;
    IRQn_Type          irqn;
    GPIO_TypeDef      *tx_port;
    uint16_t           tx_pin;
    GPIO_TypeDef      *rx_port;
    uint16_t           rx_pin;
    uint8_t            alternate;

    UART_HandleTypeDef handle;
    buffer_data_t      tx_buffer;
    buffer_data_t      rx_buffer;
    uint8_t            tx_storage[STM32H7_UART_BUFFER_SIZE];
    uint8_t            rx_storage[STM32H7_UART_BUFFER_SIZE];
    uint16_t           open_count;
    bool_t             initialized;
} uart_data_t;

///////////////////////////////////////////////////////////////////////////

static uart_data_t uart_data[] =
{
#if defined(ENABLE_UART_1A)
    {
        .instance = USART1, .irqn = USART1_IRQn,
        .tx_port = GPIOA, .tx_pin = GPIO_PIN_9,
        .rx_port = GPIOA, .rx_pin = GPIO_PIN_10,
        .alternate = GPIO_AF7_USART1,
    },
#elif defined(ENABLE_UART_1B)
    {
        .instance = USART1, .irqn = USART1_IRQn,
        .tx_port = GPIOB, .tx_pin = GPIO_PIN_6,
        .rx_port = GPIOB, .rx_pin = GPIO_PIN_7,
        .alternate = GPIO_AF7_USART1,
    },
#endif

#if defined(ENABLE_UART_2A)
    {
        .instance = USART2, .irqn = USART2_IRQn,
        .tx_port = GPIOA, .tx_pin = GPIO_PIN_2,
        .rx_port = GPIOA, .rx_pin = GPIO_PIN_3,
        .alternate = GPIO_AF7_USART2,
    },
#elif defined(ENABLE_UART_2B)
    {
        .instance = USART2, .irqn = USART2_IRQn,
        .tx_port = GPIOD, .tx_pin = GPIO_PIN_5,
        .rx_port = GPIOD, .rx_pin = GPIO_PIN_6,
        .alternate = GPIO_AF7_USART2,
    },
#endif

#if defined(ENABLE_UART_3A)
    {
        .instance = USART3, .irqn = USART3_IRQn,
        .tx_port = GPIOB, .tx_pin = GPIO_PIN_10,
        .rx_port = GPIOB, .rx_pin = GPIO_PIN_11,
        .alternate = GPIO_AF7_USART3,
    },
#elif defined(ENABLE_UART_3B)
    {
        .instance = USART3, .irqn = USART3_IRQn,
        .tx_port = GPIOC, .tx_pin = GPIO_PIN_10,
        .rx_port = GPIOC, .rx_pin = GPIO_PIN_11,
        .alternate = GPIO_AF7_USART3,
    },
#elif defined(ENABLE_UART_3C)
    {
        .instance = USART3, .irqn = USART3_IRQn,
        .tx_port = GPIOD, .tx_pin = GPIO_PIN_8,
        .rx_port = GPIOD, .rx_pin = GPIO_PIN_9,
        .alternate = GPIO_AF7_USART3,
    },
#endif

#if defined(ENABLE_UART_4A)
    {
        .instance = UART4, .irqn = UART4_IRQn,
        .tx_port = GPIOA, .tx_pin = GPIO_PIN_0,
        .rx_port = GPIOA, .rx_pin = GPIO_PIN_1,
        .alternate = GPIO_AF8_UART4,
    },
#elif defined(ENABLE_UART_4B)
    {
        .instance = UART4, .irqn = UART4_IRQn,
        .tx_port = GPIOB, .tx_pin = GPIO_PIN_9,
        .rx_port = GPIOB, .rx_pin = GPIO_PIN_8,
        .alternate = GPIO_AF8_UART4,
    },
#endif

#if defined(ENABLE_UART_5)
    {
        .instance = UART5, .irqn = UART5_IRQn,
        .tx_port = GPIOC, .tx_pin = GPIO_PIN_12,
        .rx_port = GPIOD, .rx_pin = GPIO_PIN_2,
        .alternate = GPIO_AF8_UART5,
    },
#endif

#if defined(ENABLE_UART_6)
    {
        .instance = USART6, .irqn = USART6_IRQn,
        .tx_port = GPIOC, .tx_pin = GPIO_PIN_6,
        .rx_port = GPIOC, .rx_pin = GPIO_PIN_7,
        .alternate = GPIO_AF7_USART6,
    },
#endif
};

#define UART_DEVICE_COUNT       ((uint32_t)(sizeof(uart_data) / sizeof(uart_data[0])))

///////////////////////////////////////////////////////////////////////////

static uart_data_t * uart_get_data(uint32_t index)
{
    uint32_t offset;

    if (index < UART_FIRST_DEVICE_INDEX) return NULL;

    offset = index - UART_FIRST_DEVICE_INDEX;
    if (offset >= UART_DEVICE_COUNT) return NULL;

    return &uart_data[offset];
}

static uart_data_t * uart_get_data_from_instance(USART_TypeDef * instance)
{
    uint32_t counter;

    for (counter = 0; counter < UART_DEVICE_COUNT; counter++)
    {
        if (uart_data[counter].instance == instance) return &uart_data[counter];
    }

    return NULL;
}

///////////////////////////////////////////////////////////////////////////

static void uart_gpio_clock_enable(GPIO_TypeDef * port)
{
    if (port == GPIOA) __HAL_RCC_GPIOA_CLK_ENABLE();
    else if (port == GPIOB) __HAL_RCC_GPIOB_CLK_ENABLE();
    else if (port == GPIOC) __HAL_RCC_GPIOC_CLK_ENABLE();
    else if (port == GPIOD) __HAL_RCC_GPIOD_CLK_ENABLE();
}

static void uart_peripheral_clock_enable(USART_TypeDef * instance)
{
    if (instance == USART1) __HAL_RCC_USART1_CLK_ENABLE();
    else if (instance == USART2) __HAL_RCC_USART2_CLK_ENABLE();
    else if (instance == USART3) __HAL_RCC_USART3_CLK_ENABLE();
    else if (instance == UART4) __HAL_RCC_UART4_CLK_ENABLE();
    else if (instance == UART5) __HAL_RCC_UART5_CLK_ENABLE();
    else if (instance == USART6) __HAL_RCC_USART6_CLK_ENABLE();
}

static void uart_peripheral_clock_disable(USART_TypeDef * instance)
{
    if (instance == USART1) __HAL_RCC_USART1_CLK_DISABLE();
    else if (instance == USART2) __HAL_RCC_USART2_CLK_DISABLE();
    else if (instance == USART3) __HAL_RCC_USART3_CLK_DISABLE();
    else if (instance == UART4) __HAL_RCC_UART4_CLK_DISABLE();
    else if (instance == UART5) __HAL_RCC_UART5_CLK_DISABLE();
    else if (instance == USART6) __HAL_RCC_USART6_CLK_DISABLE();
}

void HAL_UART_MspInit(UART_HandleTypeDef * handle)
{
    GPIO_InitTypeDef gpio = { 0 };
    uart_data_t * data = uart_get_data_from_instance(handle->Instance);

    if (data == NULL) return;

    uart_peripheral_clock_enable(data->instance);
    uart_gpio_clock_enable(data->tx_port);
    uart_gpio_clock_enable(data->rx_port);

    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = data->alternate;

    gpio.Pin = data->tx_pin;
    HAL_GPIO_Init(data->tx_port, &gpio);

    gpio.Pin = data->rx_pin;
    HAL_GPIO_Init(data->rx_port, &gpio);

    HAL_NVIC_SetPriority(data->irqn, STM32H7_UART_IRQ_PRIORITY, 0);
    HAL_NVIC_EnableIRQ(data->irqn);
}

void HAL_UART_MspDeInit(UART_HandleTypeDef * handle)
{
    uart_data_t * data = uart_get_data_from_instance(handle->Instance);

    if (data == NULL) return;

    HAL_NVIC_DisableIRQ(data->irqn);
    HAL_GPIO_DeInit(data->tx_port, data->tx_pin);
    HAL_GPIO_DeInit(data->rx_port, data->rx_pin);
    uart_peripheral_clock_disable(data->instance);
}

///////////////////////////////////////////////////////////////////////////

static bool_t uart_baud_is_supported(uint32_t baud)
{
    switch (baud)
    {
        case 300:
        case 1200:
        case 2400:
        case 4800:
        case 9600:
        case 19200:
        case 38400:
        case 57600:
        case 115200:
            return TRUE;

        default:
            return FALSE;
    }
}

static HAL_StatusTypeDef uart_hal_init(uart_data_t * data, uint32_t baud)
{
    data->handle.Instance = data->instance;
    data->handle.Init.BaudRate = baud;
    data->handle.Init.WordLength = UART_WORDLENGTH_8B;
    data->handle.Init.StopBits = UART_STOPBITS_1;
    data->handle.Init.Parity = UART_PARITY_NONE;
    data->handle.Init.Mode = UART_MODE_TX_RX;
    data->handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    data->handle.Init.OverSampling = UART_OVERSAMPLING_16;
    data->handle.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    data->handle.Init.ClockPrescaler = UART_PRESCALER_DIV1;
    data->handle.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;

    return HAL_UART_Init(&data->handle);
}

///////////////////////////////////////////////////////////////////////////

static void uart_irq_handler(uart_data_t * data)
{
    USART_TypeDef * uart;
    uint32_t status;
    uint8_t byte;

    if ((data == NULL) || (data->initialized == FALSE)) return;

    uart = data->instance;
    status = uart->ISR;

    if ((status & USART_ISR_RXNE_RXFNE) != 0U)
    {
        byte = (uint8_t)uart->RDR;
        if (buffer_is_full(&data->rx_buffer) == FALSE)
        {
            buffer_write(&data->rx_buffer, byte);
        }
    }

    if ((status & (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE | USART_ISR_ORE)) != 0U)
    {
        uart->ICR = USART_ICR_PECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_ORECF;
    }

    if (((status & USART_ISR_TXE_TXFNF) != 0U) &&
        ((uart->CR1 & USART_CR1_TXEIE_TXFNFIE) != 0U))
    {
        if (buffer_is_empty(&data->tx_buffer) == FALSE)
        {
            uart->TDR = buffer_read(&data->tx_buffer);
        }
        else
        {
            CLEAR_BIT(uart->CR1, USART_CR1_TXEIE_TXFNFIE);
        }
    }
}

#if defined(ENABLE_UART_1A) || defined(ENABLE_UART_1B)
void USART1_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(USART1));
}
#endif

#if defined(ENABLE_UART_2A) || defined(ENABLE_UART_2B)
void USART2_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(USART2));
}
#endif

#if defined(ENABLE_UART_3A) || defined(ENABLE_UART_3B) || defined(ENABLE_UART_3C)
void USART3_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(USART3));
}
#endif

#if defined(ENABLE_UART_4A) || defined(ENABLE_UART_4B)
void UART4_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(UART4));
}
#endif

#if defined(ENABLE_UART_5)
void UART5_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(UART5));
}
#endif

#if defined(ENABLE_UART_6)
void USART6_IRQHandler(void)
{
    uart_irq_handler(uart_get_data_from_instance(USART6));
}
#endif

///////////////////////////////////////////////////////////////////////////

static uint32_t uart_drv_output(uint32_t index, uint8_t * text, uint32_t size)
{
    uart_data_t * data = uart_get_data(index);
    uint32_t count = 0;

    if ((data == NULL) || (data->initialized == FALSE) ||
        ((text == NULL) && (size != 0U)))
    {
        return 0;
    }

    while ((count < size) && (buffer_is_full(&data->tx_buffer) == FALSE))
    {
        if (buffer_write(&data->tx_buffer, text[count]) == FALSE) break;
        count++;
    }

    if (count != 0U)
    {
        SET_BIT(data->instance->CR1, USART_CR1_TXEIE_TXFNFIE);
    }

    return count;
}

static uint32_t uart_drv_input(uint32_t index, uint8_t * text, uint32_t size)
{
    uart_data_t * data = uart_get_data(index);

    if ((data == NULL) || (data->initialized == FALSE)) return 0;

    if ((text == NULL) && (size == 0U))
    {
        return buffer_get_size_in_use(&data->rx_buffer);
    }

    if (text == NULL) return 0;

    return buffer_read_buffer(&data->rx_buffer, text, size);
}

static void uart_drv_init(uint32_t index)
{
    uart_data_t * data = uart_get_data(index);

    if (data == NULL) return;

    if (data->open_count != 0U)
    {
        data->open_count++;
        return;
    }

    buffer_init(&data->tx_buffer, data->tx_storage, STM32H7_UART_BUFFER_SIZE);
    buffer_init(&data->rx_buffer, data->rx_storage, STM32H7_UART_BUFFER_SIZE);

    if (uart_hal_init(data, UART_DEFAULT_BAUD_RATE) != HAL_OK)
    {
        HAL_UART_DeInit(&data->handle);
        return;
    }

    data->initialized = TRUE;
    data->open_count = 1U;

    data->instance->ICR = USART_ICR_PECF | USART_ICR_FECF |
                          USART_ICR_NECF | USART_ICR_ORECF;
    SET_BIT(data->instance->CR1, USART_CR1_RXNEIE_RXFNEIE);
}

static void uart_drv_close(uint32_t index)
{
    uart_data_t * data = uart_get_data(index);

    if ((data == NULL) || (data->open_count == 0U)) return;

    data->open_count--;
    if (data->open_count != 0U) return;

    CLEAR_BIT(data->instance->CR1,
              USART_CR1_RXNEIE_RXFNEIE | USART_CR1_TXEIE_TXFNFIE);
    data->initialized = FALSE;
    HAL_UART_DeInit(&data->handle);
    buffer_init(&data->tx_buffer, data->tx_storage, sizeof(data->tx_storage));
    buffer_init(&data->rx_buffer, data->rx_storage, sizeof(data->rx_storage));
}

static uint32_t uart_drv_ioctl(uint32_t index, uint32_t command, void * value)
{
    uart_data_t * data = uart_get_data(index);
    if (data == NULL || !data->initialized) return 0;

    bool_t tx_busy = !buffer_is_empty(&data->tx_buffer) ||
                     (data->instance->ISR & USART_ISR_TC) == 0u;
    if (command == DEVICE_IS_TX_BUSY) return tx_busy;
    if (command != DEVICE_SET_CONFIG_DATA || value == NULL) return 0;

    uint32_t baud = *(const uint32_t *)value;
    if (!uart_baud_is_supported(baud)) return 0;

    uint32_t old_baud = data->handle.Init.BaudRate;
    if (baud == old_baud) return 1;
    if (tx_busy) return 0;

    HAL_NVIC_DisableIRQ(data->irqn);
    HAL_StatusTypeDef result = uart_hal_init(data, baud);
    if (result != HAL_OK && uart_hal_init(data, old_baud) != HAL_OK)
    {
        data->initialized = FALSE;
        HAL_UART_DeInit(&data->handle);
        data->open_count = 0u;
        return 0;
    }
    SET_BIT(data->instance->CR1, USART_CR1_RXNEIE_RXFNEIE);
    HAL_NVIC_EnableIRQ(data->irqn);
    return result == HAL_OK ? 1u : 0u;
}

static bool_t uart_drv_validate(uint32_t index)
{
    return (uart_get_data(index) != NULL) ? TRUE : FALSE;
}

///////////////////////////////////////////////////////////////////////////

static const device_data_t uart_device =
{
    .name = "tty*",
    .init = uart_drv_init,
    .disable = uart_drv_close,
    .validate = uart_drv_validate,
    .io_ctrl = uart_drv_ioctl,
    .rx_channel = uart_drv_input,
    .tx_channel = uart_drv_output,
};

DECLARE_DEVICE_SECTION(uart_device);

#endif
