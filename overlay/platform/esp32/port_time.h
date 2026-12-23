#ifndef GUARD_PORT_TIME_H
#define GUARD_PORT_TIME_H

#include <stdbool.h>
#include <stdint.h>

#include "siirtc.h"

/*
 * ESP32 wall clock.
 *
 * The GBA RTC is battery backed; the ESP32 has no RTC domain that survives a
 * power cut on this board, so the clock is kept as:
 *
 *   saved epoch (NVS)  +  time since boot (esp_timer)
 *
 * SNTP can update the base through PortTime_NotifyNetworkTime once WiFi is
 * enabled (the WiFi backend is currently kept out of the firmware on purpose);
 * without it the last stored time is used and keeps running while powered on.
 * Values are handed to the game as BCD, exactly like the PC/SDL2 backends.
 */

void PortTime_Init(void);
void PortTime_StartTask(void);

bool PortTime_IsValid(void);
bool PortTime_IsSynced(void);
int64_t PortTime_GetEpoch(void);

/* Called by the SNTP callback / WiFi task when network time is available. */
void PortTime_NotifyNetworkTime(int64_t utc);
void PortTime_Save(void);

void PortTime_GetStatus(struct SiiRtcInfo *rtc);
void PortTime_SetStatus(const struct SiiRtcInfo *rtc);
void PortTime_GetDateTime(struct SiiRtcInfo *rtc);
void PortTime_SetDateTime(const struct SiiRtcInfo *rtc);
void PortTime_GetTime(struct SiiRtcInfo *rtc);
void PortTime_SetTime(const struct SiiRtcInfo *rtc);
void PortTime_SetAlarm(u8 *alarmData);

#endif /* GUARD_PORT_TIME_H */
