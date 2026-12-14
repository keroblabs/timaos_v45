#include "tima_libc.h"

#include <errno.h>
#include <limits.h>

char vsf_printk_buf[VSF_PRINTK_BUF_SIZE];

typedef enum
{
    LENGTH_INT,
    LENGTH_CHAR,
    LENGTH_SHORT,
    LENGTH_LONG,
    LENGTH_LONG_LONG,
    LENGTH_SIZE
} format_length_t;

enum
{
    FLAG_LEFT = 1u << 0,
    FLAG_PLUS = 1u << 1,
    FLAG_SPACE = 1u << 2,
    FLAG_ALTERNATE = 1u << 3,
    FLAG_ZERO = 1u << 4
};

typedef struct
{
    char * buffer;
    size_t limit;
    size_t length;
} format_output_t;

typedef struct
{
    unsigned flags;
    int width;
    int precision;
    format_length_t length;
} format_spec_t;

static void emit(format_output_t * output, const char * text, size_t count, char pad)
{
    if (output->length > INT_MAX || count > (size_t)INT_MAX - output->length)
    {
        output->length = (size_t)INT_MAX + 1u;
        return;
    }

    if (output->length < output->limit && count != 0)
    {
        size_t visible = MIN(output->limit - output->length, count);
        char * dest = output->buffer + output->length;
        if (text != NULL)
        {
            memcpy(dest, text, visible);
        }
        else
        {
            memset(dest, pad, visible);
        }
    }
    output->length += count;
}

static bool_t parse_field(const char ** fmt, int * value)
{
    *value = 0;
    while (**fmt >= '0' && **fmt <= '9')
    {
        int digit = **fmt - '0';
        if (*value > (INT_MAX - digit) / 10) return FALSE;
        *value = *value * 10 + digit;
        (*fmt)++;
    }
    return TRUE;
}

static bool_t parse_spec(const char ** fmt, format_spec_t * spec, va_list * args)
{
    // Positions match the FLAG_* bit indices.
    static const char flag_chars[] = "-+ #0";
    const char * flag;
    while (**fmt != '\0' && (flag = strchr(flag_chars, **fmt)) != NULL)
    {
        spec->flags |= 1u << (unsigned)(flag - flag_chars);
        (*fmt)++;
    }

    if (**fmt == '*')
    {
        (*fmt)++;
        spec->width = va_arg(*args, int);
        if (spec->width == INT_MIN) return FALSE;
        if (spec->width < 0)
        {
            spec->flags |= FLAG_LEFT;
            spec->width = -spec->width;
        }
    }
    else if (!parse_field(fmt, &spec->width))
    {
        return FALSE;
    }

    if (**fmt == '.')
    {
        (*fmt)++;
        if (**fmt == '*')
        {
            (*fmt)++;
            spec->precision = va_arg(*args, int);
        }
        else if (!parse_field(fmt, &spec->precision))
        {
            return FALSE;
        }
    }

    switch (**fmt)
    {
    case 'h':
        (*fmt)++;
        spec->length = LENGTH_SHORT;
        if (**fmt == 'h')
        {
            (*fmt)++;
            spec->length = LENGTH_CHAR;
        }
        break;
    case 'l':
        (*fmt)++;
        spec->length = LENGTH_LONG;
        if (**fmt == 'l')
        {
            (*fmt)++;
            spec->length = LENGTH_LONG_LONG;
        }
        break;
    case 'L':
        (*fmt)++;
        spec->length = LENGTH_LONG_LONG;
        break;
    case 'z':
    case 'Z':
        (*fmt)++;
        spec->length = LENGTH_SIZE;
        break;
    }
    return TRUE;
}

static intmax_t read_signed(va_list * args, format_length_t length)
{
    switch (length)
    {
    case LENGTH_CHAR:
        return (signed char)va_arg(*args, int);
    case LENGTH_SHORT:
        return (short)va_arg(*args, int);
    case LENGTH_LONG:
        return va_arg(*args, long);
    case LENGTH_LONG_LONG:
        return va_arg(*args, long long);
    case LENGTH_SIZE:
        return _Generic((size_t)0,
            unsigned int: va_arg(*args, int),
            unsigned long: va_arg(*args, long),
            unsigned long long: va_arg(*args, long long));
    default:
        return va_arg(*args, int);
    }
}

static uintmax_t read_unsigned(va_list * args, format_length_t length)
{
    switch (length)
    {
    case LENGTH_CHAR:
        return (unsigned char)va_arg(*args, int);
    case LENGTH_SHORT:
        return (unsigned short)va_arg(*args, int);
    case LENGTH_LONG:
        return va_arg(*args, unsigned long);
    case LENGTH_LONG_LONG:
        return va_arg(*args, unsigned long long);
    case LENGTH_SIZE:
        return va_arg(*args, size_t);
    default:
        return va_arg(*args, unsigned int);
    }
}

static void format_text(format_output_t * output, const format_spec_t * spec, const char * text,
                        size_t length)
{
    size_t width = (size_t)spec->width;
    size_t padding = width > length ? width - length : 0u;
    if (!(spec->flags & FLAG_LEFT)) emit(output, NULL, padding, ' ');
    emit(output, text, length, 0);
    if (spec->flags & FLAG_LEFT) emit(output, NULL, padding, ' ');
}

static void format_number(format_output_t * output, const format_spec_t * spec, uintmax_t value,
                          unsigned base, char sign, bool_t uppercase)
{
    const char * digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    char text[(sizeof(value) * CHAR_BIT + 2u) / 3u];
    char * const end = text + sizeof(text);
    char * start = end;
    bool_t nonzero = value != 0;
    if (nonzero || spec->precision != 0)
    {
        do
        {
            *--start = digits[value % base];
            value /= base;
        } while (value != 0);
    }

    char prefix[2];
    size_t prefix_length = 0;
    if (sign != '\0')
    {
        prefix[prefix_length++] = sign;
    }
    else if (nonzero && base == 16u && (spec->flags & FLAG_ALTERNATE))
    {
        prefix[prefix_length++] = '0';
        prefix[prefix_length++] = uppercase ? 'X' : 'x';
    }

    size_t length = (size_t)(end - start);
    size_t precision = spec->precision >= 0 ? (size_t)spec->precision : 0u;
    size_t zeroes = precision > length ? precision - length : 0u;
    if (base == 8u && (spec->flags & FLAG_ALTERNATE) && zeroes == 0 && (nonzero || length == 0))
    {
        zeroes = 1u;
    }
    size_t content = prefix_length + zeroes + length;
    size_t width = (size_t)spec->width;
    size_t padding = width > content ? width - content : 0u;
    bool_t left = (spec->flags & FLAG_LEFT) != 0;
    bool_t zero_pad = !left && spec->precision < 0 && (spec->flags & FLAG_ZERO);
    if (!left && !zero_pad) emit(output, NULL, padding, ' ');
    emit(output, prefix, prefix_length, 0);
    emit(output, NULL, zeroes + (zero_pad ? padding : 0u), '0');
    emit(output, start, length, 0);
    if (left) emit(output, NULL, padding, ' ');
}

static int format_conversion(format_output_t * output, format_spec_t * spec, char type,
                             va_list * args)
{
    switch (type)
    {
    case 'd':
    case 'i':
    {
        intmax_t number = read_signed(args, spec->length);
        uintmax_t value = number < 0 ? (uintmax_t)0 - (uintmax_t)number : (uintmax_t)number;
        char sign = '\0';
        if (number < 0)
            sign = '-';
        else if (spec->flags & FLAG_PLUS)
            sign = '+';
        else if (spec->flags & FLAG_SPACE)
            sign = ' ';
        format_number(output, spec, value, 10u, sign, FALSE);
        return 0;
    }
    case 'o':
    case 'u':
    case 'x':
    case 'X':
    {
        unsigned base = type == 'o' ? 8u : type == 'u' ? 10u : 16u;
        format_number(output, spec, read_unsigned(args, spec->length), base, '\0', type == 'X');
        return 0;
    }
    case 'p':
        if (spec->length != LENGTH_INT) return EINVAL;
        if (spec->width == 0)
        {
            spec->width = (int)(2u * sizeof(void *));
            spec->flags |= FLAG_ZERO;
        }
        format_number(output, spec, (uintptr_t)va_arg(*args, void *), 16u, '\0', FALSE);
        return 0;
    case 's':
    {
        if (spec->length != LENGTH_INT) return EINVAL;
        const char * text = va_arg(*args, const char *);
        if (text == NULL) text = "<NULL>";

        size_t length = 0;
        if (spec->precision < 0)
        {
            length = strlen(text);
        }
        else
        {
            while (length < (size_t)spec->precision && text[length] != '\0')
            {
                length++;
            }
        }
        format_text(output, spec, text, length);
        return 0;
    }
    case 'c':
    {
        if (spec->length != LENGTH_INT) return EINVAL;
        char byte = (char)(unsigned char)va_arg(*args, int);
        format_text(output, spec, &byte, 1u);
        return 0;
    }
    case '%':
        emit(output, "%", 1u, 0);
        return 0;
    case 'n':
        if (spec->length == LENGTH_INT)
        {
            int * count = va_arg(*args, int *);
            if (count == NULL) return EINVAL;
            *count = (int)output->length;
            return 0;
        }
        if (spec->length == LENGTH_LONG)
        {
            long * count = va_arg(*args, long *);
            if (count == NULL) return EINVAL;
            *count = (long)output->length;
            return 0;
        }
        return EINVAL;
    default:
        return EINVAL;
    }
}

static int format_message(char * buf, size_t size, const char * fmt, va_list input)
{
    if (fmt == NULL || (buf == NULL && size != 0))
    {
        if (buf != NULL && size != 0) *buf = '\0';
        errno = EINVAL;
        return -1;
    }

    format_output_t output = {.buffer = buf, .limit = size != 0 ? size - 1u : 0u};
    int error = 0;
    va_list args;
    va_copy(args, input);
    while (*fmt != '\0' && output.length <= INT_MAX)
    {
        size_t literal = strcspn(fmt, "%");
        emit(&output, fmt, literal, 0);
        fmt += literal;
        if (*fmt == '\0' || output.length > INT_MAX) break;

        fmt++;
        format_spec_t spec = {.precision = -1};
        if (!parse_spec(&fmt, &spec, &args))
        {
            error = EOVERFLOW;
            break;
        }
        error = format_conversion(&output, &spec, *fmt, &args);
        if (error != 0) break;
        fmt++;
    }
    va_end(args);

    if (output.length > INT_MAX) error = EOVERFLOW;
    if (size != 0) buf[error == 0 ? MIN(output.limit, output.length) : 0u] = '\0';
    if (error != 0)
    {
        errno = error;
        return -1;
    }
    return (int)output.length;
}

int vsnprintk(char * buf, int size, const char * fmt, va_list args)
{
    if (size < 0)
    {
        errno = EINVAL;
        return -1;
    }
    return format_message(buf, (size_t)size, fmt, args);
}

int sprintk(char * out, size_t size, const char * fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = format_message(out, size, fmt, args);
    va_end(args);
    return length;
}
