/*
 * Board support implementation template.
 *
 * These are deliberately empty stubs so the project links without any
 * board-specific driver. Replace them with your display and input code.
 *
 * For example:
 *   - PortHw_DisplayInit() can initialise an SPI/I80/RGB LCD or an adapter to
 *     another framebuffer device, and PortHw_DisplayPresent() can convert the
 *     240x160 GBA RGB555 frame to RGB565 and send it to the panel.
 *   - PortHw_ReadKeys() can read GPIO buttons and map them to PORT_KEY_* bits.
 *     A touchscreen driver can be polled from an input task which updates a
 *     cached mask returned by PortHw_ReadKeys().
 *
 * No LCD or touch component is included in this repository.
 */

#include "port_hw.h"

#include "esp_log.h"

static const char *TAG = "port_hw";

esp_err_t PortHw_DisplayInit(void)
{
    ESP_LOGW(TAG, "display backend not implemented (edit platform/esp32/port_hw.c)");
    return ESP_OK;
}

void PortHw_DisplaySetBacklight(uint8_t percent)
{
    (void)percent;
}

esp_err_t PortHw_DisplayPresent(const uint16_t *rgb555)
{
    (void)rgb555;
    return ESP_OK;
}

void PortHw_InputInit(void)
{
    ESP_LOGW(TAG, "input backend not implemented (edit platform/esp32/port_hw.c)");
}

uint16_t PortHw_ReadKeys(void)
{
    return 0;
}
