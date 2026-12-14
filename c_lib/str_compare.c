#include "tima_libc.h"

static unsigned char fold_ascii(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c - 'A' + 'a') : c;
}

int strcmp_scs(char * str1, char * str2)
{
    if (str1 == str2) return 0;
    if (str1 == NULL) return -1;
    if (str2 == NULL) return 1;

    for (;;)
    {
        unsigned char first = fold_ascii((unsigned char)*str1++);
        unsigned char second = fold_ascii((unsigned char)*str2++);
        if (first != second || first == '\0') return first - second;
    }
}
