#include "tima_libc.h"

bool_t tima_str_to_ip(char * input, uint8_t * output)
{
    if (input == NULL || output == NULL) return FALSE;

    uint8_t address[4];
    const char * cursor = input;
    for (size_t i = 0; i < sizeof(address); i++)
    {
        unsigned value = 0;
        unsigned digits = 0;
        while (*cursor >= '0' && *cursor <= '9')
        {
            if (++digits > 3u) return FALSE;
            value = value * 10u + (unsigned)(*cursor++ - '0');
        }
        if (digits == 0 || value > 255u) return FALSE;
        address[i] = (uint8_t)value;

        if (i + 1u < sizeof(address))
        {
            if (*cursor != '.') return FALSE;
            cursor++;
        }
        else if (*cursor != '\0')
        {
            return FALSE;
        }
    }

    memcpy(output, address, sizeof(address));
    return TRUE;
}
