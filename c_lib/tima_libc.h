#ifndef TIMA_LIBC_H
#define TIMA_LIBC_H

#include "types.h"

#define VSF_PRINTK_BUF_SIZE 2048
#define SINE_TABLE_SIZE 4096

// Legacy scratch buffer; callers that use it directly must serialize access.
extern char vsf_printk_buf[VSF_PRINTK_BUF_SIZE];

typedef struct _tm_
{
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;  // 0 is January.
    int tm_year; // Years since 1900.
    int tm_wday;
    int tm_yday;
    int tm_isdst;
} date_time_t;

// Integer input supports decimal, 0x/h hex, and bare hex with a leading hex letter.
// A lowercase b prefix takes precedence and denotes binary.
// Returns 0 and sets errno on invalid input or overflow; success leaves errno unchanged.
int64_t tima_atoi(const char * str);
int64_t tima_atoi_n(const char * str, uint32_t len);
bool_t tima_is_numeric(const char * str);

// Caller provides space for the larger of the result or minimum field width, plus NUL.
// Integer bases are 2-36. Float conversion truncates and supports 0-9 fractional digits
// and int-range values. Invalid input sets errno and leaves a writable output empty.
void tima_itoa(int value, char * out, int base);
void tima_itoa_padding(int value, char * out, int base, int padding_size, char padding);
void tima_ftoa(float value, char * out, int total_digits, int decimal_digits, char padding);

// Size includes the terminating NUL. Returns the length before truncation,
// excluding NUL, or -1 with errno on error. Supports integer and string formats;
// see README.md for the supported conversions.
int vsnprintk(char * buf, int size, const char * fmt, va_list args);
int sprintk(char * out, size_t size, const char * fmt, ...);

// UTC conversions for Gregorian years 0001-9999, within the platform's time_t range.
// The pointer-returning functions use static storage; serialize access and copy as needed.
// tima_mktime() returns (time_t)-1 and sets errno on failure; clear errno to disambiguate.
date_time_t * tima_localtime(time_t timestamp);
char * tima_asctime(const date_time_t * tm);
char * tima_ctime(time_t timestamp);
time_t tima_mktime(const date_time_t * tm);

// Skip leading delimiters on the first call; preserve empty fields on continuation.
// The token is a span (not necessarily NUL-terminated); the continuation pointer is read-only.
bool_t tima_tokenizer(const char * input, const char ** token, int * size, const char * delimiters,
                      char ** next);
int strcmp_scs(char * str1, char * str2);

// Copy bytes in reverse order. For a zero count, the source need not be valid.
void * memcpy_be(void * dst, const void * src, long count);
bool_t tima_str_to_ip(char * input, uint8_t * output);

// One turn is 4096 angle units; sine and cosine range from -32767 to 32767.
// acos_table() clamps to the half-turn range [0, 2048].
int sin_table(int rad);
int cos_table(int rad);
int acos_table(int val);

#endif // TIMA_LIBC_H
