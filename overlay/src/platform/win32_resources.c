#include "global.h"
#include "port_resources.h"
#include "port_asset_pack.h"

bool PortResources_Init(void)
{
    return PortAssetPack_InitFile("assets/a.pak");
}

const u8 *PortResources_Get(const char *src, const char *ext, u32 *size)
{
    return PortAssetPack_Find(src, ext, size, NULL);
}

bool PortResources_Read(const char *src, const char *ext, void *dst, u32 dstSize)
{
    return PortAssetPack_Read(src, ext, dst, dstSize);
}
