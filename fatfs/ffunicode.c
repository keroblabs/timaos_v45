/*------------------------------------------------------------------------*/
/* ffunicode.c — Minimal Unicode support for FatFs LFN (ASCII/Latin-1 only) */
/* This is a stripped-down version sufficient for filenames containing only  */
/* ASCII characters (0x20–0x7E) and Latin-1 Supplement (0x80–0xFF).         */
/* For full Unicode (CJK, etc.), replace with the official ffunicode.c      */
/* from http://elm-chan.org/fsw/ff/                                          */
/*------------------------------------------------------------------------*/

#include "ff.h"

#if FF_USE_LFN != 0  /* Only compile when LFN is enabled */

/* OEM code (CP437/Latin-1) to Unicode conversion.
 * For ASCII range, OEM == Unicode. For 0x80-0xFF we pass through as Latin-1. */
WCHAR ff_oem2uni(WCHAR oem, WORD cp)
{
    (void)cp;
    /* ASCII and Latin-1 Supplement map 1:1 to Unicode */
    return oem;
}

/* Unicode to OEM code (CP437/Latin-1) conversion.
 * Only handles BMP codepoints within Latin-1 range. */
WCHAR ff_uni2oem(DWORD uni, WORD cp)
{
    (void)cp;
    if (uni < 0x100)
    {
        return (WCHAR)uni;
    }
    return 0;  /* Character not representable in OEM — return 0 (invalid) */
}

/* Unicode uppercase conversion.
 * Handles ASCII lowercase (a-z) and common Latin-1 lowercase (0xE0-0xFE). */
DWORD ff_wtoupper(DWORD uni)
{
    /* ASCII lowercase */
    if (uni >= 'a' && uni <= 'z')
    {
        return uni - 0x20;
    }
    /* Latin-1 Supplement lowercase (à-þ → À-Þ), excluding ÷ (0xF7) */
    if (uni >= 0xE0 && uni <= 0xFE && uni != 0xF7)
    {
        return uni - 0x20;
    }
    return uni;
}

#endif /* FF_USE_LFN != 0 */
