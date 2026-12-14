#include "system.h"

#include <errno.h>
#include <unistd.h>

static uint32_t console_output(uint32_t index, uint8_t * data, uint32_t size)
{
    (void)index;
    ssize_t written;
    do
    {
        written = write(STDOUT_FILENO, data, size);
    } while (written < 0 && errno == EINTR);
    if (written < 0)
    {
        perror("host console: write");
        return 0;
    }
    return (uint32_t)written;
}

static bool_t console_validate(uint32_t index)
{
    return index == 3u;
}

static const device_data_t console_device = {
    .name = "tty*",
    .validate = console_validate,
    .tx_channel = console_output,
};
DECLARE_DEVICE_SECTION(console_device);
