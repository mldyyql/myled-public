#include "port_time.h"

#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "port_time";

#define NVS_NAMESPACE   "clock"
#define NVS_KEY_EPOCH   "epoch"
#define NVS_KEY_STATUS  "status"

/* Anything before 2020-09-13 is treated as "no stored time". */
#define MIN_VALID_EPOCH 1600000000LL
#define SAVE_INTERVAL_US (5 * 60 * 1000000LL)

static int64_t sBaseEpoch;
static int64_t sBaseUs;
static bool sValid;
static bool sSynced;
static u8 sStatus = SIIRTCINFO_24HOUR;
static portMUX_TYPE sTimeLock = portMUX_INITIALIZER_UNLOCKED;

static u8 BinToBcd(u8 bin)
{
    u8 out = 0;
    u8 place = 1;

    do
    {
        out |= (u8)((bin % 10) * place);
        place *= 16;
    } while ((bin /= 10) > 0);

    return out;
}

static u8 BcdToBin(u8 bcd)
{
    u8 high = bcd >> 4;
    u8 low = bcd & 0x0F;

    if (high > 9 || low > 9)
        return 0;
    return (u8)(high * 10 + low);
}

static int64_t NowEpoch(void)
{
    int64_t base;
    int64_t baseUs;

    if (!sValid)
        return 0;

    taskENTER_CRITICAL(&sTimeLock);
    base = sBaseEpoch;
    baseUs = sBaseUs;
    taskEXIT_CRITICAL(&sTimeLock);

    return base + (esp_timer_get_time() - baseUs) / 1000000LL;
}

static void SetBaseEpoch(int64_t epoch)
{
    taskENTER_CRITICAL(&sTimeLock);
    sBaseEpoch = epoch;
    sBaseUs = esp_timer_get_time();
    sValid = true;
    taskEXIT_CRITICAL(&sTimeLock);
}

static void LoadStoredTime(void)
{
    nvs_handle_t handle;
    int64_t stored = 0;

    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK)
    {
        size_t len = sizeof(stored);
        if (nvs_get_blob(handle, NVS_KEY_EPOCH, &stored, &len) != ESP_OK || len != sizeof(stored))
            stored = 0;
        len = sizeof(sStatus);
        if (nvs_get_blob(handle, NVS_KEY_STATUS, &sStatus, &len) != ESP_OK || len != sizeof(sStatus))
            sStatus = SIIRTCINFO_24HOUR;
        nvs_close(handle);
    }

    if (stored >= MIN_VALID_EPOCH)
    {
        SetBaseEpoch(stored);
        ESP_LOGI(TAG, "restored clock from NVS: %lld", (long long)stored);
    }
    else
    {
        /* No network and no stored time: fall back to the GBA epoch so the
         * game sees a sane date instead of 1970. */
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        tm.tm_year = 100; /* 2000 */
        tm.tm_mon = 0;
        tm.tm_mday = 1;
        tm.tm_isdst = -1;
        SetBaseEpoch((int64_t)mktime(&tm));
        ESP_LOGW(TAG, "no stored clock, starting at 2000-01-01");
    }

    if ((sStatus & SIIRTCINFO_24HOUR) == 0)
        sStatus |= SIIRTCINFO_24HOUR;
}

void PortTime_Init(void)
{
    setenv("TZ", "CST-8", 1);
    tzset();
    LoadStoredTime();
}

bool PortTime_IsValid(void)
{
    return sValid;
}

bool PortTime_IsSynced(void)
{
    return sSynced;
}

int64_t PortTime_GetEpoch(void)
{
    return NowEpoch();
}

void PortTime_Save(void)
{
    nvs_handle_t handle;

    if (!sValid)
        return;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK)
        return;

    int64_t epoch = NowEpoch();
    nvs_set_blob(handle, NVS_KEY_EPOCH, &epoch, sizeof(epoch));
    nvs_set_blob(handle, NVS_KEY_STATUS, &sStatus, sizeof(sStatus));
    nvs_commit(handle);
    nvs_close(handle);
}

void PortTime_NotifyNetworkTime(int64_t utc)
{
    if (utc < MIN_VALID_EPOCH)
        return;

    SetBaseEpoch(utc);
    if (!sSynced)
    {
        sSynced = true;
        ESP_LOGI(TAG, "network time: %lld", (long long)utc);
    }
    /* The clock task persists it; avoid flash writes from the SNTP callback. */
}

void PortTime_GetStatus(struct SiiRtcInfo *rtc)
{
    rtc->status = sStatus;
}

void PortTime_SetStatus(const struct SiiRtcInfo *rtc)
{
    sStatus = rtc->status | SIIRTCINFO_24HOUR;
    PortTime_Save();
}

static void FillFromEpoch(struct SiiRtcInfo *rtc)
{
    time_t now = (time_t)NowEpoch();
    struct tm tm;

    localtime_r(&now, &tm);

    rtc->year = BinToBcd((u8)(tm.tm_year % 100));
    rtc->month = BinToBcd((u8)(tm.tm_mon + 1));
    rtc->day = BinToBcd((u8)tm.tm_mday);
    rtc->dayOfWeek = BinToBcd((u8)tm.tm_wday);
    rtc->hour = BinToBcd((u8)tm.tm_hour);
    rtc->minute = BinToBcd((u8)tm.tm_min);
    rtc->second = BinToBcd((u8)tm.tm_sec);
    rtc->status = sStatus;
}

void PortTime_GetDateTime(struct SiiRtcInfo *rtc)
{
    FillFromEpoch(rtc);
}

void PortTime_SetDateTime(const struct SiiRtcInfo *rtc)
{
    struct tm tm;
    time_t epoch;

    memset(&tm, 0, sizeof(tm));
    tm.tm_year = BcdToBin(rtc->year) + 100;
    tm.tm_mon = BcdToBin(rtc->month) - 1;
    tm.tm_mday = BcdToBin(rtc->day);
    tm.tm_hour = BcdToBin(rtc->hour);
    tm.tm_min = BcdToBin(rtc->minute);
    tm.tm_sec = BcdToBin(rtc->second);
    tm.tm_isdst = -1;

    if (tm.tm_mon < 0)
        tm.tm_mon = 0;
    if (tm.tm_mday < 1)
        tm.tm_mday = 1;

    epoch = mktime(&tm);
    if (epoch > 0)
        SetBaseEpoch((int64_t)epoch);
    PortTime_Save();
}

void PortTime_GetTime(struct SiiRtcInfo *rtc)
{
    FillFromEpoch(rtc);
}

void PortTime_SetTime(const struct SiiRtcInfo *rtc)
{
    struct SiiRtcInfo current;
    struct tm tm;
    time_t epoch;

    FillFromEpoch(&current);

    memset(&tm, 0, sizeof(tm));
    tm.tm_year = 100 + BcdToBin(current.year);
    tm.tm_mon = BcdToBin(current.month) - 1;
    tm.tm_mday = BcdToBin(current.day);
    tm.tm_hour = BcdToBin(rtc->hour);
    tm.tm_min = BcdToBin(rtc->minute);
    tm.tm_sec = BcdToBin(rtc->second);
    tm.tm_isdst = -1;

    epoch = mktime(&tm);
    if (epoch > 0)
        SetBaseEpoch((int64_t)epoch);
    PortTime_Save();
}

void PortTime_SetAlarm(u8 *alarmData)
{
    (void)alarmData;
}

/* Persist the clock periodically so a power cut keeps a roughly correct time. */
static void clock_task(void *arg)
{
    int64_t nextSave = esp_timer_get_time() + SAVE_INTERVAL_US;

    (void)arg;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(30000));
        if (esp_timer_get_time() >= nextSave)
        {
            PortTime_Save();
            nextSave = esp_timer_get_time() + SAVE_INTERVAL_US;
        }
    }
}

void PortTime_StartTask(void)
{
    xTaskCreate(clock_task, "clock_save", 3072, NULL, 2, NULL);
}
