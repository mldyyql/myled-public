#ifdef PLATFORM_ESP32

#include "global.h"
extern void ModManager_InitRAMShadows(void);
#include "platform.h"
#include "main.h"
#include "link.h"
#include "port_link.h"
#include "cgb_audio.h"
#include "gba/defines.h"
#include "gba/flash_internal.h"
#include "gba/io_reg.h"
#include "gba/m4a_internal.h"

#include "port_audio.h"
#include "port_hw.h"
#include "port_resources.h"
#include "port_sound.h"
#include "port_time.h"
#include "fonts.h"
#include "strings_ch.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "port_attr.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <string.h>

extern void AgbMain(void);
extern void DrawFrame(uint16_t *pixels);
extern void CopyBufferedValuesToGpuRegs(void);

#define FRAME_US (1000000 / 60)

static PORT_BSS_ATTR uint16_t sFrame[PORT_FB_WIDTH * PORT_FB_HEIGHT];
static SemaphoreHandle_t sVBlank;
static volatile u8 sFrameReady;

static u8 sSettings[PLATFORM_SETTING_COUNT] = {0, 4, 0, 1, 1, 10};
static nvs_handle_t sNvs;

static void frame_task(void *arg)
{
    (void)arg;
    int64_t next = esp_timer_get_time();
    int64_t profileDrawUs = 0;
    int64_t profilePresentUs = 0;
    int64_t profileLastUs = esp_timer_get_time();
    int64_t lastIdleYieldUs = esp_timer_get_time();
    int profileFrames = 0;
    uint32_t debugFrames = 0;

    for (;;)
    {
        if (sFrameReady)
        {
            sFrameReady = 0;
            int64_t t0 = esp_timer_get_time();
            DrawFrame(sFrame);
            /* Match the PC ports: leave the emulated PPU in VBlank after
             * the 160 visible scanlines. The game's SetGpuReg() only flushes
             * writes immediately while VCOUNT is in 161..225; without this,
             * the DISPSTAT VBlank-enable write (and every BG/palette update
             * that goes through SetGpuReg) stays buffered forever, so the
             * game renders only the white backdrop. */
            REG_VCOUNT = 161;
            int64_t t1 = esp_timer_get_time();
            if ((++debugFrames % 300) == 0)
            {
                uint32_t white = 0, black = 0, other = 0;
                for (int di = 0; di < PORT_FB_WIDTH * PORT_FB_HEIGHT; di++)
                {
                    uint16_t c = sFrame[di] & 0x7FFF;
                    if (c == 0x7FFF)
                        white++;
                    else if (c == 0)
                        black++;
                    else
                        other++;
                }
                ESP_LOGI("port_dbg",
                         "DISPCNT=%04X BLDCNT=%04X BG0CNT=%04X PLTT0=%04X PLTT1=%04X "
                         "px=%04X,%04X,%04X,%04X,%04X,%04X white=%u black=%u other=%u "
                         "link=%d lpc=%d rt=%d ppc=%d hello=%d "
                         "rcv=%d st=%u brx=%u mp=%u lcb=%d",
                         (unsigned)REG_DISPCNT, (unsigned)REG_BLDCNT,
                         (unsigned)REG_BG0CNT,
                         (unsigned)(*(volatile uint16_t *)PLTT),
                         (unsigned)(*((volatile uint16_t *)PLTT + 1)),
                         (unsigned)sFrame[0], (unsigned)sFrame[1],
                         (unsigned)sFrame[PORT_FB_WIDTH * (PORT_FB_HEIGHT / 2)],
                         (unsigned)sFrame[PORT_FB_WIDTH * (PORT_FB_HEIGHT / 2) + PORT_FB_WIDTH / 2],
                         (unsigned)sFrame[PORT_FB_WIDTH * (PORT_FB_HEIGHT - 1)],
                         (unsigned)sFrame[PORT_FB_WIDTH * PORT_FB_HEIGHT - 1],
                         (unsigned)white, (unsigned)black, (unsigned)other,
                         (int)gLink.state, (int)gLink.playerCount,
                         (int)PortLink_TransportReady(),
                         (int)PortLink_GetPlayerCount(),
                         PortLink_GetHelloState(),
                         (int)gReceivedRemoteLinkPlayers,
                         (unsigned)gMain.state,
                         (unsigned)GetBlockReceivedStatus(),
                         (unsigned)GetMultiplayerId(),
                         (int)(gLinkCallback != NULL));
            }
            /* Release the game onto the next frame before the slow display
             * transfer. Present only reads sFrame (DrawFrame is the only
             * writer), so the game task can run its frame logic while the
             * DMA is in flight; this overlaps ~15-20 ms of work. */
            CopyBufferedValuesToGpuRegs();
            REG_DISPSTAT |= INTR_FLAG_VBLANK;
            if (REG_DISPSTAT & DISPSTAT_VBLANK_INTR)
                gIntrTable[4]();
            REG_DISPSTAT &= ~INTR_FLAG_VBLANK;
            xSemaphoreGive(sVBlank);

            /* Hand the completed 240x160 RGB555 frame to the board support
             * implementation. The previous frame can still be in flight, so
             * only the board code (or a copy it made) may touch it after this
             * call. */
            esp_err_t presentErr = PortHw_DisplayPresent(sFrame);
            int64_t t2 = esp_timer_get_time();
            profileDrawUs += t1 - t0;
            profilePresentUs += t2 - t1;
            profileFrames++;
            if (profileFrames >= 60)
            {
                int64_t span = t2 - profileLastUs;
                int fps10 = span > 0 ? (int)(600000000LL / span) : 0;
                ESP_LOGI("port_profile",
                         "60f: %d.%d fps, draw %d.%d ms, present %d.%d ms",
                         fps10 / 10, fps10 % 10,
                         (int)(profileDrawUs / 60000),
                         (int)((profileDrawUs / 6000) % 10),
                         (int)(profilePresentUs / 60000),
                         (int)((profilePresentUs / 6000) % 10));
                profileDrawUs = 0;
                profilePresentUs = 0;
                profileFrames = 0;
                profileLastUs = t2;
            }
            if (presentErr != ESP_OK)
                ESP_LOGW("esp32", "display present: %s", esp_err_to_name(presentErr));
        }
        next += FRAME_US;
        int64_t now = esp_timer_get_time();
        /* A busy renderer can keep CPU1 at 100% indefinitely when it is
         * behind the 60 Hz target. Give the idle task a short slice at least
         * once a second even when no frame delay is due. */
        if (now - lastIdleYieldUs >= 1000000) {
            lastIdleYieldUs = now;
            vTaskDelay(1);
            now = esp_timer_get_time();
        }
        if (next > now)
            vTaskDelay(pdMS_TO_TICKS((next - now) / 1000));
    }
}

static void game_task(void *arg)
{
    (void)arg;
    AgbMain();
    vTaskDelete(NULL);
}

void VBlankIntrWait(void)
{
    sFrameReady = 1;
    xSemaphoreTake(sVBlank, portMAX_DELAY);
}

static void LoadSettings(void)
{
    size_t len = sizeof(sSettings);

    if (nvs_get_blob(sNvs, "settings", sSettings, &len) != ESP_OK)
    {
        memset(sSettings, 0, sizeof(sSettings));
        sSettings[PLATFORM_SETTING_VOLUME] = 4;
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();

    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK)
        ESP_LOGE("esp32", "nvs init failed: %s", esp_err_to_name(err));

    nvs_open("save", NVS_READWRITE, &sNvs);
    memset(FLASH_BASE, 0xFF, sizeof(FLASH_BASE));
    {
        size_t flashLen = sizeof(FLASH_BASE);
        nvs_get_blob(sNvs, "flash", FLASH_BASE, &flashLen);
    }

    /* Clock first: the game reads the RTC as soon as it boots. */
    PortTime_Init();
    PortTime_StartTask();

    /* The default resource backend reads the asset pack from the internal
     * "storage" FAT partition. Replace PortResources_* if you keep assets on
     * external storage. */
    PortResources_Init();
    ModManager_InitRAMShadows();
    PortSound_Init();
    ESP_LOGI("esp32", "asset pack: %s",
             PortResources_PackPath() != NULL ? PortResources_PackPath() : "none");

    LoadLocalizedStrings();
    LoadChineseFontFromResources();
    LoadSettings();

    esp_err_t dispErr = PortHw_DisplayInit();
    if (dispErr != ESP_OK)
        ESP_LOGE("esp32", "display init failed: %s", esp_err_to_name(dispErr));
    PortHw_DisplaySetBacklight(100);
    PortHw_InputInit();
    PortAudio_Init();
    cgb_audio_init(42048);

    sVBlank = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(frame_task, "frame", 12288, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(game_task, "game", 16384, NULL, 5, NULL, 0);
}

u16 Platform_GetKeyInput(void)
{
    /* gPortRegs is the register array in port_mem.c, not a pointer.
     * Platform_GetKeyInput() returns active-high pressed keys while the
     * emulated register is active-low. Keep both in sync so game code that
     * reads REG_KEYINPUT directly sees the same input. */
    extern u8 gPortRegs[];
    u16 keys = PortHw_ReadKeys() & PORT_KEY_MASK;

    *(volatile u16 *)(gPortRegs + REG_OFFSET_KEYINPUT) = (u16)(~keys) & PORT_KEY_MASK;
    return keys;
}

void SoftReset(u32 resetFlags) { (void)resetFlags; esp_restart(); }

void Platform_StoreSaveFile(void)
{
    esp_err_t err = nvs_set_blob(sNvs, "flash", FLASH_BASE, sizeof(FLASH_BASE));
    if (err != ESP_OK)
        ESP_LOGE("esp32", "save blob NVS write failed: %s", esp_err_to_name(err));
    err = nvs_commit(sNvs);
    if (err != ESP_OK)
        ESP_LOGE("esp32", "save NVS commit failed: %s", esp_err_to_name(err));
}

void Platform_ReadFlash(u16 sectorNum, u32 offset, u8 *dest, u32 size)
{
    u32 base = sectorNum * 0x1000 + offset;

    if (base + size > sizeof(FLASH_BASE))
        return;
    memcpy(dest, FLASH_BASE + base, size);
}

u8 Platform_GetSetting(enum PlatformSetting setting) { return sSettings[setting]; }
void Platform_SetSetting(enum PlatformSetting setting, u8 value) { sSettings[setting] = value; }

void Platform_SaveSettings(void)
{
    nvs_set_blob(sNvs, "settings", sSettings, sizeof(sSettings));
    nvs_commit(sNvs);
}

u8 Platform_GetBorderBackgroundCount(void) { return 1; }
u8 Platform_GetBorderBackground(void) { return 0; }
void Platform_SetBorderBackground(u8 selection) { (void)selection; }

void Platform_GetStatus(struct SiiRtcInfo *rtc) { PortTime_GetStatus(rtc); }
void Platform_SetStatus(struct SiiRtcInfo *rtc) { PortTime_SetStatus(rtc); }
void Platform_GetDateTime(struct SiiRtcInfo *rtc) { PortTime_GetDateTime(rtc); }
void Platform_SetDateTime(struct SiiRtcInfo *rtc) { PortTime_SetDateTime(rtc); }
void Platform_GetTime(struct SiiRtcInfo *rtc) { PortTime_GetTime(rtc); }
void Platform_SetTime(struct SiiRtcInfo *rtc) { PortTime_SetTime(rtc); }
void Platform_SetAlarm(u8 *alarmData) { PortTime_SetAlarm(alarmData); }

#endif
