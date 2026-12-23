#ifndef GUARD_PORT_HW_H
#define GUARD_PORT_HW_H

#include <stdint.h>

#include "esp_err.h"

/*
 * Hardware support interface for the ESP32 port.
 *
 * The game itself is hardware independent. The functions below are the only
 * board-specific entry points the ESP32 platform calls. Edit port_hw.c (or
 * replace its implementations) to drive your own display and buttons/touch.
 *
 * The firmware includes a no-op implementation so it links out of the box.
 * With that implementation the game runs, but nothing is displayed and no
 * keys are pressed.
 */

/* Native GBA framebuffer geometry. Keep these values: the game produces a
 * 240x160 frame. */
#define PORT_FB_WIDTH  240
#define PORT_FB_HEIGHT 160

/* Key bit positions used by PortHw_ReadKeys(). The mask is active-high:
 * set a bit when the corresponding key is held down. */
#define PORT_KEY_A      0x0001u
#define PORT_KEY_B      0x0002u
#define PORT_KEY_SELECT 0x0004u
#define PORT_KEY_START  0x0008u
#define PORT_KEY_RIGHT  0x0010u
#define PORT_KEY_LEFT   0x0020u
#define PORT_KEY_UP     0x0040u
#define PORT_KEY_DOWN   0x0080u
#define PORT_KEY_R      0x0100u
#define PORT_KEY_L      0x0200u
#define PORT_KEY_MASK   0x03FFu

/*
 * Initialise the display. Called once during startup, before the game starts.
 * Return ESP_OK on success. Error values are logged but do not stop the game.
 */
esp_err_t PortHw_DisplayInit(void);

/*
 * Optional backlight/panel brightness hook. Called once after display init
 * with 100. Implement it if your panel supports brightness control; otherwise
 * leave the no-op.
 */
void PortHw_DisplaySetBacklight(uint8_t percent);

/*
 * Present one completed game frame.
 *
 * rgb555 points to 240x160 uint16_t pixels in GBA 15-bit colour layout:
 *   bits 0..4   = red
 *   bits 5..9   = green
 *   bits 10..14 = blue
 *   bit 15      = unused
 * The pointer is owned by the caller and remains valid until the next frame.
 * It is called once per frame (nominally 60 Hz). Convert/scale/rotate or copy
 * the frame as your display requires. Return ESP_OK on success.
 */
esp_err_t PortHw_DisplayPresent(const uint16_t *rgb555);

/*
 * Initialise buttons, touch or other input hardware. Called once during
 * startup, after display init.
 */
void PortHw_InputInit(void);

/*
 * Return the currently held GBA keys as a PORT_KEY_* mask. The game polls this
 * while reading input. If you use a touchscreen, map touch events to key bits
 * here (or maintain the mask from your own input task).
 */
uint16_t PortHw_ReadKeys(void);

#endif /* GUARD_PORT_HW_H */
