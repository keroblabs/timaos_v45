#include "system.h"
#include "debug.h"
#include "heap.h"

#include <assert.h>

static unsigned irq_depth;
static uint32_t now_ms;
static bool_t uart_available;
static bool_t baud_available;
static bool_t already_joined = TRUE;
static unsigned baud_sets;
static const char * uart_input;
static uint32_t uart_remaining;
static uint8_t uart_output[192];
static uint32_t uart_written;
static bool_t tests_ran;

int debug_printk(const char * format, ...)
{
    (void)format;
    return 0;
}

void _cpu_disable_irq(void)
{
    irq_depth++;
}

void _cpu_enable_irq(void)
{
    assert(irq_depth > 0);
    irq_depth--;
}

static bool_t uart_validate(uint32_t index)
{
    return uart_available && index == 5;
}

static uint32_t uart_ioctl(uint32_t index, uint32_t request, void * data)
{
    assert(index == 5 && request == DEVICE_SET_CONFIG_DATA && *(uint32_t *)data == 115200u);
    if (!baud_available) return 0;
    baud_sets++;
    return 1;
}

static uint32_t uart_read(uint32_t index, uint8_t * data, uint32_t size)
{
    assert(index == 5);
    uint32_t pending = uart_remaining;
    if (data != NULL && pending != 0)
    {
        uint32_t count = MIN(size, pending);
        memcpy(data, uart_input, count);
        uart_input += count;
        uart_remaining -= count;
    }
    return pending;
}

static uint32_t uart_write(uint32_t index, uint8_t * data, uint32_t size)
{
    assert(index == 5 && size <= sizeof(uart_output) - uart_written);
    memcpy(uart_output + uart_written, data, size);
    uart_written += size;
    return size;
}

static const device_data_t uart = {
    .name = "tty*",
    .validate = uart_validate,
    .io_ctrl = uart_ioctl,
    .rx_channel = uart_read,
    .tx_channel = uart_write,
};
DECLARE_DEVICE_SECTION(uart);

static bool_t clock_validate(uint32_t index)
{
    return index == 0;
}

static uint32_t clock_read(uint32_t index, uint8_t * data, uint32_t size)
{
    assert(index == 0 && data != NULL && size == sizeof(now_ms));
    memcpy(data, &now_ms, size);
    return size;
}

static const device_data_t clock_device = {
    .name = "timer*",
    .validate = clock_validate,
    .rx_channel = clock_read,
};
DECLARE_DEVICE_SECTION(clock_device);

static void advance(void)
{
    now_ms += 10;
    system_Events();
}

static void feed(const char * input)
{
    assert(uart_remaining == 0);
    uart_input = input;
    uart_remaining = (uint32_t)strlen(input);
    advance();
}

static void expect_write(const char * input, const char * expected)
{
    feed(input);
    assert(uart_written == strlen(expected) && memcmp(uart_output, expected, uart_written) == 0);
    uart_written = 0;
}

static void test_socket_device(void)
{
    uint32_t idle_heap = heap_in_use();
    uint8_t ip[] = {192, 168, 1, 2};
    device_t client;
    assert(!device_open("/dev/socket", &client));
    assert(!device_socket_open(&client, ip, 1200));
    uart_available = TRUE;
    assert(!device_open("/dev/socket?host:65536", &client));
    assert(!device_open("/dev/socket?host:12x", &client));
    assert(!device_open("/dev/socket?:1200", &client));
    assert(baud_sets == 0);
    assert(!device_socket_open(&client, ip, 1200));
    baud_available = TRUE;
    assert(device_socket_open(&client, ip, 1200));
    assert(device_get_api(&client) == NULL);

    device_t other;
    char host[] = "example.invalid";
    assert(device_socket_open_url(&other, host, 65535));
    device_t listener;
    assert(device_socket_listen(&listener, 1201));
    device_t extra;
    assert(!device_socket_listen(&extra, 1202));
    assert(baud_sets == 1);

    expect_write("", "atE0\r\n");
    expect_write("OK\r\n", "at+CWMODE=1\r\n");
    expect_write("OK\r\n", "at+CIPMUX=1\r\n");
    expect_write("OK\r\n", "at+CIFSR\r\n");
    const char * connect = "at+CIPSTART=0,\"TCP\",\"192.168.1.2\",1200\r\n";
    if (already_joined)
    {
        expect_write("+CIFSR:STAIP,\"192.168.1.50\"\r\nOK\r\n", connect);
    }
    else
    {
        expect_write("+CIFSR:STAIP,\"0.0.0.0\"\r\nOK\r\n", "");
        expect_write("WIFI GOT IP\r\n", connect);
    }
    expect_write("0,CONNECT\r\nOK\r\n", "at+CIPSTART=1,\"TCP\",\"example.invalid\",65535\r\n");
    expect_write("1,CONNECT\r\nOK\r\n", "at+CIPSERVER=1,1201\r\n");

    assert(!device_socket_accept(&listener, &extra));
    feed("OK\r\n2,CONNECT\r\n");
    device_t accepted;
    assert(device_socket_accept(&listener, &accepted));
    assert(device_is_open(&accepted));

    feed("+IPD,2,5:abc");
    assert(device_is_rx_pending(&accepted) == 0);
    feed("de\r\n");
    assert(device_is_rx_pending(&accepted) == 5);
    uint8_t bytes[5];
    assert(device_read_buffer(&accepted, bytes, 3) == 3 && device_is_rx_pending(&accepted) == 2);
    assert(device_read_buffer(&accepted, bytes + 3, 2) == 2 && memcmp(bytes, "abcde", 5) == 0);
    advance();

    assert(device_write_buffer(&accepted, bytes, 5) == 5);
    memset(bytes, 0, sizeof(bytes));
    expect_write("", "at+CIPSEND=2,5\r\n");
    expect_write("> ", "abcde");

    feed("SEND OK\r\n3,CONNECT\r\n");
    assert(!device_socket_accept(&listener, NULL));
    expect_write("", "at+CIPCLOSE=3\r\n");
    feed("3,CLOSED\r\n");
    assert(!device_socket_accept(&listener, &extra));

    device_close(&accepted);
    device_close(&listener);
    expect_write("", "at+CIPCLOSE=2\r\n");
    expect_write("2,CLOSED\r\n", "at+CIPSERVER=0\r\n");
    feed("OK\r\n0,CLOSED\r\n");
    assert(!device_is_open(&client));
    device_close(&client);
    device_close(&other);
    expect_write("", "at+CIPCLOSE=1\r\n");
    feed("1,CLOSED\r\n");
    assert(heap_in_use() == idle_heap);

    tests_ran = TRUE;
    System_PowerDown();
}
DECLARE_APPLICATION_SECTION(test_socket_device);

int main(int argc, char ** argv)
{
    (void)argv;
    already_joined = argc == 1;
    system_Startup();
    assert(tests_ran && irq_depth == 0);
    puts("ESP8266 socket tests passed");
    return 0;
}
