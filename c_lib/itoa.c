#include "tima_libc.h"

#include <errno.h>
#include <limits.h>

static char * format_integer(char * out, unsigned magnitude, bool_t negative, unsigned base,
                             size_t width, char padding)
{
    static const char digits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    char reversed[sizeof(magnitude) * CHAR_BIT];
    size_t count = 0;
    do
    {
        reversed[count++] = digits[magnitude % base];
        magnitude /= base;
    } while (magnitude != 0);

    size_t length = count + (negative ? 1u : 0u);
    if (negative && padding == '0')
    {
        *out++ = '-';
        negative = FALSE;
    }
    if (width > length)
    {
        memset(out, padding, width - length);
        out += width - length;
    }
    if (negative) *out++ = '-';
    while (count != 0)
    {
        *out++ = reversed[--count];
    }
    *out = '\0';
    return out;
}

void tima_itoa_padding(int value, char * out, int base, int padding_size, char padding)
{
    if (out == NULL || base < 2 || base > 36)
    {
        if (out != NULL) *out = '\0';
        errno = EINVAL;
        return;
    }

    bool_t negative = value < 0;
    unsigned magnitude = negative ? 0u - (unsigned)value : (unsigned)value;
    size_t width = padding_size > 0 ? (size_t)padding_size : 0u;
    format_integer(out, magnitude, negative, (unsigned)base, width, padding);
}

void tima_itoa(int value, char * out, int base)
{
    tima_itoa_padding(value, out, base, 0, ' ');
}

void tima_ftoa(float value, char * out, int total_digits, int decimal_digits, char padding)
{
    if (out == NULL || decimal_digits < 0 || decimal_digits > 9)
    {
        if (out != NULL) *out = '\0';
        errno = EINVAL;
        return;
    }
    if (!((double)value >= INT_MIN && (double)value <= INT_MAX))
    {
        *out = '\0';
        errno = ERANGE;
        return;
    }

    bool_t negative = value < 0;
    double magnitude = negative ? -(double)value : (double)value;
    unsigned whole = (unsigned)magnitude;
    int fraction_width = decimal_digits != 0 ? decimal_digits + 1 : 0;
    size_t width = total_digits > fraction_width ? (size_t)(total_digits - fraction_width) : 0u;
    out = format_integer(out, whole, negative, 10u, width, padding);

    if (decimal_digits != 0)
    {
        unsigned scale = 1u;
        for (int i = 0; i < decimal_digits; i++)
        {
            scale *= 10u;
        }
        unsigned fraction = (unsigned)((magnitude - whole) * scale);
        *out++ = '.';
        format_integer(out, fraction, FALSE, 10u, (size_t)decimal_digits, '0');
    }
}
