#include "gba/types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef PLATFORM_ESP32
#include "esp_heap_caps.h"
#endif

#include "port_asset_pack.h"

/* Avoid pulling gba/syscall.h here: its MODERN CpuSet macro would rewrite the
 * port_bios.h prototypes. These are the portable BIOS entry points. */
void LZ77UnCompWram(const u32 *src, void *dest);
void RLUnCompWram(const u32 *src, void *dest);

#define ASSET_PACK_MAGIC 0x31414B50u /* "PKA1" */
#define ASSET_ENTRY_SIZE 24

struct AssetPackHeader
{
    u32 magic;
    u32 version;
    u32 count;
    u32 dataOffset;
};

struct AssetPackEntry
{
    u64 hash;
    u32 offset;
    u32 size;
    u16 flags;
    u16 reserved;
};

static const u8 *sPack;
static size_t sPackSize;
static const struct AssetPackHeader *sHeader;
static const struct AssetPackEntry *sEntries;

/* Index-only mode: only the header + index are kept in RAM. Asset data is
 * read on demand, so a large pack does not consume PSRAM. */
static FILE *sFile;
static u8 *sIndex;
static u32 sFileCount;
static u32 sFileDataOffset;
static bool sIndexOnly;

static u64 HashAsset(const char *src, const char *outExt)
{
    u64 h = 0xCBF29CE484222325ull;
    const u8 *p;

    for (p = (const u8 *)src; *p != '\0'; p++)
    {
        h ^= *p;
        h *= 0x100000001B3ull;
    }
    h ^= 0;
    h *= 0x100000001B3ull;
    for (p = (const u8 *)outExt; *p != '\0'; p++)
    {
        h ^= *p;
        h *= 0x100000001B3ull;
    }
    return h;
}

bool PortAssetPack_Init(const void *data, size_t size)
{
    const struct AssetPackHeader *header = (const struct AssetPackHeader *)data;

    sPack = (const u8 *)data;
    sPackSize = size;
    sHeader = NULL;
    sEntries = NULL;
    sIndexOnly = false;
    if (data == NULL || size < sizeof(*header) || header->magic != ASSET_PACK_MAGIC
        || header->version != 1)
        return false;
    if (header->dataOffset > size
        || header->dataOffset < sizeof(*header) + header->count * ASSET_ENTRY_SIZE)
        return false;

    sHeader = header;
    sEntries = (const struct AssetPackEntry *)(sPack + sizeof(*header));
    return true;
}

bool PortAssetPack_InitFile(const char *path)
{
    FILE *f;
    struct AssetPackHeader header;
    size_t index_size;
    u8 *index;

    f = fopen(path, "rb");
    if (f == NULL)
        return false;
    if (fread(&header, 1, sizeof(header), f) != sizeof(header)
        || header.magic != ASSET_PACK_MAGIC || header.version != 1
        || header.count > 100000)
    {
        fclose(f);
        return false;
    }

    index_size = (size_t)header.count * ASSET_ENTRY_SIZE;
#ifdef PLATFORM_ESP32
    index = heap_caps_malloc(index_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    index = malloc(index_size);
#endif
    if (index == NULL)
        index = malloc(index_size);
    if (index == NULL)
    {
        fclose(f);
        return false;
    }
    if (fread(index, 1, index_size, f) != index_size)
    {
        free(index);
        fclose(f);
        return false;
    }

    sFile = f;
    sIndex = index;
    sFileCount = header.count;
    sFileDataOffset = header.dataOffset;
    sPack = NULL;
    sPackSize = 0;
    sHeader = NULL;
    sEntries = (const struct AssetPackEntry *)index;
    sIndexOnly = true;
    return true;
}

uint32_t PortAssetPack_Count(void)
{
    if (sIndexOnly)
        return sFileCount;
    return sHeader != NULL ? sHeader->count : 0;
}

static const struct AssetPackEntry *FindEntry(u64 hash)
{
    u32 count;
    const struct AssetPackEntry *entries;

    if (sIndexOnly)
    {
        count = sFileCount;
        entries = (const struct AssetPackEntry *)sIndex;
    }
    else
    {
        if (sHeader == NULL)
            return NULL;
        count = sHeader->count;
        entries = sEntries;
    }

    u32 lo = 0;
    u32 hi = count;
    while (lo < hi)
    {
        u32 mid = lo + (hi - lo) / 2;
        if (entries[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo >= count || entries[lo].hash != hash)
        return NULL;
    return &entries[lo];
}

const uint8_t *PortAssetPack_Find(const char *src, const char *outExt,
                                  uint32_t *outSize, uint16_t *outFlags)
{
    const struct AssetPackEntry *entry;
    u64 hash;

    if (sHeader == NULL && !sIndexOnly)
        return NULL;
    hash = HashAsset(src, outExt);
    entry = FindEntry(hash);
    if (entry == NULL)
        return NULL;
    if (sIndexOnly)
    {
        /* index-only modes: report size/flags, data must be read with Read() */
        if (outSize != NULL)
            *outSize = entry->size;
        if (outFlags != NULL)
            *outFlags = entry->flags;
        return NULL;
    }
    if (entry->offset > sPackSize || entry->size > sPackSize - entry->offset)
        return NULL;
    if (outSize != NULL)
        *outSize = entry->size;
    if (outFlags != NULL)
        *outFlags = entry->flags;
    return sPack + entry->offset;
}

static bool DecodeTo(const u8 *data, u32 size, u16 flags,
                     void *dst, u32 dstSize)
{
    if (flags & 1)
    {
        uint32_t decoded = (uint32_t)data[1] | ((uint32_t)data[2] << 8)
                         | ((uint32_t)data[3] << 16);
        if (data[0] != 0x10 || decoded > dstSize)
            return false;
        LZ77UnCompWram((const u32 *)data, dst);
        return true;
    }
    if (flags & 2)
    {
        uint32_t decoded = (uint32_t)data[1] | ((uint32_t)data[2] << 8)
                         | ((uint32_t)data[3] << 16);
        if (data[0] != 0x30 || decoded > dstSize)
            return false;
        RLUnCompWram((const u32 *)data, dst);
        return true;
    }
    if (size > dstSize)
        return false;
    memcpy(dst, data, size);
    return true;
}

bool PortAssetPack_Read(const char *src, const char *outExt,
                        void *dst, uint32_t dstSize)
{
    const struct AssetPackEntry *entry;
    u64 hash;

    if (dst == NULL)
        return false;

    if (!sIndexOnly)
    {
        u32 size = 0;
        u16 flags = 0;
        const uint8_t *data = PortAssetPack_Find(src, outExt, &size, &flags);
        if (data == NULL)
            return false;
        return DecodeTo(data, size, flags, dst, dstSize);
    }

    hash = HashAsset(src, outExt);
    entry = FindEntry(hash);
    if (entry == NULL)
        return false;
    if (entry->offset < sFileDataOffset || entry->size == 0)
        return false;
    if (entry->offset > 0x7FFFFFFFu)
        return false;
    if (fseek(sFile, (long)entry->offset, SEEK_SET) != 0)
        return false;

    if (entry->flags & 3)
    {
        u8 *tmp = malloc(entry->size);
        bool ok;
        if (tmp == NULL)
            return false;
        if (fread(tmp, 1, entry->size, sFile) != entry->size)
        {
            free(tmp);
            return false;
        }
        ok = DecodeTo(tmp, entry->size, entry->flags, dst, dstSize);
        free(tmp);
        return ok;
    }

    if (entry->size > dstSize)
        return false;
    return fread(dst, 1, entry->size, sFile) == entry->size;
}
