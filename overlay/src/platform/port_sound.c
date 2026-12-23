#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "global.h"
#include "port_sound.h"
#include "port_sound_pack.h"
#include "gba/m4a_internal.h"

#if defined(PORT_SOUND_SD) || defined(PLATFORM_ESP32)

#ifdef PLATFORM_ESP32
#include "esp_heap_caps.h"
#include "esp_log.h"
extern const u8 gSoundSongsBlob[];
extern const u8 gSoundSongsBlobEnd[];
#define SOUND_LOG_I(...) ESP_LOGI("port_sound", __VA_ARGS__)
#define SOUND_LOG_W(...) ESP_LOGW("port_sound", __VA_ARGS__)
#define SOUND_LOG_E(...) ESP_LOGE("port_sound", __VA_ARGS__)
#define BANK_PATH "/sdcard/sound_bank.bin"
#else
#define SOUND_LOG_I(...) do { printf("port_sound: " __VA_ARGS__); printf("\n"); } while (0)
#define SOUND_LOG_W(...) do { printf("port_sound: " __VA_ARGS__); printf("\n"); } while (0)
#define SOUND_LOG_E(...) do { printf("port_sound: " __VA_ARGS__); printf("\n"); } while (0)
#define BANK_PATH "native/sound/sound_bank.bin"
#define SONGS_PATH "native/sound/songs.bin"
#endif

static u8 *sBank;
static u8 *sSongs;
static bool sReady;
static struct Song sSong;
static const struct SongHeader sSilentSong = {0};

static void *SoundAlloc(u32 size)
{
#ifdef PLATFORM_ESP32
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
#else
    return malloc(size);
#endif
}

static bool ReadWholeFile(const char *path, void *dst, u32 size)
{
    FILE *file = fopen(path, "rb");
    size_t got;

    if (file == NULL)
        return false;
    got = fread(dst, 1, size, file);
    fclose(file);
    return got == size;
}

void PortSound_Init(void)
{
    u32 songsSize;
    u32 i;

    if (sReady)
        return;

    sBank = SoundAlloc(gSoundBankSize);
    if (sBank == NULL)
    {
        SOUND_LOG_E("no memory for sound bank (%u bytes)", (unsigned)gSoundBankSize);
        return;
    }

#ifdef PLATFORM_ESP32
    if (!ReadWholeFile(BANK_PATH, sBank, gSoundBankSize))
    {
        SOUND_LOG_W("no %s, music disabled", BANK_PATH);
        free(sBank);
        sBank = NULL;
        return;
    }
#else
    if (!ReadWholeFile(BANK_PATH, sBank, gSoundBankSize))
    {
        SOUND_LOG_W("no %s, music disabled", BANK_PATH);
        free(sBank);
        sBank = NULL;
        return;
    }
#endif

    for (i = 0; i < gSoundBankRelocCount; i++)
    {
        u32 *p = (u32 *)(sBank + gSoundBankRelocs[i].offset);
        *p += (u32)(uintptr_t)sBank;
    }

#ifdef PLATFORM_ESP32
    songsSize = (u32)(gSoundSongsBlobEnd - gSoundSongsBlob);
#else
    songsSize = gSoundSongsSize;
#endif

    sSongs = SoundAlloc(songsSize);
    if (sSongs == NULL)
    {
        SOUND_LOG_E("no memory for songs (%u bytes)", (unsigned)songsSize);
        return;
    }

#ifdef PLATFORM_ESP32
    memcpy(sSongs, gSoundSongsBlob, songsSize);
#else
    if (!ReadWholeFile(SONGS_PATH, sSongs, songsSize))
    {
        SOUND_LOG_W("no %s, music disabled", SONGS_PATH);
        return;
    }
#endif

    for (i = 0; i < gSoundSongRelocCount; i++)
    {
        const struct SoundSongReloc *r = &gSoundSongRelocs[i];
        const struct SoundSongInfo *song = &gSoundSongs[r->song];
        u32 *p = (u32 *)(sSongs + (song->offset - gSoundBankSize) + r->offset);

        if (r->target < gSoundBankSize)
            *p += (u32)(uintptr_t)sBank;
        else
            *p += (u32)((uintptr_t)sSongs - gSoundBankSize);
    }

    sReady = true;
    SOUND_LOG_I("sound bank %u bytes, songs %u bytes (%u songs)",
                (unsigned)gSoundBankSize, (unsigned)songsSize, (unsigned)gSoundSongCount);
}

bool8 PortSound_IsReady(void)
{
    return sReady;
}

u32 PortSound_BankSize(void)
{
    return gSoundBankSize;
}

static bool SongHeaderValid(const struct SongHeader *header)
{
    u8 i;
    u32 bankStart = (u32)(uintptr_t)sBank;
    u32 songsStart = (u32)(uintptr_t)sSongs;

    if (header->tone == NULL)
        return FALSE;
    if ((u32)(uintptr_t)header->tone < bankStart
        || (u32)(uintptr_t)header->tone >= bankStart + gSoundBankSize)
        return FALSE;

    for (i = 0; i < header->trackCount; i++)
    {
        u32 part = (u32)(uintptr_t)header->part[i];

        if (part < songsStart || part >= songsStart + gSoundSongsSize)
            return FALSE;
    }
    return TRUE;
}

const struct Song *PortSound_GetSong(u16 n)
{
    s16 songIndex;

    sSong.header = (struct SongHeader *)&sSilentSong;
    sSong.ms = 0;
    sSong.me = 0;

    if (!sReady || n >= gSoundSongTableCount)
        return &sSong;

    songIndex = gSoundSongTable[n][0];
    sSong.ms = (u16)gSoundSongTable[n][1];
    sSong.me = (u16)gSoundSongTable[n][2];

    if (songIndex >= 0 && songIndex < (s16)gSoundSongCount)
    {
        u32 offset = gSoundSongs[songIndex].offset - gSoundBankSize;
        struct SongHeader *header = (struct SongHeader *)(sSongs + offset + gSoundSongs[songIndex].header);

        if (header->trackCount != 0 && header->trackCount <= 16 && SongHeaderValid(header))
            sSong.header = header;
#ifndef PLATFORM_ESP32
        else
            fprintf(stderr, "port_sound: invalid song %u (idx %d)\n", n, songIndex);
#endif
    }

    return &sSong;
}

#endif /* PORT_SOUND_SD || PLATFORM_ESP32 */
