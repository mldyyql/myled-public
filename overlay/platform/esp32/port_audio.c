/*
 * Audio output backend template.
 *
 * The game's sound engine keeps producing samples, but this default backend
 * drops them. Replace the functions below with your DAC, I2S codec, PWM or
 * other audio output implementation. Audio is optional; with this stub the
 * game runs silently.
 */

#include "port_audio.h"

#include "esp_log.h"

static const char *TAG = "port_audio";

bool PortAudio_Init(void)
{
    ESP_LOGW(TAG, "audio backend not implemented (edit platform/esp32/port_audio.c)");
    return false;
}

void PortAudio_PlayTestTone(void)
{
}

void Platform_QueueAudio(float *audioBuffer, int32_t samplesPerFrame)
{
    (void)audioBuffer;
    (void)samplesPerFrame;
}
