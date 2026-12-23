#ifndef GUARD_PORT_SOUND_PACK_H
#define GUARD_PORT_SOUND_PACK_H

#include "global.h"

struct SoundBankReloc
{
    u32 offset;
    u32 target;
};

struct SoundSongInfo
{
    u32 offset;
    u32 size;
    u32 relocFirst;
    u32 relocCount;
    u32 header;
};

struct SoundSongReloc
{
    u32 song;
    u32 offset;
    u32 target;
};

extern const u32 gSoundBankSize;
extern const u32 gSoundSongsSize;
extern const u32 gSoundSongCount;
extern const u32 gSoundSongTableCount;
extern const u32 gSoundBankRelocCount;
extern const u32 gSoundSongRelocCount;
extern const struct SoundBankReloc gSoundBankRelocs[];
extern const struct SoundSongInfo gSoundSongs[];
extern const struct SoundSongReloc gSoundSongRelocs[];
extern const s16 gSoundSongTable[][3];

#endif
