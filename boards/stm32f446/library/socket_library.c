#include "system.h"
#include "debug.h"
#include "heap.h"
#include "pipe.h"
#include "timer.h"

#include <limits.h>

///////////////////////////////////////////////////////////////////////////

#define CONNECT_TIMEOUT					25000

#define SOCKET                  		int

#define ESP8266_TTY						"/dev/tty5"
#define ESP8266_BAUDRATE				115200

#define ESP8266_LISTEN_SOCKET			0x1A
#define ESP8266_NO_SOCKET				0x1B

#define ESP8266_MAX_SOCKETS				5
#define ESP8266_BUFFER_SIZE				1024
#define ESP8266_TEMP_SIZE				32
#define ESP8266_COMMAND_SIZE			160
#define ESP8266_QUEUE_DEPTH				8

#define ESP8266_MODE_NORMAL             ( WIFI_MODE_IDLE | \
								          WIFI_MODE_READY | \
										  WIFI_MODE_CONNECTED | \
										  WIFI_MODE_SENDING_CMD | \
										  WIFI_MODE_GET_IP_RESULT )

///////////////////////////////////////////////////////////////////////////

enum
{
	WIFI_MODE_DISABLED      = 0x00,

	WIFI_MODE_IDLE          = 0x01,
	WIFI_MODE_READY         = 0x02,
	WIFI_MODE_CONNECTED     = 0x04,
	WIFI_MODE_SENDING_CMD   = 0x08,
	WIFI_MODE_GET_IP_RESULT = 0x10,

	WIFI_MODE_SCAN_RESULT   = 0x20,
	WIFI_MODE_INCOMING_DATA = 0x40,
};

enum
{
	WIFI_SOCKET_CLOSED,
	WIFI_SOCKET_CLIENT,
	WIFI_SOCKET_LISTEN,
	WIFI_SOCKET_OPEN,
};

///////////////////////////////////////////////////////////////////////////

typedef struct socket_wifi_t_
{
	pipe_data_t rcvr_pipe;
	uint8_t * read_buffer;
	uint32_t read_size;
	uint32_t read_offset;
	uint32_t rx_pending;
	uint8_t state;

} socket_wifi_t;

typedef struct
{
	uint32_t line_size;
	uint32_t payload_size;
	uint8_t bytes[];
} esp8266_command_t;

///////////////////////////////////////////////////////////////////////////

static device_t uart_drv_s;
static device_t * uart_drv = NULL;

static uint8_t rx_buffer[ESP8266_BUFFER_SIZE+1];
static uint16_t rx_count;

static uint16_t eol_code;
static uint8_t wifi_mode;
static unsigned startup_commands;
static bool_t listening;

static pipe_data_t esp8266_cmd_pipe;
static esp8266_command_t * pending_send;

static timer_data_t esp8266_connect_timer;
static timer_data_t esp8266_delay_timer;

static socket_wifi_t * rx_socket;
static uint8_t * rx_payload;
static uint32_t rx_length;
static uint32_t rx_remaining;
static socket_wifi_t socket_list[ESP8266_MAX_SOCKETS];

static uint8_t ip_connected[4];
static uint8_t wifi_mac_addr[6];

///////////////////////////////////////////////////////////////////////////

static bool_t esp8266_queue_command(const uint8_t * payload, uint32_t size, const char * format, ...)
{
    if (pipe_is_full(&esp8266_cmd_pipe))
    {
        DEBUG_PRINTK("ESP8266: command queue full\n");
        return FALSE;
    }

    char line[ESP8266_COMMAND_SIZE];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line, sizeof(line) - 1u, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof(line) - 1u || size > INT_MAX)
    {
        DEBUG_PRINTK("ESP8266: invalid command size\n");
        return FALSE;
    }
    line[length++] = '\r';
    line[length++] = '\n';

    uint32_t allocation_size = (uint32_t)sizeof(esp8266_command_t) + (uint32_t)length + size;
    esp8266_command_t * command = heap_malloc(allocation_size);
    if (command == NULL)
    {
        DEBUG_PRINTK("ESP8266: command allocation failed\n");
        return FALSE;
    }
    command->line_size = (uint32_t)length;
    command->payload_size = size;
    memcpy(command->bytes, line, (size_t)length);
    if (size != 0) memcpy(command->bytes + length, payload, size);

    if (!pipe_send(&esp8266_cmd_pipe, command, allocation_size, NULL))
    {
        heap_free(command);
        DEBUG_PRINTK("ESP8266: could not queue command\n");
        return FALSE;
    }
    return TRUE;
}

static bool_t esp8266_parse_decimal(const char * text, uint16_t * result)
{
    if (*text == '\0') return FALSE;

    uint32_t value = 0;
    for (; *text != '\0'; text++)
    {
        if (*text < '0' || *text > '9') return FALSE;
        value = value * 10u + (uint32_t)(*text - '0');
        if (value > UINT16_MAX) return FALSE;
    }
    *result = (uint16_t)value;
    return TRUE;
}

static void esp8266_drain_rx(socket_wifi_t * socket)
{
    if (socket->read_buffer != NULL) heap_free(socket->read_buffer);
    socket->read_buffer = NULL;
    socket->rx_pending = 0;
    void * buffer;
    while ((buffer = pipe_get(&socket->rcvr_pipe, NULL)) != NULL) heap_free(buffer);
}

static void esp8266_set_station_ip(const char * text)
{
    uint8_t address[4];
    for (size_t octet = 0; octet < sizeof(address); octet++)
    {
        unsigned value = 0;
        if (*text < '0' || *text > '9') return;
        while (*text >= '0' && *text <= '9')
        {
            value = value * 10u + (unsigned)(*text++ - '0');
            if (value > UINT8_MAX) return;
        }
        char delimiter = octet + 1u == sizeof(address) ? '"' : '.';
        if (*text++ != delimiter) return;
        address[octet] = (uint8_t)value;
    }

    memcpy(ip_connected, address, sizeof(address));
    if (address[0] | address[1] | address[2] | address[3])
    {
        wifi_mode |= WIFI_MODE_CONNECTED;
        timer_expire(&esp8266_connect_timer);
    }
}

static void esp8266_parse_response( void )
{
	static const char station_ip_prefix[] = "+CIFSR:STAIP,\"";
	if( ( rx_buffer[0] >= '0' ) && ( rx_buffer[0] < '0' + ESP8266_MAX_SOCKETS ) && ( rx_buffer[1] == ',' ) )
	{
		socket_wifi_t * socket = &socket_list[rx_buffer[0] - '0'];
		if( !strncmp( (char *)&rx_buffer[2], "CONNECT", 7 ) )
		{
			// connect indication
			if( socket->state == WIFI_SOCKET_CLIENT )
			{
				socket->state = WIFI_SOCKET_OPEN;
			}
			else if( socket->state == WIFI_SOCKET_CLOSED && listening )
			{
				socket->state = WIFI_SOCKET_LISTEN;
			}
		}
		else if( !strncmp( (char *)&rx_buffer[2], "CLOSED", 6 ) )
		{
			// disconnect indication
			socket->state = WIFI_SOCKET_CLOSED;
			esp8266_drain_rx(socket);
		}
	}
	else if( !strncmp( (char *)&rx_buffer[0], "ready", 5 ) )
	{
		// module is ready
		wifi_mode |= WIFI_MODE_READY;
		timer_start( &esp8266_connect_timer, CONNECT_TIMEOUT );
	}
	else if( !strncmp( (char *)&rx_buffer[0], "WIFI CONNECTED", 14 ) )
	{
		// module connected to AP
	}
	else if( !strncmp( (char *)&rx_buffer[0], "WIFI GOT IP", 11 ) )
	{
		// module got IP assigned by AP
		wifi_mode |= WIFI_MODE_CONNECTED;
		timer_expire( &esp8266_connect_timer );
	}
	else if( !strncmp( (char *)&rx_buffer[0], "OK", 2 ) )
	{
		// success response
	}
	else if( !strncmp( (char *)&rx_buffer[0], "ERROR", 5 ) )
	{
		if( pending_send != NULL ) heap_free(pending_send);
		pending_send = NULL;
		DEBUG_PRINTK("ESP8266: command failed\n");
	}
	else if( !strncmp( (char *)&rx_buffer[0], "SEND OK", 7 ) )
	{
		// send ok
	}
	else if( !strncmp( (char *)&rx_buffer[0], "SEND FAIL", 9 ) )
	{
		// send fail
	}
	else if( !strncmp( (const char *)rx_buffer, station_ip_prefix, sizeof(station_ip_prefix) - 1u ) )
	{
		esp8266_set_station_ip((const char *)rx_buffer + sizeof(station_ip_prefix) - 1u);
	}
	else if( !strncmp( (const char *)rx_buffer, "STAIP,\"", 7 ) )
	{
		esp8266_set_station_ip((const char *)rx_buffer + 7);
	}
	else if( !strncmp( (char*)&rx_buffer[0], "STAMAC", 6 ) )
	{
		uint8_t cnt;
		uint8_t index = 0;

		memset( wifi_mac_addr, 0x00, sizeof( wifi_mac_addr ) );

		for( cnt = 0; cnt < 20; cnt++ )
		{
			if( rx_buffer[7+cnt] == ':' ) index++;
			if( rx_buffer[7+cnt] == '\"' ) break;

			wifi_mac_addr[index] = (ip_connected[index]<<8) + (rx_buffer[7+cnt]&0x0F);
			if( (rx_buffer[7+cnt] >= 'a') && (rx_buffer[7+cnt] <= 'f') )
			{
				ip_connected[index] += 10;
			}
		}
	}
}

static void esp8266_process_scan_result( void )
{
	//uint8_t rx_byte;

	//if( wifi_mode != WIFI_MODE_SCAN_RESULT ) return;
}

static bool_t esp8266_start_receive(void)
{
    if (rx_count < 8 || memcmp(rx_buffer, "+IPD,", 5) != 0 || rx_buffer[6] != ',') return FALSE;

    uint16_t size;
    if (!esp8266_parse_decimal((const char *)rx_buffer + 7, &size) || size == 0) return FALSE;
    rx_remaining = rx_length = size;

    unsigned index = (unsigned)(rx_buffer[5] - '0');
    rx_socket = index < ESP8266_MAX_SOCKETS ? &socket_list[index] : NULL;
    if (rx_socket != NULL && rx_socket->state != WIFI_SOCKET_CLOSED && !pipe_is_full(&rx_socket->rcvr_pipe))
    {
        rx_payload = heap_malloc(size);
    }
    if (rx_payload == NULL) DEBUG_PRINTK("ESP8266: dropping RX payload\n");
    wifi_mode |= WIFI_MODE_INCOMING_DATA;
    return TRUE;
}

static void esp8266_process_incoming_data(void)
{
    if (!(wifi_mode & WIFI_MODE_INCOMING_DATA)) return;

    uint8_t discard[ESP8266_TEMP_SIZE];
    while (rx_remaining != 0)
    {
        uint32_t available = device_is_rx_pending(uart_drv);
        if (available == 0) return;

        uint8_t * destination = rx_payload != NULL ? rx_payload + (rx_length - rx_remaining) : discard;
        uint32_t request = MIN(available, rx_remaining);
        if (rx_payload == NULL && request > sizeof(discard)) request = sizeof(discard);
        uint32_t received = device_read_buffer(uart_drv, destination, request);
        if (received == 0) return;
        // The legacy UART reports the pending count even on a short request.
        rx_remaining -= MIN(received, request);
    }
    if (rx_payload != NULL)
    {
        if (pipe_send(&rx_socket->rcvr_pipe, rx_payload, rx_length, NULL))
        {
            rx_socket->rx_pending += rx_length;
        }
        else
        {
            DEBUG_PRINTK("ESP8266: could not queue RX payload\n");
            heap_free(rx_payload);
        }
        rx_payload = NULL;
    }
    wifi_mode &= ~WIFI_MODE_INCOMING_DATA;
}

static void esp8266_process_idle( void )
{
	uint8_t rx_byte;

	if( wifi_mode & ~ESP8266_MODE_NORMAL ) return;

	while( device_is_rx_pending( uart_drv ) )
	{
		rx_byte = device_read( uart_drv );
		eol_code = ( eol_code << 8 ) | rx_byte;

		if( rx_byte == ':' && esp8266_start_receive() )
		{
			rx_buffer[0] = 0;
			rx_count = 0;
			return;
		}
		else if( ( rx_count >= 8 ) && ( rx_count <= 10 ) && ( rx_buffer[0] == '+' ) && ( rx_byte == ':' ) )
		{
			// incoming indication (receive more data)
			if( !strncmp( (char *)&rx_buffer[1], "CWLAP", 5 ) )
			{
				// AP scan result
			}
			else if( !strncmp( (char *)&rx_buffer[1], "CIFSR", 5 ) )
			{
				// get IP result
				wifi_mode |= WIFI_MODE_GET_IP_RESULT;
                rx_buffer[0] = 0;
                rx_count = 0;
			}
		}
		else if( ( rx_byte == ' ' ) && ( eol_code == 0x3e20 ) )
		{
			// ready to send data
			if( pending_send != NULL )
			{
				uint32_t size = pending_send->payload_size;
				if( device_write_buffer(uart_drv, pending_send->bytes + pending_send->line_size, size) != size )
				{
					DEBUG_PRINTK("ESP8266: short UART payload write\n");
				}
				heap_free(pending_send);
				pending_send = NULL;
                
                rx_buffer[0] = 0;
                rx_count = 0;
                
                wifi_mode &= ~WIFI_MODE_SENDING_CMD;
			}
		}
		else if( ( rx_byte == 0x0A ) && ( eol_code == 0x0d0a ) )
		{
			// process response
			esp8266_parse_response();
			rx_buffer[0] = 0;
			rx_count = 0;
            
			wifi_mode &= ~WIFI_MODE_GET_IP_RESULT;
            wifi_mode &= ~WIFI_MODE_SENDING_CMD;
		}
		else if( ( rx_byte >= 0x20 ) && ( rx_byte <= 0x7F ) && ( rx_count < ESP8266_BUFFER_SIZE ) )
		{
			rx_buffer[rx_count++] = rx_byte;
			rx_buffer[rx_count] = 0;
		}
	}

	if( ( startup_commands != 0 || ( wifi_mode & WIFI_MODE_CONNECTED ) ) &&
	   !( wifi_mode & WIFI_MODE_SENDING_CMD ) &&
	    pending_send == NULL && timer_check( &esp8266_delay_timer ) )
	{
	    esp8266_command_t * command = pipe_get(&esp8266_cmd_pipe, NULL);
	    if( command != NULL )
	    {
	        if( startup_commands != 0 ) startup_commands--;
	        timer_reload(&esp8266_delay_timer);
	        if( device_write_buffer(uart_drv, command->bytes, command->line_size) != command->line_size )
	        {
	            DEBUG_PRINTK("ESP8266: short UART command write\n");
	            heap_free(command);
	        }
	        else
	        {
	            wifi_mode |= WIFI_MODE_SENDING_CMD;
	            if( command->payload_size != 0 ) pending_send = command;
	            else heap_free(command);
	        }
	    }
	}

	if( timer_check( &esp8266_connect_timer ) )
	{
		timer_stop( &esp8266_connect_timer );

		if( wifi_mode & WIFI_MODE_CONNECTED )
		{
			// it's connected,
		}
		else if( wifi_mode & WIFI_MODE_READY )
		{
			// it's not connected,
		}
	}
}

static void esp8266_process( void )
{
	if( uart_drv == NULL ) return;

	esp8266_process_idle();
	esp8266_process_scan_result();
	esp8266_process_incoming_data();
}

static void esp8266_global_init( void )
{
	wifi_mode = WIFI_MODE_DISABLED;
	uart_drv = NULL;

	memset( socket_list, 0x00, sizeof( socket_list ) );
}

///////////////////////////////////////////////////////////////////////////

static void esp8266_library_init(void)
{
    if (uart_drv != NULL) return;
    if (!device_open(ESP8266_TTY, &uart_drv_s))
    {
        DEBUG_PRINTK("ESP8266: could not open UART\n");
        return;
    }

    uart_drv = &uart_drv_s;
    uint32_t baud = ESP8266_BAUDRATE;
    if (device_ioctrl(uart_drv, DEVICE_SET_CONFIG_DATA, &baud) == 0)
    {
        DEBUG_PRINTK("ESP8266: could not configure UART\n");
        device_close(uart_drv);
        uart_drv = NULL;
        return;
    }

    pipe_init(&esp8266_cmd_pipe, ESP8266_QUEUE_DEPTH);
    for (size_t i = 0; i < ESP8266_MAX_SOCKETS; i++)
    {
        pipe_init(&socket_list[i].rcvr_pipe, ESP8266_QUEUE_DEPTH);
    }

    static const char * const setup_commands[] = {"atE0", "at+CWMODE=1", "at+CIPMUX=1", "at+CIFSR"};
    for (size_t i = 0; i < sizeof(setup_commands) / sizeof(setup_commands[0]); i++)
    {
        if (!esp8266_queue_command(NULL, 0, "%s", setup_commands[i]))
        {
            void * command;
            while ((command = pipe_get(&esp8266_cmd_pipe, NULL)) != NULL) heap_free(command);
            device_close(uart_drv);
            uart_drv = NULL;
            return;
        }
    }
    startup_commands = sizeof(setup_commands) / sizeof(setup_commands[0]);

    wifi_mode |= WIFI_MODE_IDLE;
    timer_stop(&esp8266_connect_timer);
    timer_start(&esp8266_delay_timer, 10);
    timer_expire(&esp8266_delay_timer);
}

static socket_wifi_t * esp8266_client(uint32_t socket)
{
    return socket > 0 && socket <= ESP8266_MAX_SOCKETS ? &socket_list[socket - 1u] : NULL;
}

static void esp8266_close_port(uint32_t socket)
{
    if (socket == ESP8266_LISTEN_SOCKET)
    {
        if (listening && esp8266_queue_command(NULL, 0, "at+CIPSERVER=0")) listening = FALSE;
        return;
    }

    socket_wifi_t * client = esp8266_client(socket);
    if (client == NULL || client->state == WIFI_SOCKET_CLOSED) return;
    esp8266_queue_command(NULL, 0, "at+CIPCLOSE=%u", (unsigned)(socket - 1u));
}

static uint32_t esp8266_accept_port( uint32_t socket )
{
    uint8_t cnt;

    if( socket != ESP8266_LISTEN_SOCKET || !listening ) return SOCKET_FAIL_LISTEN;

    for( cnt = 0; cnt < ESP8266_MAX_SOCKETS; cnt++ )
    {
    	if( socket_list[cnt].state == WIFI_SOCKET_LISTEN )
    	{
    		socket_list[cnt].state = WIFI_SOCKET_OPEN;
    		return cnt+1;
    	}
    }

    return SOCKET_NOT_READY;
}

static bool_t esp8266_valid_host(const char * host)
{
    return host != NULL && *host != '\0' &&
           host[strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")] == '\0';
}

static uint32_t esp8266_connect_url(char * host, uint16_t port)
{
    if (uart_drv == NULL || !esp8266_valid_host(host)) return 0;

    for (unsigned index = 0; index < ESP8266_MAX_SOCKETS; index++)
    {
        if (socket_list[index].state == WIFI_SOCKET_CLOSED)
        {
            if (!esp8266_queue_command(NULL, 0, "at+CIPSTART=%u,\"TCP\",\"%s\",%u", index, host, (unsigned)port))
            {
                return 0;
            }
            socket_list[index].state = WIFI_SOCKET_CLIENT;
            return index + 1u;
        }
    }
    return 0;
}

static uint32_t esp8266_listen_port(uint16_t port)
{
    if (uart_drv == NULL || listening ||
        !esp8266_queue_command(NULL, 0, "at+CIPSERVER=1,%u", (unsigned)port))
    {
        return SOCKET_FAIL_LISTEN;
    }
    listening = TRUE;
    return ESP8266_LISTEN_SOCKET;
}

static int esp8266_read_data(uint32_t socket, uint8_t * buffer, uint32_t max_size)
{
    socket_wifi_t * client = esp8266_client(socket);
    if (client == NULL || client->state != WIFI_SOCKET_OPEN) return 0;
    if (buffer == NULL) return (int)client->rx_pending;

    uint32_t copied = 0;
    while (copied < max_size && client->rx_pending != 0)
    {
        if (client->read_buffer == NULL)
        {
            client->read_buffer = pipe_get(&client->rcvr_pipe, &client->read_size);
            client->read_offset = 0;
            if (client->read_buffer == NULL)
            {
                DEBUG_PRINTK("ESP8266: missing RX payload\n");
                break;
            }
        }

        uint32_t length = MIN(max_size - copied, client->read_size - client->read_offset);
        memcpy(buffer + copied, client->read_buffer + client->read_offset, length);
        copied += length;
        client->read_offset += length;
        client->rx_pending -= length;
        if (client->read_offset == client->read_size)
        {
            heap_free(client->read_buffer);
            client->read_buffer = NULL;
        }
    }
    return (int)copied;
}

static int esp8266_write_data(uint32_t socket, uint8_t * buffer, uint32_t size)
{
    socket_wifi_t * client = esp8266_client(socket);
    if (client == NULL || buffer == NULL || size == 0 ||
        (client->state != WIFI_SOCKET_CLIENT && client->state != WIFI_SOCKET_OPEN)) return 0;

    return esp8266_queue_command(buffer, size, "at+CIPSEND=%u,%lu", (unsigned)(socket - 1u),
                                 (unsigned long)size) ? (int)size : 0;
}

///////////////////////////////////////////////////////////////////////////

#if defined TIMA_OS
static int esp8266_open_endpoint(char * parameter)
{
    char * host = parameter + 1;
    char * separator = strchr(host, ':');
    uint16_t port;
    if (separator == NULL || !esp8266_parse_decimal(separator + 1, &port))
    {
        DEBUG_PRINTK("ESP8266: invalid socket port\n");
        return -1;
    }
    *separator = '\0';
    if (!esp8266_valid_host(host))
    {
        DEBUG_PRINTK("ESP8266: invalid socket host\n");
        return -1;
    }

    esp8266_library_init();
    uint32_t socket = strcmp(host, "listen") == 0 ? esp8266_listen_port(port) : esp8266_connect_url(host, port);
    return socket == 0 || socket >= SOCKET_ACCEPTED ? -1 : (int)socket;
}

static uint32_t esp8266_socket_ioctl(uint32_t socket, uint32_t request, void * value)
{
    if (value == NULL) return 0;
    if (request == DEVICE_GET_RUNTIME_VALUE + 1u) *(uint32_t *)value = esp8266_accept_port(socket);
    else if (request == DEVICE_SET_RUNTIME_VALUE && socket == ESP8266_LISTEN_SOCKET)
    {
        esp8266_close_port(*(uint32_t *)value);
    }
    return 0;
}

static bool_t esp8266_socket_is_open(uint32_t socket)
{
    if (socket == ESP8266_LISTEN_SOCKET) return listening;
    socket_wifi_t * client = esp8266_client(socket);
    return client != NULL && client->state != WIFI_SOCKET_CLOSED;
}

static uint32_t esp8266_socket_read(uint32_t socket, uint8_t * buffer, uint32_t size)
{
    return (uint32_t)esp8266_read_data(socket, buffer, size);
}

static uint32_t esp8266_socket_write(uint32_t socket, uint8_t * buffer, uint32_t size)
{
    return (uint32_t)esp8266_write_data(socket, buffer, size);
}

static const device_data_t esp8266_endpoint = {
    .name = "socket?",
    .get_index = esp8266_open_endpoint,
    .disable = esp8266_close_port,
    .io_ctrl = esp8266_socket_ioctl,
    .is_open = esp8266_socket_is_open,
    .rx_channel = esp8266_socket_read,
    .tx_channel = esp8266_socket_write,
};
DECLARE_DEVICE_SECTION(esp8266_endpoint);
#else
static uint32_t esp8266_connect_addr(uint8_t * ip_addr, uint16_t port)
{
    if (ip_addr == NULL) return 0;

    char host[16];
    snprintf(host, sizeof(host), "%u.%u.%u.%u", (unsigned)ip_addr[0], (unsigned)ip_addr[1],
             (unsigned)ip_addr[2], (unsigned)ip_addr[3]);
    return esp8266_connect_url(host, port);
}

static const device_socket_t esp8266_device_socket =
{
    .init = esp8266_library_init,
    .listen = esp8266_listen_port,
    .connect = esp8266_connect_addr,
    .connect_url = esp8266_connect_url,
    .accept = esp8266_accept_port,
    .read = esp8266_read_data,
    .write = esp8266_write_data,
    .close = esp8266_close_port,
};

device_socket_t * socket_driver = ( device_socket_t * )&esp8266_device_socket;
#endif

DECLARE_PROCESS_SECTION(esp8266_process);
DECLARE_INIT_POWERUP_SECTION(esp8266_global_init);

