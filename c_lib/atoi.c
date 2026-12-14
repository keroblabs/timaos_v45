#include "tima_libc.h"

#include <ctype.h>
#include <errno.h>

static unsigned parse_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a') + 10u;
    if (c >= 'A' && c <= 'F') return (unsigned)(c - 'A') + 10u;
    return 16u;
}

static int64_t parse_integer(const char * str, size_t length)
{
    while (length != 0 && isspace((unsigned char)*str))
    {
        str++;
        length--;
    }

    bool_t negative = length != 0 && *str == '-';
    if (length != 0 && (*str == '+' || *str == '-'))
    {
        str++;
        length--;
    }

    unsigned base = 10u;
    if (length >= 2 && str[0] == '0' && (str[1] == 'x' || str[1] == 'X'))
    {
        base = 16u;
        str += 2;
        length -= 2u;
    }
    else if (length != 0 && (*str == 'h' || *str == 'b'))
    {
        base = *str == 'h' ? 16u : 2u;
        str++;
        length--;
    }
    else if (length != 0 && isxdigit((unsigned char)*str) && !isdigit((unsigned char)*str))
    {
        base = 16u;
    }

    const uint64_t limit = (uint64_t)INT64_MAX + (negative ? 1u : 0u);
    uint64_t value = 0;
    const char * first_digit = str;
    while (length != 0)
    {
        unsigned digit = parse_digit((unsigned char)*str);
        if (digit >= base) break;
        if (value > (limit - digit) / base)
        {
            errno = ERANGE;
            return 0;
        }
        value = value * base + digit;
        str++;
        length--;
    }
    if (str == first_digit)
    {
        errno = EINVAL;
        return 0;
    }

    while (length != 0 && isspace((unsigned char)*str))
    {
        str++;
        length--;
    }
    if (length != 0 && *str != '\0')
    {
        errno = EINVAL;
        return 0;
    }

    if (!negative) return (int64_t)value;
    return value == limit ? INT64_MIN : -(int64_t)value;
}

int64_t tima_atoi_n(const char * str, uint32_t len)
{
    if (str == NULL)
    {
        errno = EINVAL;
        return 0;
    }
    return parse_integer(str, len);
}

int64_t tima_atoi(const char * str)
{
    if (str == NULL)
    {
        errno = EINVAL;
        return 0;
    }
    return parse_integer(str, strlen(str));
}

bool_t tima_is_numeric(const char * str)
{
    if (str == NULL || *str == '\0') return FALSE;
    for (; *str != '\0'; str++)
    {
        if (*str < '0' || *str > '9') return FALSE;
    }
    return TRUE;
}
