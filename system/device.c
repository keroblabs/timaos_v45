#include "device.h"
#include "system.h"

#define DEVICE_PREFIX       "/dev/"
#define DEVICE_NAME_SIZE    128

static bool_t device_parse_index(const char * suffix, uint32_t * index)
{
    uint32_t value = 0;
    if (*suffix == '\0') return FALSE;

    for (; *suffix != '\0'; suffix++)
    {
        if (*suffix < '0' || *suffix > '9') return FALSE;
        uint32_t digit = (uint32_t)(*suffix - '0');
        if (value > (UINT32_MAX - digit) / 10u) return FALSE;
        value = value * 10u + digit;
    }
    *index = value;
    return TRUE;
}

static device_data_t * device_search(const char * name, uint32_t * index)
{
    if (name == NULL || strncmp(name, DEVICE_PREFIX, sizeof(DEVICE_PREFIX) - 1u) != 0)
    {
        return NULL;
    }
    name += sizeof(DEVICE_PREFIX) - 1u;
    size_t name_length = strlen(name);

    for (uint32_t slot = 0;; slot++)
    {
        device_data_t * driver = system_Get_Device_Driver(slot);
        if (driver == NULL) return NULL;
        if (driver->name == NULL || driver->name[0] == '\0') continue;

        size_t length = strlen(driver->name);
        char marker = driver->name[length - 1u];
        if (marker == '*' || marker == '?')
        {
            if (name_length < length || strncmp(name, driver->name, length - 1u) != 0)
            {
                continue;
            }
            const char * suffix = name + length - 1u;
            if (marker == '*')
            {
                if (!device_parse_index(suffix, index)) continue;
                if (driver->validate == NULL || !driver->validate(*index)) continue;
            }
            else
            {
                char parameter[DEVICE_NAME_SIZE];
                size_t suffix_length = name_length - (length - 1u);
                if (driver->get_index == NULL || suffix_length >= sizeof(parameter)) continue;

                memcpy(parameter, suffix, suffix_length + 1u);
                int value = driver->get_index(parameter);
                if (value < 0) continue;
                *index = (uint32_t)value;
            }
            return driver;
        }
        if (strcmp(name, driver->name) == 0)
        {
            *index = 0;
            return driver;
        }
    }
}

bool_t device_open(const char * name, device_t * dev)
{
    if (dev == NULL) return FALSE;

    *dev = (device_t){0};
    uint32_t index;
    device_data_t * driver = device_search(name, &index);
    if (driver == NULL) return FALSE;
    if (driver->is_open != NULL && !driver->is_open(index)) return FALSE;

    dev->device_index = driver->update_index != NULL ? driver->update_index(index) : index;
    if (driver->init != NULL) driver->init(dev->device_index);
    dev->device_ptr = driver;
    return TRUE;
}

bool_t device_is_open(device_t * dev)
{
    return dev != NULL && dev->device_ptr != NULL && (dev->device_ptr->is_open == NULL || dev->device_ptr->is_open(dev->device_index));
}

void * device_get_api(device_t * dev)
{
    return dev != NULL && dev->device_ptr != NULL ? dev->device_ptr->p_api : NULL;
}

bool_t device_socket_open(device_t * dev, uint8_t * ip_addr, uint16_t port)
{
    if (dev == NULL || ip_addr == NULL) return FALSE;

    char name[40];
    int length =
        snprintf(name, sizeof(name), "/dev/socket?%u.%u.%u.%u:%u", (unsigned)ip_addr[0],
                 (unsigned)ip_addr[1], (unsigned)ip_addr[2], (unsigned)ip_addr[3], (unsigned)port);
    return length >= 0 && (size_t)length < sizeof(name) ? device_open(name, dev) : FALSE;
}

bool_t device_socket_open_url(device_t * dev, char * url_addr, uint16_t port)
{
    if (dev == NULL || url_addr == NULL || url_addr[0] == '\0') return FALSE;

    char name[DEVICE_NAME_SIZE];
    int length = snprintf(name, sizeof(name), "/dev/socket?%s:%u", url_addr, (unsigned)port);
    return length >= 0 && (size_t)length < sizeof(name) ? device_open(name, dev) : FALSE;
}

bool_t device_socket_listen(device_t * dev, uint16_t port)
{
    char name[40];
    int length = snprintf(name, sizeof(name), "/dev/socket?listen:%u", (unsigned)port);
    return length >= 0 && (size_t)length < sizeof(name) ? device_open(name, dev) : FALSE;
}

bool_t device_socket_accept(device_t * dev, device_t * accepted)
{
    if (dev == NULL || dev->device_ptr == NULL) return FALSE;

    uint32_t socket = SOCKET_NOT_READY;
    device_ioctrl(dev, DEVICE_GET_RUNTIME_VALUE + 1u, &socket);
    if (socket >= SOCKET_ACCEPTED) return FALSE;

    if (accepted == NULL)
    {
        device_ioctrl(dev, DEVICE_SET_RUNTIME_VALUE, &socket);
        return FALSE;
    }

    accepted->device_ptr = dev->device_ptr;
    accepted->device_index = socket;

    return TRUE;
}

uint32_t device_ioctrl(device_t * dev, uint32_t param, void * data)
{
    if (dev == NULL || dev->device_ptr == NULL || dev->device_ptr->io_ctrl == NULL) return 0;
    return dev->device_ptr->io_ctrl(dev->device_index, param, data);
}

uint32_t device_is_rx_pending(device_t * dev)
{
    if (dev == NULL || dev->device_ptr == NULL) return 0;

    const device_data_t * driver = dev->device_ptr;
    if (driver->rx_channel == NULL) return 0;
    return driver->rx_channel(dev->device_index, NULL, 0);
}

uint32_t device_is_tx_pending(device_t * dev)
{
    return device_ioctrl(dev, DEVICE_IS_TX_BUSY, NULL);
}

uint32_t device_write_buffer(device_t * dev, uint8_t * data, uint32_t size)
{
    if (dev == NULL || dev->device_ptr == NULL || data == NULL || size == 0) return 0;

    const device_data_t * driver = dev->device_ptr;
    if (driver->tx_channel == NULL) return 0;
    return driver->tx_channel(dev->device_index, data, size);
}

void device_write(device_t * dev, uint8_t data)
{
    device_write_buffer(dev, &data, 1);
}

uint32_t device_read_buffer(device_t * dev, uint8_t * data, uint32_t size)
{
    if (dev == NULL || dev->device_ptr == NULL) return 0;
    if (data == NULL) return size == 0 ? device_is_rx_pending(dev) : 0;
    if (size == 0) return 0;

    const device_data_t * driver = dev->device_ptr;
    if (driver->rx_channel == NULL) return 0;
    return driver->rx_channel(dev->device_index, data, size);
}

uint8_t device_read(device_t * dev)
{
    uint8_t data = 0;
    device_read_buffer(dev, &data, 1);
    return data;
}

void device_close(device_t * dev)
{
    if (dev == NULL || dev->device_ptr == NULL) return;

    const device_data_t * driver = dev->device_ptr;
    if (driver->disable != NULL) driver->disable(dev->device_index);

    dev->device_ptr = NULL;
    dev->device_index = 0;
}
