/*
 * PC trade-peer bot.
 *
 * Speaks the game's 6-byte transport frame:
 *   A5 seq word_lo word_hi flags crc8
 * and the game's custom block frames:
 *   42 len_lo len_hi  (START, bytes 2..3 = length)
 *   44 payload_lo payload_hi  (DATA, 2 bytes)
 *   43  (END)
 *
 * After the GBA handshake it acts as the link leader (id 0) for the trade:
 *   - answers the 20-byte trade-menu command blocks (READY_TO_TRADE ->
 *     SET_MONS_TO_TRADE, INIT_BLOCK -> START_TRADE, READY_FINISH ->
 *     CONFIRM_FINISH_TRADE, cancel requests)
 *   - accepts SELECT_PARTNER_MON from the game to choose which of the bot's
 *     party slots is offered in the next READY_TO_TRADE reply
 *   - serves its own 6-Pokemon party (three 200-byte pair blocks)
 *   - echoes the trainer-card block (100 bytes) from the linkup phase
 *
 * The party is generated locally ("mon builder"), using tables cut out of
 * the game (poke_data.h): species names/growth rates and move PP.
 *
 * Build (MSVC; some antivirus tools flag MinGW builds):
 *   build_trade_bot.cmd
 *   cl /nologo /O2 /TC trade_bot.c /Fe:trade_bot.exe /link ws2_32.lib
 * Build (MinGW):  gcc -O2 -o trade_bot.exe trade_bot.c -lws2_32
 *
 * Usage:
 *   trade_bot.exe --listen --species TREECKO --level 50 --nature ADAMANT
 *                 --ivs 31,31,31,31,31,31 --evs 252,252,4,0,0,0
 *                 --moves TACKLE,GROWL --shiny
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <windows.h>

#include "poke_data.h"

#define LINK_PORT "5555"
#define FRAME_LEN 6

#define LINKCMD_INIT_BLOCK          0xBBBB
#define LINKCMD_READY_TO_TRADE      0xAABB
#define LINKCMD_READY_FINISH        0xABCD
#define LINKCMD_READY_CANCEL_TRADE  0xBBCC
#define LINKCMD_START_TRADE         0xCCDD
#define LINKCMD_CONFIRM_FINISH      0xDCBA
#define LINKCMD_SET_MONS_TO_TRADE   0xDDDD
#define LINKCMD_SELECT_PARTNER_MON  0xDDDA
#define LINKCMD_PLAYER_CANCEL_TRADE 0xDDEE
#define LINKCMD_REQUEST_CANCEL      0xEEAA
#define LINKCMD_BOTH_CANCEL_TRADE   0xEEBB

static SOCKET sSock = INVALID_SOCKET;
static HANDLE sCom = INVALID_HANDLE_VALUE;
static unsigned char sSeq;
static int sMaster;
static int sRawDump;

#define SWAP_RECORD_SIZE 104

static char sPartyDir[260] = ".";
static unsigned char sReceivedParty[600];
static int sReceivedPairs;
static int sReceivedSelected = -1;

static void SaveReceivedParty(void)
{
    char path[600];
    unsigned char buf[608];
    FILE *f;

    if (sReceivedSelected < 0 || sReceivedPairs < 3)
        return;
    snprintf(path, sizeof(path), "%s/bot_received.bin", sPartyDir);
    memcpy(buf, "RCP1", 4);
    buf[4] = (unsigned char)(sReceivedSelected & 0xFF);
    buf[5] = (unsigned char)((sReceivedSelected >> 8) & 0xFF);
    buf[6] = 0;
    buf[7] = 0;
    memcpy(buf + 8, sReceivedParty, sizeof(sReceivedParty));
    f = fopen(path, "wb");
    if (f != NULL)
    {
        fwrite(buf, 1, sizeof(buf), f);
        fclose(f);
        printf("saved received party: %s (selected slot %d)\n", path, sReceivedSelected);
    }
}

/* A completed trade is queued for the GUI. The raw 100-byte PartyMon is kept
 * exactly as received; the GUI decodes it, replaces the bot's offered party
 * cell, and saves bot_party.txt. */
static void AppendTradeSwapRecord(int offeredSlot, int receivedSlot, const unsigned char *mon)
{
    char path[600];
    unsigned char rec[SWAP_RECORD_SIZE];
    FILE *f;

    if (offeredSlot < 0 || offeredSlot > 5 || receivedSlot < 0 || receivedSlot > 5 || mon == NULL)
        return;
    snprintf(path, sizeof(path), "%s/bot_trade_swaps.bin", sPartyDir);
    rec[0] = 'S';
    rec[1] = 'W';
    rec[2] = (unsigned char)offeredSlot;
    rec[3] = (unsigned char)receivedSlot;
    memcpy(rec + 4, mon, 100);
    f = fopen(path, "ab");
    if (f != NULL)
    {
        fwrite(rec, 1, sizeof(rec), f);
        fclose(f);
        printf("queued trade swap: bot slot %d <- player slot %d\n", offeredSlot, receivedSlot);
    }
    else
    {
        printf("failed to queue trade swap: %s\n", path);
    }
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Gen 3 Pokemon structures (kept in sync with include/pokemon.h)      */
/* ------------------------------------------------------------------ */

#pragma pack(push, 1)
typedef struct
{
    unsigned short species;
    unsigned short heldItem;
    unsigned int exp;
    unsigned char ppBonuses;
    unsigned char friendship;
    unsigned short filler;
} Sub0;

typedef struct
{
    unsigned short moves[4];
    unsigned char pp[4];
} Sub1;

typedef struct
{
    unsigned char hpEV, atkEV, defEV, speedEV, spAtkEV, spDefEV;
    unsigned char cool, beauty, cute, smart, tough, sheen;
} Sub2;

typedef struct
{
    unsigned char pokerus, metLocation;
    unsigned short metLevel:7, metGame:4, pokeball:4, otGender:1;
    unsigned int hpIV:5, atkIV:5, defIV:5, speedIV:5, spAtkIV:5, spDefIV:5, isEgg:1, abilityNum:1;
    unsigned int ribbons;
} Sub3;

typedef struct
{
    unsigned int personality;
    unsigned int otId;
    unsigned char nickname[10];
    unsigned char language;
    unsigned char flags; /* bit0 bad egg, bit1 has species, bit2 egg, bit3 blockBoxRS */
    unsigned char otName[7];
    unsigned char markings;
    unsigned short checksum;
    unsigned short unknown;
    unsigned char secure[48];
} BoxMon;

typedef struct
{
    BoxMon box;
    unsigned int status;
    unsigned char level;
    unsigned char mail;
    unsigned short hp, maxHP, attack, defense, speed, spAttack, spDefense;
} PartyMon;
#pragma pack(pop)

typedef char assert_sub0[(sizeof(Sub0) == 12) ? 1 : -1];
typedef char assert_sub1[(sizeof(Sub1) == 12) ? 1 : -1];
typedef char assert_sub2[(sizeof(Sub2) == 12) ? 1 : -1];
typedef char assert_sub3[(sizeof(Sub3) == 12) ? 1 : -1];
typedef char assert_box[(sizeof(BoxMon) == 80) ? 1 : -1];
typedef char assert_party[(sizeof(PartyMon) == 100) ? 1 : -1];

static const unsigned char sSubstructOrder[24][4] = {
    {0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 3, 1, 2}, {0, 2, 3, 1}, {0, 3, 2, 1},
    {1, 0, 2, 3}, {1, 0, 3, 2}, {2, 0, 1, 3}, {3, 0, 1, 2}, {2, 0, 3, 1}, {3, 0, 2, 1},
    {1, 2, 0, 3}, {1, 3, 0, 2}, {2, 1, 0, 3}, {3, 1, 0, 2}, {2, 3, 0, 1}, {3, 2, 0, 1},
    {1, 2, 3, 0}, {1, 3, 2, 0}, {2, 1, 3, 0}, {3, 1, 2, 0}, {2, 3, 1, 0}, {3, 2, 1, 0},
};

static const char *sNatureNames[25] = {
    "HARDY", "LONELY", "BRAVE", "ADAMANT", "NAUGHTY",
    "BOLD", "DOCILE", "RELAXED", "IMPISH", "LAX",
    "TIMID", "HASTY", "SERIOUS", "JOLLY", "NAIVE",
    "MODEST", "MILD", "QUIET", "BASHFUL", "RASH",
    "CALM", "GENTLE", "SASSY", "CAREFUL", "QUIRKY",
};

static int StrCaseEq(const char *a, const char *b)
{
    while (*a && *b)
    {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static const PokeSpeciesRow *FindSpecies(const char *name)
{
    int i, n;
    char *end;

    n = (int)strtol(name, &end, 10);
    if (*name >= '0' && *name <= '9' && *end == 0)
    {
        for (i = 0; i < POKE_SPECIES_COUNT; i++)
            if (gPokeSpecies[i].id == n)
                return &gPokeSpecies[i];
        return NULL;
    }
    for (i = 0; i < POKE_SPECIES_COUNT; i++)
        if (StrCaseEq(gPokeSpecies[i].ident, name) || StrCaseEq(gPokeSpecies[i].display, name))
            return &gPokeSpecies[i];
    return NULL;
}

static const PokeMoveRow *FindMove(const char *name)
{
    int i, n;
    char *end;

    n = (int)strtol(name, &end, 10);
    if (*name >= '0' && *name <= '9' && *end == 0)
    {
        for (i = 0; i < POKE_MOVE_COUNT; i++)
            if (gPokeMoves[i].id == n)
                return &gPokeMoves[i];
        return NULL;
    }
    for (i = 0; i < POKE_MOVE_COUNT; i++)
        if (StrCaseEq(gPokeMoves[i].ident, name))
            return &gPokeMoves[i];
    return NULL;
}

static unsigned char MovePP(unsigned short moveId)
{
    int i;

    for (i = 0; i < POKE_MOVE_COUNT; i++)
        if (gPokeMoves[i].id == moveId)
            return gPokeMoves[i].pp;
    return 0;
}

/* Encode ASCII into the Gen 3 (western) character set. 0xFF = EOS,
 * 0x00 = space. */
static void EncodeText(const char *src, unsigned char *dst, int dstLen)
{
    int i;

    for (i = 0; i < dstLen; i++)
        dst[i] = 0xFF;
    for (i = 0; i < dstLen - 1 && src[i] != 0; i++)
    {
        char c = src[i];
        unsigned char v = 0x00;

        if (c == ' ')
            v = 0x00;
        else if (c >= 'A' && c <= 'Z')
            v = (unsigned char)(0xBB + (c - 'A'));
        else if (c >= 'a' && c <= 'z')
            v = (unsigned char)(0xD5 + (c - 'a'));
        else if (c >= '0' && c <= '9')
            v = (unsigned char)(0xA1 + (c - '0'));
        else if (c == '.')
            v = 0xAD;
        else if (c == '-')
            v = 0xAE;
        else if (c == '!')
            v = 0xAB;
        else if (c == '?')
            v = 0xAC;
        dst[i] = v;
    }
}

static unsigned int ExpForLevel(unsigned char growth, int level)
{
    unsigned int n;
    unsigned int n2;
    unsigned int n3;

    /* The growth formulas are only valid from level 2: at level 1 the
     * medium-slow expression wraps to a huge value, and fast/fluctuating give
     * 0. The game's experience tables all store 1 for level 1. */
    if (level <= 1)
        return 1;
    if (level > 100)
        level = 100;
    n = (unsigned int)level;
    n2 = n * n;
    n3 = n2 * n;

    switch (growth)
    {
    case 1: /* erratic */
        if (level <= 50)
            return (100 - n) * n3 / 50;
        if (level <= 68)
            return (150 - n) * n3 / 100;
        if (level <= 98)
            return (((1911 - 10 * n) / 3) * n3) / 500;
        return (160 - n) * n3 / 100;
    case 2: /* fluctuating */
        if (level <= 15)
            return (((n + 1) / 3 + 24) * n3) / 50;
        if (level <= 36)
            return ((n + 14) * n3) / 50;
        return (((n / 2) + 32) * n3) / 50;
    case 3: /* medium slow */
        return (6 * n3) / 5 - 15 * n2 + 100 * n - 140;
    case 4: /* fast */
        return (4 * n3) / 5;
    case 5: /* slow */
        return (5 * n3) / 4;
    case 0:
    default: /* medium fast */
        return n3;
    }
}

static unsigned int FindPersonality(int nature, int shiny, unsigned int otId)
{
    unsigned int h;

    for (h = 0; h < 0x10000; h++)
    {
        unsigned int base = h << 16;
        unsigned int l;

        if (shiny)
        {
            unsigned int shininess = (h ^ (otId >> 16) ^ (otId & 0xFFFF)) & 0xFFFF;
            int s;

            for (s = 0; s < 8; s++)
            {
                l = shininess ^ (unsigned int)s;
                if (((base | l) % 25) == (unsigned int)nature)
                    return base | l;
            }
        }
        else
        {
            for (l = 0; l < 0x10000; l++)
            {
                unsigned int pid = base | l;
                unsigned int sv = ((pid >> 16) ^ (otId >> 16) ^ (pid & 0xFFFF) ^ (otId & 0xFFFF)) & 0xFFFF;

                if ((pid % 25) == (unsigned int)nature && sv >= 8)
                    return pid;
            }
        }
    }
    return 0;
}

static void BuildMon(PartyMon *mon, const PokeSpeciesRow *species, unsigned char level, int nature,
                     const unsigned char ivs[6], const unsigned char evs[6],
                     const unsigned short moves[4], unsigned short item, int shiny,
                     unsigned int otId, const char *otName, const char *nickname,
                     int ability, int friendship, int language, int otGender, int ball)
{
    Sub0 s0;
    Sub1 s1;
    Sub2 s2;
    Sub3 s3;
    unsigned char sub[4][12];
    unsigned int pid;
    unsigned int checksum = 0;
    int i, order;

    memset(mon, 0, sizeof(*mon));
    memset(&s0, 0, sizeof(s0));
    memset(&s1, 0, sizeof(s1));
    memset(&s2, 0, sizeof(s2));
    memset(&s3, 0, sizeof(s3));

    pid = FindPersonality(nature, shiny, otId);

    s0.species = species->id;
    s0.heldItem = item;
    s0.exp = ExpForLevel(species->growth, level);
    s0.ppBonuses = 0;
    s0.friendship = (unsigned char)(friendship < 0 ? 0 : friendship > 255 ? 255 : friendship);
    s0.filler = 0;

    for (i = 0; i < 4; i++)
    {
        s1.moves[i] = moves[i];
        s1.pp[i] = MovePP(moves[i]);
    }

    s2.hpEV = evs[0];
    s2.atkEV = evs[1];
    s2.defEV = evs[2];
    s2.speedEV = evs[3];
    s2.spAtkEV = evs[4];
    s2.spDefEV = evs[5];

    s3.pokerus = 0;
    s3.metLocation = 0;
    s3.metLevel = level;
    s3.metGame = 3;      /* VERSION_EMERALD */
    s3.pokeball = (unsigned short)(ball & 0xF);
    s3.otGender = (unsigned short)(otGender & 1);
    s3.hpIV = ivs[0];
    s3.atkIV = ivs[1];
    s3.defIV = ivs[2];
    s3.speedIV = ivs[3];
    s3.spAtkIV = ivs[4];
    s3.spDefIV = ivs[5];
    s3.isEgg = 0;
    s3.abilityNum = (unsigned int)(ability & 1);
    s3.ribbons = 0;

    memcpy(sub[0], &s0, 12);
    memcpy(sub[1], &s1, 12);
    memcpy(sub[2], &s2, 12);
    memcpy(sub[3], &s3, 12);

    order = pid % 24;
    for (i = 0; i < 4; i++)
        memcpy(mon->box.secure + 12 * sSubstructOrder[order][i], sub[i], 12);

    for (i = 0; i < 48; i += 2)
        checksum += (unsigned int)(mon->box.secure[i] | (mon->box.secure[i + 1] << 8));

    mon->box.personality = pid;
    mon->box.otId = otId;
    EncodeText(nickname != NULL && nickname[0] != 0 ? nickname : species->display,
               mon->box.nickname, sizeof(mon->box.nickname));
    mon->box.language = (unsigned char)(language < 1 || language > 7 || language == 6 ? 2 : language);
    mon->box.flags = 0x02; /* hasSpecies */
    EncodeText(otName != NULL && otName[0] != 0 ? otName : "AD",
               mon->box.otName, sizeof(mon->box.otName));
    mon->box.markings = 0;
    mon->box.checksum = (unsigned short)checksum;
    mon->box.unknown = 0;

    for (i = 0; i < 48; i += 4)
    {
        unsigned int word;

        memcpy(&word, mon->box.secure + i, 4);
        word ^= pid;
        word ^= otId;
        memcpy(mon->box.secure + i, &word, 4);
    }

    mon->status = 0;
    mon->level = level;
    mon->mail = 0;
    mon->hp = 0;
    mon->maxHP = 0;
    mon->attack = 0;
    mon->defense = 0;
    mon->speed = 0;
    mon->spAttack = 0;
    mon->spDefense = 0;
}

/* ------------------------------------------------------------------ */
/* Transport                                                            */
/* ------------------------------------------------------------------ */

static unsigned char Crc(const unsigned char *f)
{
    return (unsigned char)(f[0] ^ f[1] ^ f[2] ^ f[3] ^ f[4]);
}

static void WriteBytes(const unsigned char *buf, int len)
{
    DWORD written = 0;

    if (sCom != INVALID_HANDLE_VALUE)
        WriteFile(sCom, buf, len, &written, NULL);
    else if (sSock != INVALID_SOCKET)
        send(sSock, (const char *)buf, len, 0);
}

/* UART diagnostics. Windows reports framing/overrun/break errors through
 * ClearCommError; without this a bad wire and an application-side buffer
 * overflow look identical (just bad CRCs). */
static DWORD sComFrameErr;
static DWORD sComParityErr;
static DWORD sComOverrunErr;
static DWORD sComRxOverErr;
static DWORD sComBreakErr;
static DWORD sComLastErrCheck;
static DWORD sComLastErrReport;
static DWORD sComMaxInQue;
static int sComErrDirty;
static int sComErrReports;

static void CheckComErrors(void)
{
    COMSTAT st;
    DWORD err = 0;
    DWORD now = GetTickCount();

    if (sCom == INVALID_HANDLE_VALUE || now - sComLastErrCheck < 200)
        return;
    sComLastErrCheck = now;
    memset(&st, 0, sizeof(st));
    if (!ClearCommError(sCom, &err, &st))
        return;
    if (err & CE_FRAME)
        sComFrameErr++;
    if (err & CE_RXPARITY)
        sComParityErr++;
    if (err & CE_OVERRUN)
        sComOverrunErr++;
    if (err & CE_RXOVER)
        sComRxOverErr++;
    if (err & CE_BREAK)
        sComBreakErr++;
    if (err)
        sComErrDirty = 1;
    if (st.cbInQue > sComMaxInQue)
        sComMaxInQue = st.cbInQue;
    if (sComErrDirty && now - sComLastErrReport >= 1000 && sComErrReports < 30)
    {
        sComErrReports++;
        sComLastErrReport = now;
        sComErrDirty = 0;
        printf("COM stats: frame=%lu parity=%lu overrun=%lu rxover=%lu break=%lu maxInQue=%lu\n",
               (unsigned long)sComFrameErr, (unsigned long)sComParityErr,
               (unsigned long)sComOverrunErr, (unsigned long)sComRxOverErr,
               (unsigned long)sComBreakErr, (unsigned long)sComMaxInQue);
        fflush(stdout);
    }
}

static int ReadBytes(unsigned char *buf, int len, int timeoutMs)
{
    if (sCom != INVALID_HANDLE_VALUE)
    {
        DWORD gotTotal = 0;
        DWORD start = GetTickCount();

        CheckComErrors();
        while (gotTotal < (DWORD)len)
        {
            DWORD got = 0;

            if (!ReadFile(sCom, buf + gotTotal, (DWORD)len - gotTotal, &got, NULL))
                return (int)gotTotal;
            gotTotal += got;
            if (gotTotal >= (DWORD)len)
                break;
            if (GetTickCount() - start >= (DWORD)timeoutMs)
                break;
            Sleep(1);
        }
        return (int)gotTotal;
    }
    {
        fd_set set;
        struct timeval tv;
        int got = 0;

        while (got < len)
        {
            FD_ZERO(&set);
            FD_SET(sSock, &set);
            tv.tv_sec = 0;
            tv.tv_usec = timeoutMs * 1000;
            if (select(0, &set, NULL, NULL, &tv) <= 0)
                break;
            {
                int n = recv(sSock, (char *)buf + got, len - got, 0);
                if (n <= 0)
                    break;
                got += n;
            }
        }
        return got;
    }
}

/* The game sends A5 handshake frames only for a few VBlanks. A fixed 6-byte
 * reader stays permanently misaligned after one extra/lost UART byte (for
 * example on the ESP32 G5/G6 link) and then never sees those A5 frames even
 * though the PC/TCP path is reliable. Keep the byte stream, scan for a known
 * frame header with a valid CRC, and resynchronise. */
#define BOT_RX_BUFFER 512

static unsigned char sReadBuf[BOT_RX_BUFFER];
static int sReadLen;
static unsigned char sPushbackFrame[FRAME_LEN];
static int sPushbackValid;
static int sResyncLogCount;
static int sBadCrcLogCount;

static int FrameLooksValid(const unsigned char *f)
{
    if (f[5] != Crc(f))
        return 0;
    switch (f[0])
    {
    case 0x48: /* HELLO: bytes 1..4 are the serial, not flags */
        return 1;
    case 0xA5: /* link word */
    case 0x42: /* block start */
    case 0x44: /* block data */
    case 0x43: /* block end */
        return f[4] == 0;
    case 0x4C: /* control start: command 0..3 */
        return f[4] <= 3;
    case 0x4D: /* control data: payload index */
        return f[4] < 16;
    case 0x4E: /* control end */
        return f[4] == 0;
    default:
        return 0;
    }
}

static int ReadFrame(unsigned char *f, int timeoutMs)
{
    DWORD start = GetTickCount();

    if (sPushbackValid)
    {
        memcpy(f, sPushbackFrame, FRAME_LEN);
        sPushbackValid = 0;
        return 1;
    }
    for (;;)
    {
        int off;

        for (off = 0; off + FRAME_LEN <= sReadLen; off++)
        {
            if (FrameLooksValid(sReadBuf + off))
            {
                if (off > 0 && sResyncLogCount < 8)
                {
                    sResyncLogCount++;
                    printf("read resync: skipped %d byte(s) before frame type %02X\n",
                           off, sReadBuf[off]);
                    fflush(stdout);
                }
                memcpy(f, sReadBuf + off, FRAME_LEN);
                sReadLen -= off + FRAME_LEN;
                if (sReadLen > 0)
                    memmove(sReadBuf, sReadBuf + off + FRAME_LEN, sReadLen);
                return 1;
            }
            if (off == 0 && sBadCrcLogCount < 8)
            {
                unsigned char t = sReadBuf[0];
                if (t == 0x48 || t == 0xA5 || t == 0x42 || t == 0x43
                 || t == 0x44 || t == 0x4C || t == 0x4D || t == 0x4E)
                {
                    sBadCrcLogCount++;
                    printf("read bad CRC: type %02X bytes %02X %02X %02X %02X %02X %02X\n",
                           t, sReadBuf[0], sReadBuf[1], sReadBuf[2],
                           sReadBuf[3], sReadBuf[4], sReadBuf[5]);
                    fflush(stdout);
                }
            }
        }
        if (sReadLen > FRAME_LEN - 1)
        {
            memmove(sReadBuf, sReadBuf + sReadLen - (FRAME_LEN - 1), FRAME_LEN - 1);
            sReadLen = FRAME_LEN - 1;
        }
        {
            DWORD elapsed = GetTickCount() - start;
            int remain;
            int chunk;
            int n;

            if ((int)elapsed >= timeoutMs)
                return 0;
            remain = timeoutMs - (int)elapsed;
            if (remain > 5)
                remain = 5;
            if (remain < 1)
                remain = 1;
            chunk = (int)sizeof(sReadBuf) - sReadLen;
            if (chunk > 64)
                chunk = 64;
            n = ReadBytes(sReadBuf + sReadLen, chunk, remain);
            if (n > 0)
                sReadLen += n;
            else if ((int)(GetTickCount() - start) >= timeoutMs)
                return 0;
        }
    }
}

/* HELLO receiver with byte resynchronisation. The game can start sending
 * HELLO frames before the bot opens COM (the ESP32 starts its HelloTask at
 * boot), so the first byte seen by the bot may be in the middle of a frame.
 * A fixed 6-byte read would then stay misaligned forever; scan for 0x48 and
 * validate the CRC instead. */
static int ReadHelloFrame(unsigned char *f, int timeoutMs)
{
    unsigned char window[FRAME_LEN];
    int len = 0;

    for (;;)
    {
        unsigned char b;

        if (ReadBytes(&b, 1, timeoutMs) != 1)
            return 0;
        window[len++] = b;
        while (len == FRAME_LEN)
        {
            if (window[0] == 0x48 && window[5] == Crc(window))
            {
                memcpy(f, window, FRAME_LEN);
                return 1;
            }
            if (window[0] == 0xA5 && window[4] == 0 && window[5] == Crc(window))
            {
                static int a5Seen;
                if (a5Seen < 8)
                {
                    a5Seen++;
                    printf("waiting for HELLO: received A5 frame %02X %02X %02X %02X %02X %02X\n",
                           window[0], window[1], window[2], window[3], window[4], window[5]);
                    fflush(stdout);
                }
            }
            memmove(window, window + 1, FRAME_LEN - 1);
            len = FRAME_LEN - 1;
        }
    }
}

static void SendFrame(unsigned char type, unsigned short word)
{
    unsigned char f[FRAME_LEN] = { type, sSeq++, (unsigned char)(word & 0xFF),
                                   (unsigned char)(word >> 8), 0, 0 };

    f[5] = Crc(f);
    WriteBytes(f, sizeof(f));
}

static void SendHelloFrame(unsigned int serial)
{
    unsigned char hello[FRAME_LEN] = { 0x48, 0, 0, 0, 0, 0 };

    memcpy(&hello[1], &serial, 4);
    hello[5] = Crc(hello);
    WriteBytes(hello, sizeof(hello));
}

static void SendBlockFrame(const unsigned char *f)
{
    WriteBytes(f, FRAME_LEN);
    /* On the UART link the game repeats block frames; repeat ours too so the
     * game survives one lost/corrupted frame. TCP already delivers reliably. */
    if (sCom != INVALID_HANDLE_VALUE)
        WriteBytes(f, FRAME_LEN);
}

static void SendBlockBytes(const unsigned char *data, int len)
{
    unsigned char f[FRAME_LEN];
    int i;

    f[0] = 0x42; f[1] = sSeq++; f[2] = len & 0xFF; f[3] = (len >> 8) & 0xFF; f[4] = 0;
    f[5] = Crc(f); SendBlockFrame(f);
    for (i = 0; i < len; i += 2)
    {
        unsigned short w = data[i] | ((i + 1 < len ? data[i + 1] : 0) << 8);
        f[0] = 0x44; f[1] = sSeq++; f[2] = w & 0xFF; f[3] = w >> 8; f[4] = 0;
        f[5] = Crc(f); SendBlockFrame(f);
    }
    f[0] = 0x43; f[1] = sSeq++; f[2] = f[3] = f[4] = 0;
    f[5] = Crc(f); SendBlockFrame(f);
}

static int OpenTransport(int listenMode)
{
    const char *com = getenv("POKE_LINK_COM");

    if (com != NULL && com[0] != 0)
    {
        char path[64];
        DCB dcb;
        COMMTIMEOUTS to;

        snprintf(path, sizeof(path), "\\\\.\\%s", com);
        sCom = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           OPEN_EXISTING, 0, NULL);
        if (sCom == INVALID_HANDLE_VALUE)
        {
            printf("COM open failed: %s (error %lu)\n", com, (unsigned long)GetLastError());
            fflush(stdout);
            return 0;
        }
        printf("COM opened: %s at 57600 8N1\n", com);
        fflush(stdout);
        /* The default Windows buffers are small; the ESP32 sends duplicated
         * 200-byte blocks (~2.4 KB bursts). Enlarge both directions so a
         * short burst of logging/sending cannot overrun the receiver. */
        SetupComm(sCom, 65536, 65536);
        memset(&dcb, 0, sizeof(dcb));
        dcb.DCBlength = sizeof(dcb);
        GetCommState(sCom, &dcb);
        dcb.BaudRate = 57600;
        dcb.ByteSize = 8;
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fParity = FALSE;
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDsrSensitivity = FALSE;
        dcb.fOutX = FALSE;
        dcb.fInX = FALSE;
        dcb.fErrorChar = FALSE;
        dcb.fNull = FALSE;
        dcb.fAbortOnError = FALSE;
        if (!SetCommState(sCom, &dcb))
        {
            printf("COM SetCommState failed: %s (error %lu)\n", com, (unsigned long)GetLastError());
            fflush(stdout);
            return 0;
        }
        memset(&to, 0, sizeof(to));
        to.ReadTotalTimeoutConstant = 3;
        SetCommTimeouts(sCom, &to);
        /* Drop bytes left over from a previous session or from the game's
         * earlier HELLO attempts before parsing the new link stream. */
        PurgeComm(sCom, PURGE_RXCLEAR | PURGE_TXCLEAR);
        sComLastErrCheck = GetTickCount();
        sComLastErrReport = sComLastErrCheck;
        return 1;
    }

    {
        WSADATA wsa;
        struct sockaddr_in addr;
        SOCKET s;

        WSAStartup(MAKEWORD(2, 2), &wsa);
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(atoi(LINK_PORT));
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (listenMode)
        {
            SOCKET c;
            bind(s, (struct sockaddr *)&addr, sizeof(addr));
            listen(s, 1);
            printf("waiting on %s:%s ...\n", "127.0.0.1", LINK_PORT);
            c = accept(s, NULL, NULL);
            closesocket(s);
            if (c == INVALID_SOCKET)
                return 0;
            sSock = c;
        }
        else
        {
            int i;
            for (i = 0; i < 50; i++)
            {
                if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) == 0)
                    break;
                Sleep(100);
            }
            if (i == 50)
                return 0;
            sSock = s;
        }
        return 1;
    }
}

static int ParseByteList(const char *s, unsigned char *out, int count)
{
    int i;

    for (i = 0; i < count; i++)
    {
        char *end;
        long v = strtol(s, &end, 10);

        if (end == s || *end == 0 && i != count - 1)
            return 0;
        if (v < 0)
            v = 0;
        if (v > 255)
            v = 255;
        out[i] = (unsigned char)v;
        s = end;
        if (*s == ',' || *s == '/')
            s++;
    }
    return 1;
}


typedef struct
{
    char species[32];
    int level;
    char nature[16];
    unsigned char ivs[6], evs[6];
    char moves[64];
    unsigned short item;
    int shiny;
    char nick[16];
    char ot[8];
    unsigned int otId;
    int ability;
    int friendship;
    int language;
    int otGender;
    int ball;
} MonConfig;

static void InitMonConfig(MonConfig *c)
{
    int i;

    memset(c, 0, sizeof(*c));
    strcpy(c->species, "TREECKO");
    c->level = 50;
    strcpy(c->nature, "ADAMANT");
    for (i = 0; i < 6; i++)
        c->ivs[i] = 31;
    c->evs[0] = 252;
    c->evs[1] = 252;
    c->evs[2] = 4;
    strcpy(c->moves, "TACKLE");
    c->item = 0;
    c->shiny = 0;
    c->nick[0] = 0;
    strcpy(c->ot, "AD");
    c->otId = 0x12345678;
    c->ability = 0;
    c->friendship = 70;
    c->language = 2;
    c->otGender = 0;
    c->ball = 4;
}

static void ParseKeyValue(MonConfig *c, char *tok)
{
    char *eq = strchr(tok, '=');

    if (eq == NULL)
        return;
    *eq = 0;
    if (!strcmp(tok, "species"))
        snprintf(c->species, sizeof(c->species), "%s", eq + 1);
    else if (!strcmp(tok, "level"))
        c->level = atoi(eq + 1);
    else if (!strcmp(tok, "nature"))
        snprintf(c->nature, sizeof(c->nature), "%s", eq + 1);
    else if (!strcmp(tok, "ivs"))
        ParseByteList(eq + 1, c->ivs, 6);
    else if (!strcmp(tok, "evs"))
        ParseByteList(eq + 1, c->evs, 6);
    else if (!strcmp(tok, "moves"))
        snprintf(c->moves, sizeof(c->moves), "%s", eq + 1);
    else if (!strcmp(tok, "item"))
        c->item = (unsigned short)atoi(eq + 1);
    else if (!strcmp(tok, "shiny"))
        c->shiny = atoi(eq + 1);
    else if (!strcmp(tok, "nick"))
        snprintf(c->nick, sizeof(c->nick), "%s", eq + 1);
    else if (!strcmp(tok, "ot"))
        snprintf(c->ot, sizeof(c->ot), "%s", eq + 1);
    else if (!strcmp(tok, "otid") || !strcmp(tok, "ot-id"))
        c->otId = (unsigned int)strtoul(eq + 1, NULL, 0);
    else if (!strcmp(tok, "ability"))
        c->ability = atoi(eq + 1);
    else if (!strcmp(tok, "friendship"))
        c->friendship = atoi(eq + 1);
    else if (!strcmp(tok, "language"))
        c->language = atoi(eq + 1);
    else if (!strcmp(tok, "otgender") || !strcmp(tok, "ot-gender"))
        c->otGender = atoi(eq + 1);
    else if (!strcmp(tok, "ball"))
        c->ball = atoi(eq + 1);
}

static int BuildMonFromConfig(PartyMon *mon, const MonConfig *c, int slot)
{
    const PokeSpeciesRow *sp = FindSpecies(c->species);
    int nature = 3, m = 0, i, lvl;
    unsigned short moves[4] = { 0, 0, 0, 0 };
    char buf[64];
    const char *p = c->moves;

    if (sp == NULL)
    {
        printf("slot %d: unknown species '%s'\n", slot, c->species);
        return 0;
    }
    for (i = 0; i < 25; i++)
        if (StrCaseEq(sNatureNames[i], c->nature))
            nature = i;
    while (*p != 0 && m < 4)
    {
        int k = 0;

        while (*p != 0 && *p != ',' && k < (int)sizeof(buf) - 1)
            buf[k++] = *p++;
        buf[k] = 0;
        if (*p == ',')
            p++;
        if (k == 0)
            continue;
        {
            const PokeMoveRow *row = FindMove(buf);

            if (row != NULL)
                moves[m++] = row->id;
            else
                printf("slot %d: unknown move '%s'\n", slot, buf);
        }
    }
    lvl = c->level;
    if (lvl < 1)
        lvl = 1;
    if (lvl > 100)
        lvl = 100;
    BuildMon(mon, sp, (unsigned char)lvl, nature, c->ivs, c->evs, moves,
             c->item, c->shiny, c->otId, c->ot, c->nick,
             c->ability, c->friendship, c->language, c->otGender, c->ball);
    printf("slot %d: %s id=%u level=%d nature=%s shiny=%d moves=%u,%u,%u,%u item=%u ot=%s id=%08X nick=%s ability=%d friendship=%d\n",
           slot, sp->ident, sp->id, lvl, sNatureNames[nature], c->shiny,
           moves[0], moves[1], moves[2], moves[3], c->item, c->ot, c->otId,
           c->nick[0] ? c->nick : sp->display, c->ability, c->friendship);
    return 1;
}

static int LoadPartyFile(const char *path, MonConfig cfgs[6], int used[6])
{
    FILE *f = fopen(path, "r");
    char line[512];
    int any = 0;

    if (f == NULL)
    {
        printf("party file not found: %s\n", path);
        return 0;
    }
    while (fgets(line, sizeof(line), f) != NULL)
    {
        char *p = line;
        char *tok;
        MonConfig cfg;
        int slot = -1;

        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#')
            continue;
        InitMonConfig(&cfg);
        tok = strtok(p, " \t\r\n");
        while (tok != NULL)
        {
            if (strncmp(tok, "slot=", 5) == 0)
                slot = atoi(tok + 5);
            else
                ParseKeyValue(&cfg, tok);
            tok = strtok(NULL, " \t\r\n");
        }
        if (slot >= 0 && slot < 6)
        {
            cfgs[slot] = cfg;
            used[slot] = 1;
            any = 1;
        }
    }
    fclose(f);
    if (!any)
    {
        printf("party file has no valid slots: %s\n", path);
        return 0;
    }
    return 1;
}

static int ReadSlotOverride(const char *path, int fallback)
{
    FILE *f;
    int v;

    if (path == NULL || path[0] == 0)
        return fallback;
    f = fopen(path, "rb");
    if (f == NULL)
        return fallback;
    if (fscanf(f, "%d", &v) != 1 || v < 0 || v > 5)
        v = fallback;
    fclose(f);
    return v;
}

static void WriteSlotOverride(const char *path, int value)
{
    FILE *f;

    if (path == NULL || path[0] == 0)
        return;
    f = fopen(path, "wb");
    if (f == NULL)
    {
        printf("slot file write failed: %s\n", path);
        fflush(stdout);
    }
    else
    {
        fprintf(f, "%d\n", value);
        fclose(f);
    }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    int listenMode = 0;
    const char *speciesName = "TREECKO";
    int level = 50;
    const char *natureName = "ADAMANT";
    unsigned char ivs[6] = { 31, 31, 31, 31, 31, 31 };
    unsigned char evs[6] = { 252, 252, 4, 0, 0, 0 };
    const char *movesArg = "TACKLE";
    const char *otName = "AD";
    const char *nickName = NULL;
    unsigned int otId = 0x12345678;
    unsigned short item = 0;
    int shiny = 0;
    int slot = 0;
    const char *dumpPath = NULL;
    int selfTest = 0;
    int handshakeDone = 0;
    unsigned int serial = 0;
    const char *partyPath = NULL;
    const char *slotFile = NULL;
    int speciesSet = 0, levelSet = 0, natureSet = 0, ivsSet = 0, evsSet = 0;
    int movesSet = 0, itemSet = 0, shinySet = 0, otSet = 0, nickSet = 0, otidSet = 0;
    unsigned char frame[FRAME_LEN];
    int i;
    PartyMon party[6];
    MonConfig cfgs[6];
    int used[6];
    static unsigned char sParty[600];

    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--listen"))
            listenMode = 1;
        else if (!strcmp(argv[i], "--connect"))
            listenMode = 0;
        else if (!strcmp(argv[i], "--party") && i + 1 < argc)
            partyPath = argv[++i];
        else if (!strcmp(argv[i], "--species") && i + 1 < argc)
        {
            speciesName = argv[++i];
            speciesSet = 1;
        }
        else if (!strcmp(argv[i], "--level") && i + 1 < argc)
        {
            level = atoi(argv[++i]);
            levelSet = 1;
        }
        else if (!strcmp(argv[i], "--nature") && i + 1 < argc)
        {
            natureName = argv[++i];
            natureSet = 1;
        }
        else if (!strcmp(argv[i], "--ivs") && i + 1 < argc)
        {
            ParseByteList(argv[++i], ivs, 6);
            ivsSet = 1;
        }
        else if (!strcmp(argv[i], "--evs") && i + 1 < argc)
        {
            ParseByteList(argv[++i], evs, 6);
            evsSet = 1;
        }
        else if (!strcmp(argv[i], "--moves") && i + 1 < argc)
        {
            movesArg = argv[++i];
            movesSet = 1;
        }
        else if (!strcmp(argv[i], "--item") && i + 1 < argc)
        {
            item = (unsigned short)atoi(argv[++i]);
            itemSet = 1;
        }
        else if (!strcmp(argv[i], "--shiny"))
        {
            shiny = 1;
            shinySet = 1;
        }
        else if (!strcmp(argv[i], "--ot") && i + 1 < argc)
        {
            otName = argv[++i];
            otSet = 1;
        }
        else if (!strcmp(argv[i], "--nick") && i + 1 < argc)
        {
            nickName = argv[++i];
            nickSet = 1;
        }
        else if (!strcmp(argv[i], "--ot-id") && i + 1 < argc)
        {
            otId = (unsigned int)strtoul(argv[++i], NULL, 0);
            otidSet = 1;
        }
        else if (!strcmp(argv[i], "--slot") && i + 1 < argc)
            slot = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--slot-file") && i + 1 < argc)
            slotFile = argv[++i];
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dumpPath = argv[++i];
        else if (!strcmp(argv[i], "--selftest"))
            selfTest = 1;
        else if (!strcmp(argv[i], "--payload") && i + 1 < argc)
            i++; /* old option, ignored */
    }

    if (slot < 0 || slot > 5)
        slot = 0;
    if (partyPath != NULL)
    {
        const char *q;
        const char *slash = NULL;

        for (q = partyPath; *q != 0; q++)
        {
            if (*q == '\\' || *q == '/')
                slash = q;
        }
        if (slash != NULL)
        {
            size_t n = (size_t)(slash - partyPath);

            if (n >= sizeof(sPartyDir))
                n = sizeof(sPartyDir) - 1;
            memcpy(sPartyDir, partyPath, n);
            sPartyDir[n] = 0;
        }
    }
    for (i = 0; i < 6; i++)
        used[i] = 0;
    if (partyPath == NULL)
    {
        InitMonConfig(&cfgs[0]);
        used[0] = 1;
    }
    else
    {
        if (!LoadPartyFile(partyPath, cfgs, used))
        {
            printf("aborting: --party requires an existing, non-empty party file\n");
            return 1;
        }
    }
    if (!used[slot])
    {
        InitMonConfig(&cfgs[slot]);
        used[slot] = 1;
    }
    if (speciesSet)
        snprintf(cfgs[slot].species, sizeof(cfgs[slot].species), "%s", speciesName);
    if (levelSet)
        cfgs[slot].level = level;
    if (natureSet)
        snprintf(cfgs[slot].nature, sizeof(cfgs[slot].nature), "%s", natureName);
    if (ivsSet)
        memcpy(cfgs[slot].ivs, ivs, 6);
    if (evsSet)
        memcpy(cfgs[slot].evs, evs, 6);
    if (movesSet)
        snprintf(cfgs[slot].moves, sizeof(cfgs[slot].moves), "%s", movesArg);
    if (itemSet)
        cfgs[slot].item = item;
    if (shinySet)
        cfgs[slot].shiny = shiny;
    if (otSet)
        snprintf(cfgs[slot].ot, sizeof(cfgs[slot].ot), "%s", otName);
    if (otidSet)
        cfgs[slot].otId = otId;
    if (nickSet)
        snprintf(cfgs[slot].nick, sizeof(cfgs[slot].nick), "%s", nickName != NULL ? nickName : "");

    memset(party, 0, sizeof(party));
    for (i = 0; i < 6; i++)
        if (used[i])
            BuildMonFromConfig(&party[i], &cfgs[i], i);
    printf("trade slot %d: %s (%s)\n", slot, cfgs[slot].species,
           used[slot] ? "present" : "empty");
    memcpy(sParty, party, sizeof(sParty));
    if (dumpPath != NULL)
    {
        FILE *df = fopen(dumpPath, "wb");

        if (df != NULL)
        {
            fwrite(sParty, 1, sizeof(sParty), df);
            fclose(df);
            printf("dumped party: %s (%d bytes)\n", dumpPath, (int)sizeof(sParty));
        }
    }
    if (selfTest)
        return 0;

    if (!OpenTransport(listenMode))
    {
        printf("transport failed\n");
        return 1;
    }
    printf("transport up, handshake...\n");
    printf("bot build: wait-for-HELLO + resync + HELLO retry + 57600 + COM stats + party fail-fast + slot fallback + multi-trade re-handshake + handshake burst/COM purge/always-answer A5\n");
    fflush(stdout);

    /* HELLO(0x48) + serial, same as the game's port_link.c */
    {
        /* Always use the smallest serial so this bot is the link leader
         * (id 0). The trade protocol implemented here is the leader side; if
         * the random serial were larger than the game's, the game would become
         * the leader and neither side's trade-menu selection would complete. */
        for (i = 0; i < 200; i++)
        {
            /* Read first. The game's HelloTask sends HELLO and then waits;
             * if the bot sends first, the game can accept bot's HELLO and
             * stop sending before the bot has received the game's HELLO. */
            if (ReadHelloFrame(frame, 500))
            {
                unsigned int peer = 0;

                memcpy(&peer, &frame[1], 4);
                /* The game is waiting for our HELLO now. */
                SendHelloFrame(serial);
                sMaster = (serial < peer);
                printf("handshake: serial=%08X peer=%08X master=%d\n",
                       serial, peer, sMaster);
                fflush(stdout);
                handshakeDone = 1;
                break;
            }
        }
    }
    if (!handshakeDone)
    {
        printf("handshake failed: no HELLO from game (check COM port, G5/G6 wiring and that the game is in Cable Club)\n");
        fflush(stdout);
        return 1;
    }

    /* Link-layer handshake: master sends 0x8FFF, slave 0xB9A0. */
    printf("link handshake as %s\n", sMaster ? "master(0x8FFF)" : "slave(0xB9A0)");
    fflush(stdout);
    {
        DWORD lastHelloReply = GetTickCount();
        DWORD lastAnyFrame = GetTickCount();
        int helloReplyPrints = 0;

        for (i = 0; i < 3600; i++)
        {
            unsigned short peer;

            SendFrame(0xA5, sMaster ? 0x8FFF : 0xB9A0);
            if (!ReadFrame(frame, 100))
            {
                if (GetTickCount() - lastAnyFrame >= 5000)
                {
                    printf("handshake: no frames from game for 5s\n");
                    fflush(stdout);
                    lastAnyFrame = GetTickCount();
                }
                Sleep(16);
                continue;
            }
            lastAnyFrame = GetTickCount();
            if (frame[0] == 0x48)
            {
                /* The game is still sending HELLO, so it did not receive our
                 * previous HELLO (or the reply was lost). Answer it instead of
                 * ignoring it; otherwise both sides wait forever. */
                if (GetTickCount() - lastHelloReply >= 200)
                {
                    SendHelloFrame(serial);
                    lastHelloReply = GetTickCount();
                    if (helloReplyPrints < 4)
                    {
                        helloReplyPrints++;
                        printf("still waiting for A5: got HELLO from game, resending HELLO\n");
                        fflush(stdout);
                    }
                }
                Sleep(1);
                continue;
            }
            if (frame[0] == 0x42 || frame[0] == 0x44 || frame[0] == 0x43
             || frame[0] == 0x4C || frame[0] == 0x4D || frame[0] == 0x4E)
            {
                /* Block/control traffic only exists after the game's GBA
                 * link reached LINK_STATE_CONN_ESTABLISHED. Its few A5
                 * frames were missed, so do not keep waiting forever. */
                printf("game already in block/control mode (type %02X), skipping A5 wait\n",
                       frame[0]);
                fflush(stdout);
                memcpy(sPushbackFrame, frame, FRAME_LEN);
                sPushbackValid = 1;
                break;
            }
            if (frame[0] != 0xA5)
            {
                Sleep(1);
                continue;
            }
            peer = (unsigned short)(frame[2] | (frame[3] << 8));
            if (sRawDump < 12)
            {
                sRawDump++;
                printf("raw=%02X %02X %02X %02X %02X %02X word=%04X\n",
                       frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], peer);
                fflush(stdout);
            }
            if (peer == 0xB9A0 || peer == 0x8FFF)
            {
                int extra;

                printf("handshake word %04X seen, sending handshake burst\n", peer);
                fflush(stdout);
                /* The GBA link layer's DoHandshake requires two stable rounds
                 * (sHandshakePlayerCount must match on a second call), and the
                 * ESP32 link waits up to 30 ms per round for our word. A
                 * single extra frame can miss a round; send a short burst so
                 * the game has a peer word queued for several consecutive
                 * rounds. Frames left over after the link is established are
                 * drained by the block layer's A5 echo path. */
                for (extra = 0; extra < 8; extra++)
                    SendFrame(0xA5, sMaster ? 0x8FFF : 0xB9A0);
                break;
            }
            Sleep(1);
        }
        if (i == 3600)
        {
            printf("warning: no A5 handshake from game after timeout; entering block mode anyway\n");
            fflush(stdout);
        }
    }

    printf("block mode (Ctrl+C to stop)\n");
    fflush(stdout);
    {
        unsigned char blk[512];
        int blen = 0, active = 0;
        int expected = 0, lastDataSeq = -1, lastStartSeq = -1;
        int partyReq = 0;
        int gameSelectedSlot = -1;
        int offeredSlot = slot;
        int tradeDone = 0;
        DWORD lastA5Reply = 0;
        unsigned char zeros[220];

        memset(zeros, 0, sizeof(zeros));

        for (;;)
        {
            unsigned char f2[FRAME_LEN];

            if (!ReadFrame(f2, 100))
                continue;
            if (f2[0] == 0xA5)
            {
                unsigned short w = (unsigned short)(f2[2] | (f2[3] << 8));
                DWORD now = GetTickCount();

                /* Always answer GBA handshake words. The game restarts its
                 * link handshake after a trade or after the player leaves and
                 * re-enters the Cable Club, while this process is still in
                 * block mode. Waiting for an idle gap deadlocks: the game
                 * sends one A5 word per link round, and those frames
                 * themselves keep an idle timer from expiring. The game caps
                 * its own post-link A5 echoes (8 per 5 s), so answering every
                 * word does not create an endless ping-pong. */
                if (w == 0x0000 || w == 0xB9A0 || w == 0x8FFF)
                {
                    if (now - lastA5Reply >= 500)
                    {
                        printf("A5 handshake word=%04X, replying as %s\n", w,
                               sMaster ? "0x8FFF" : "0xB9A0");
                        fflush(stdout);
                    }
                    SendFrame(0xA5, sMaster ? 0x8FFF : 0xB9A0);
                    lastA5Reply = now;
                }
                continue;
            }
            if (f2[0] == 0x42)
            {
                if (!active || lastStartSeq != f2[1])
                {
                    blen = 0;
                    active = 1;
                    expected = f2[2] | (f2[3] << 8);
                    lastDataSeq = -1;
                    lastStartSeq = f2[1];
                }
            }
            else if (f2[0] == 0x44 && active)
            {
                if (lastDataSeq != f2[1])
                {
                    if (blen + 2 <= (int)sizeof(blk))
                    {
                        blk[blen++] = f2[2];
                        blk[blen++] = f2[3];
                    }
                    lastDataSeq = f2[1];
                }
            }
            else if (f2[0] == 0x43 && active)
            {
                active = 0;
                if (blen != expected)
                {
                    printf("block short expected=%d got=%d first=%04X\n", expected, blen,
                           blen >= 2 ? (blk[0] | (blk[1] << 8)) : 0);
                    fflush(stdout);
                    continue;
                }
                if (blen != 20)
                    printf("block len=%d first=%04X\n", blen,
                           blen >= 2 ? (blk[0] | (blk[1] << 8)) : 0);
                fflush(stdout);
                if (blen == 20)
                {
                    unsigned short lc = (unsigned short)(blk[0] | (blk[1] << 8));
                    unsigned short arg = (unsigned short)((blk[2] | (blk[3] << 8)) & 0xFF);
                    unsigned short rc = 0, ra = 0;
                    unsigned char out[20];
                    int reply = 1;

                    switch (lc)
                    {
                    case LINKCMD_SELECT_PARTNER_MON:
                        /* The player's game picks which of the bot's Pokémon
                         * the bot should offer. Keep the live slot file (and
                         * the CLI slot) in sync so the GUI, CLI and in-game
                         * selection all refer to the same offer. */
                        if (arg < 6)
                        {
                            gameSelectedSlot = (int)arg;
                            if (slotFile != NULL)
                                WriteSlotOverride(slotFile, gameSelectedSlot);
                            printf("game selected partner slot %d\n", gameSelectedSlot);
                            fflush(stdout);
                        }
                        reply = 0;
                        break;
                    case LINKCMD_READY_TO_TRADE:
                        rc = LINKCMD_SET_MONS_TO_TRADE;
                        {
                            int fileSlot = (slotFile != NULL)
                                ? ReadSlotOverride(slotFile, -1) : -1;

                            if (fileSlot >= 0)
                            {
                                /* The GUI's live slot file wins when it exists. */
                                ra = (unsigned short)fileSlot;
                            }
                            else if (gameSelectedSlot >= 0)
                            {
                                /* Missing slot file: use the in-game pick rather
                                 * than silently falling back to the CLI slot. */
                                ra = (unsigned short)gameSelectedSlot;
                            }
                            else
                            {
                                ra = (unsigned short)slot;
                            }
                            printf("offered slot %u (file=%d game=%d cli=%d)\n",
                                   (unsigned)ra, fileSlot, gameSelectedSlot, slot);
                            fflush(stdout);
                        }
                        offeredSlot = (int)ra;
                        tradeDone = 0;
                        sReceivedSelected = arg & 0xFF;
                        SaveReceivedParty();
                        break;
                    case LINKCMD_INIT_BLOCK:
                        rc = LINKCMD_START_TRADE;
                        break;
                    case LINKCMD_READY_FINISH:
                        rc = LINKCMD_CONFIRM_FINISH;
                        if (!tradeDone
                         && offeredSlot >= 0 && offeredSlot < 6
                         && sReceivedSelected >= 0 && sReceivedSelected < 6
                         && sReceivedPairs >= 3)
                        {
                            const unsigned char *incoming = sReceivedParty + sReceivedSelected * 100;

                            /* The player's mon now occupies the bot party slot
                             * that was just traded away. Future party blocks
                             * must serve the updated raw party data. */
                            memcpy(&party[offeredSlot], incoming, 100);
                            memcpy(sParty + offeredSlot * 100, incoming, 100);
                            used[offeredSlot] = 1;
                            AppendTradeSwapRecord(offeredSlot, sReceivedSelected, incoming);
                            tradeDone = 1;
                            printf("trade swap: bot slot %d now holds player slot %d's Pokemon\n",
                                   offeredSlot, sReceivedSelected);
                            fflush(stdout);
                        }
                        SaveReceivedParty();
                        break;
                    case LINKCMD_REQUEST_CANCEL:
                        rc = LINKCMD_BOTH_CANCEL_TRADE;
                        break;
                    case LINKCMD_READY_CANCEL_TRADE:
                        rc = LINKCMD_PLAYER_CANCEL_TRADE;
                        break;
                    default:
                        reply = 0;
                        break;
                    }
                    if (reply)
                    {
                        memset(out, 0, sizeof(out));
                        out[0] = rc & 0xFF;
                        out[1] = rc >> 8;
                        out[2] = ra & 0xFF;
                        out[3] = ra >> 8;
                        printf("leader reply %04X -> %04X arg=%u\n", lc, rc, ra);
                        fflush(stdout);
                        SendBlockBytes(out, 20);
                    }
                    else if (lc != LINKCMD_SELECT_PARTNER_MON)
                    {
                        /* SELECT_PARTNER_MON is intentionally one-way: the
                         * game's own loopback clears its block flag, and no
                         * reply is expected. Other unknown commands echo. */
                        printf("unknown cmd %04X arg=%u (echo)\n", lc, arg);
                        fflush(stdout);
                        SendBlockBytes(blk, blen);
                    }
                }
                else if (blen == 200)
                {
                    /* Party pairs are sent again every time the trade menu
                     * opens. Start a new batch after the previous three pairs
                     * so the saved received party reflects the latest party. */
                    if (sReceivedPairs >= 3)
                    {
                        sReceivedPairs = 0;
                        partyReq = 0;
                    }
                    if (sReceivedPairs < 3)
                    {
                        memcpy(sReceivedParty + sReceivedPairs * 200, blk, 200);
                        sReceivedPairs++;
                    }
                    SendBlockBytes(sParty + (partyReq % 3) * 200, 200);
                    partyReq++;
                }
                else if (blen == 100)
                {
                    SendBlockBytes(blk, blen); /* trainer card: echo */
                }
                else if (blen == 220 || blen == 40)
                {
                    SendBlockBytes(zeros, blen); /* empty mail / ribbons */
                }
                else
                {
                    SendBlockBytes(blk, blen);
                }
            }
        }
    }
    return 0;
}
