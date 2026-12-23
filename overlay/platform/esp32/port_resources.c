#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

#include "port_resources.h"
#include "port_asset_pack.h"

static const char *TAG = "resources";
static wl_handle_t sWl;
static bool sReady;
static const char *sPackPath;

static bool TryAssetPack(const char *path)
{
    if (!PortAssetPack_InitFile(path))
        return false;

    sPackPath = path;
    ESP_LOGI(TAG, "asset pack loaded from %s (%lu entries)",
             path, (unsigned long)PortAssetPack_Count());
    return true;
}

/*
 * Default resource backend: the app's asset pack is in the internal
 * "storage" FAT partition. If your board keeps assets on a TF card, QSPI
 * flash, LittleFS, an HTTP cache, etc., replace this file with a backend
 * that calls PortAssetPack_InitFile() on your mounted path, or
 * PortAssetPack_Init() with your own buffer.
 */
bool PortResources_Init(void)
{
    esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = true,
        .max_files = 8,
        .allocation_unit_size = 4096,
    };
    esp_err_t err;

    if (sReady)
        return true;

    err = esp_vfs_fat_spiflash_mount_rw_wl("/assets", "storage", &cfg, &sWl);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "internal FAT unavailable (%s)", esp_err_to_name(err));
        return false;
    }

    if (!TryAssetPack("/assets/a.pak"))
    {
        ESP_LOGW(TAG, "no asset pack found at /assets/a.pak");
        return false;
    }

    sReady = true;
    return true;
}

const u8 *PortResources_Get(const char *src, const char *ext, u32 *size)
{
    return PortAssetPack_Find(src, ext, size, NULL);
}

bool PortResources_Read(const char *src, const char *ext, void *dst, u32 dstSize)
{
    return PortAssetPack_Read(src, ext, dst, dstSize);
}

const char *PortResources_PackPath(void)
{
    return sPackPath;
}
