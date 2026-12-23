#ifndef GUARD_PORT_SOUND_H
#define GUARD_PORT_SOUND_H

#include "global.h"

struct Song;

/*
 * SD-card music backend.
 *
 * The sample bank (voicegroups + direct sound samples, ~5.6 MB) is loaded from
 * /sdcard/sound_bank.bin into PSRAM at boot; the song bytecode (0.65 MB) is
 * linked into the firmware and copied to PSRAM so its voicegroup pointers can
 * be relocated. `PortSound_GetSong` is the lookup used by m4a.c instead of the
 * silent `gSongTable`.
 */

void PortSound_Init(void);
bool8 PortSound_IsReady(void);
const struct Song *PortSound_GetSong(u16 n);
u32 PortSound_BankSize(void);

#endif /* GUARD_PORT_SOUND_H */
