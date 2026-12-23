#ifndef GUARD_PORT_AUDIO_H
#define GUARD_PORT_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Optional audio output interface.
 * Platform_QueueAudio() receives the game's software mixer output as
 * interleaved stereo 32-bit float samples. Its second argument is a byte
 * count (matching the other platform backends), not a sample count. The
 * default implementation discards the buffers.
 */
bool PortAudio_Init(void);
void PortAudio_PlayTestTone(void);
void Platform_QueueAudio(float *audioBuffer, int32_t samplesPerFrame);

#endif
