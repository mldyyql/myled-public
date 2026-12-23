#include <string.h>
#include <stdlib.h>

#include "global.h"
#include "strings_ch.h"
#include "constants/characters.h"
#include "port_resources.h"

#ifdef PLATFORM_ESP32
#include "esp_heap_caps.h"
#endif

u8 gLanguage = LANG_CHINESE;
static u8 *sStrings;
static u32 sCount;
static u32 sDataOffset;

static u32 HashText(const u8 *str)
{
    u32 hash = 2166136261u;
    while (*str != EOS)
    {
        hash ^= *str++;
        hash *= 16777619u;
    }
    return hash;
}

void SetLanguage(u8 language) { gLanguage = language; }

void LoadLocalizedStrings(void)
{
    u32 size = 0;
    u32 i;

    PortResources_Get("strings", ".bin", &size);
    if (size < 12)
        return;
#ifdef PLATFORM_ESP32
    sStrings = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    sStrings = malloc(size);
#endif
    if (sStrings == NULL)
        return;
    if (!PortResources_Read("strings", ".bin", sStrings, size))
    {
        free(sStrings);
        sStrings = NULL;
        return;
    }
    if (memcmp(sStrings, "ZLO1", 4) != 0)
    {
        free(sStrings);
        sStrings = NULL;
        return;
    }
    memcpy(&sCount, sStrings + 4, 4);
    memcpy(&sDataOffset, sStrings + 8, 4);
    (void)i;
}

const u8 *LocalizeString(const u8 *str)
{
    u32 hash;
    u32 lo, hi;

    if (gLanguage != LANG_CHINESE || str == NULL || sStrings == NULL)
        return str;

    hash = HashText(str);
    lo = 0;
    hi = sCount ? sCount - 1 : 0;
    while (lo <= hi)
    {
        u32 mid = (lo + hi) / 2;
        const u8 *e = sStrings + 12 + mid * 12;
        u32 h;
        memcpy(&h, e, 4);
        if (h == hash)
        {
            u32 off;
            memcpy(&off, e + 4, 4);
            return sStrings + off;
        }
        if (h < hash)
            lo = mid + 1;
        else
        {
            if (mid == 0)
                break;
            hi = mid - 1;
        }
    }
    return str;
}
