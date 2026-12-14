#include "tima_libc.h"

#include <limits.h>

bool_t tima_tokenizer(const char * input, const char ** token, int * size, const char * delimiters,
                      char ** next)
{
    if (token == NULL || size == NULL || delimiters == NULL || next == NULL) return FALSE;

    const char * start = input != NULL ? input + strspn(input, delimiters) : *next;
    if (start == NULL) return FALSE;

    size_t length = strcspn(start, delimiters);
    if (length > INT_MAX) return FALSE;

    *token = start;
    *size = (int)length;
    *next = start[length] == '\0' ? NULL : (char *)(start + length + 1u);
    return TRUE;
}
