#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "global.h"
#include "battle_bot.h"

#if defined(PLATFORM_WIN32) || defined(PLATFORM_SDL2)

#include "battle.h"
#include "cable_club.h"
#include "event_data.h"
#include "gba/io_reg.h"
#include "link.h"
#include "load_save.h"
#include "main.h"
#include "new_game.h"
#include "overworld.h"
#include "party_menu.h"
#include "pokemon.h"
#include "script.h"
#include "string_util.h"
#include "constants/cable_club.h"
#include "constants/global.h"

enum
{
    BOT_STATE_WAIT_FIELD,
    BOT_STATE_SETTLE,
    BOT_STATE_WAIT_LINKUP,
    BOT_STATE_LINKUP_DELAY,
    BOT_STATE_WAIT_BATTLE,
    BOT_STATE_BATTLE,
    BOT_STATE_DONE,
};

static bool8 sCheckedEnabled;
static bool8 sBotEnabled;
static u32 sBotState;
static u32 sBotDelay;
static u32 sBotFrames;
static u32 sInputCounter;
static bool8 sAutoInput;
static bool8 sBattleSeen;

bool32 BattleBot_IsEnabled(void)
{
    if (!sCheckedEnabled)
    {
        const char *env = getenv("POKE_BATTLE_BOT");

        sBotEnabled = env != NULL && env[0] != '\0' && strcmp(env, "0") != 0;
        sCheckedEnabled = TRUE;
    }
    return sBotEnabled;
}

static void BotLog(const char *msg)
{
    printf("[BOT] %s\n", msg);
    fflush(stdout);
}

static bool32 LoadBotParty(void)
{
    const char *path = getenv("POKE_BATTLE_BOT_PARTY");
    FILE *file;
    u8 buf[sizeof(gPlayerParty)];
    size_t size;
    u32 i;

    if (path == NULL || path[0] == '\0')
        path = "battle_bot_party.bin";
    if (sizeof(gPlayerParty) != 600)
    {
        printf("[BOT] unexpected Pokemon party size %u\n", (unsigned)sizeof(gPlayerParty));
        fflush(stdout);
        return FALSE;
    }

    file = fopen(path, "rb");
    if (file == NULL)
    {
        printf("[BOT] cannot open party file '%s'\n", path);
        fflush(stdout);
        return FALSE;
    }
    size = fread(buf, 1, sizeof(buf), file);
    fclose(file);
    if (size != sizeof(buf))
    {
        printf("[BOT] party file '%s' has %u bytes, expected %u\n",
               path, (unsigned)size, (unsigned)sizeof(buf));
        fflush(stdout);
        return FALSE;
    }

    memcpy(gPlayerParty, buf, sizeof(gPlayerParty));
    gPlayerPartyCount = CalculatePlayerPartyCount();
    if (gPlayerPartyCount == 0)
    {
        BotLog("party file contains no Pokemon");
        return FALSE;
    }
    for (i = 0; i < gPlayerPartyCount; i++)
        CalculateMonStats(&gPlayerParty[i]);
    SavePlayerParty();
    printf("[BOT] loaded party from '%s' (%u Pokemon)\n", path, gPlayerPartyCount);
    fflush(stdout);
    return TRUE;
}

static void SetBotTrainerIdentity(void)
{
    static const u8 sBotName[] = _("AD");

    StringCopy(gSaveBlock2Ptr->playerName, sBotName);
    SetTrainerId(PORT_BOT_TRAINER_ID, gSaveBlock2Ptr->playerTrainerId);
    gSaveBlock2Ptr->optionsTextSpeed = OPTIONS_TEXT_SPEED_FAST;
}

static void PrepareBotBattle(void)
{
    u32 i;

    if (!LoadBotParty())
    {
        BotLog("could not prepare battle party; stopping");
        sBotState = BOT_STATE_DONE;
        return;
    }

    SetBotTrainerIdentity();
    for (i = 0; i < ARRAY_COUNT(gSelectedOrderFromParty); i++)
        gSelectedOrderFromParty[i] = i + 1;

    gSpecialVar_0x8004 = USING_SINGLE_BATTLE;
    gSpecialVar_Result = LINKUP_ONGOING;
    LockPlayerFieldControls();
    BotLog("starting Cable Club single-battle linkup");
    CableClub_BotStartBattleLinkup();
    sBotState = BOT_STATE_WAIT_LINKUP;
}

void BattleBot_Update(void)
{
    if (!BattleBot_IsEnabled())
        return;

    sBotFrames++;
    switch (sBotState)
    {
    case BOT_STATE_WAIT_FIELD:
        if (gMain.callback2 == CB2_Overworld)
        {
            sBotDelay = 60;
            sBotState = BOT_STATE_SETTLE;
        }
        break;
    case BOT_STATE_SETTLE:
        if (sBotDelay != 0)
        {
            sBotDelay--;
            break;
        }
        PrepareBotBattle();
        break;
    case BOT_STATE_WAIT_LINKUP:
        if (CableClub_BotLinkupSucceeded())
        {
            BotLog("linkup succeeded; preparing to start battle");
            sBotDelay = 90;
            sBotState = BOT_STATE_LINKUP_DELAY;
        }
        else if (CableClub_BotLinkupFailed())
        {
            printf("[BOT] linkup failed code=%u\n", (unsigned)gSpecialVar_Result);
            fflush(stdout);
            sBotState = BOT_STATE_DONE;
        }
        else if ((sBotFrames % 600) == 0)
        {
            BotLog("waiting for Cable Club linkup");
        }
        break;
    case BOT_STATE_LINKUP_DELAY:
        if (sBotDelay != 0)
        {
            sBotDelay--;
            break;
        }
        BotLog("starting link battle");
        CableClub_BotStartWiredBattle();
        sBotState = BOT_STATE_WAIT_BATTLE;
        break;
    case BOT_STATE_WAIT_BATTLE:
        if (gMain.inBattle)
        {
            sAutoInput = TRUE;
            sBattleSeen = TRUE;
            sBotState = BOT_STATE_BATTLE;
            BotLog("battle started; automatic input enabled");
        }
        else if ((sBotFrames % 600) == 0)
        {
            BotLog("waiting for battle start");
        }
        break;
    case BOT_STATE_BATTLE:
        if (sBattleSeen && !gMain.inBattle)
        {
            sAutoInput = FALSE;
            printf("[BOT] battle finished outcome=%u\n", (unsigned)gBattleOutcome);
            fflush(stdout);
            sBotState = BOT_STATE_DONE;
        }
        break;
    default:
        break;
    }
}

u16 BattleBot_GetInput(void)
{
    if (sAutoInput && gMain.inBattle)
    {
        if ((sInputCounter++ % 4) == 0)
            return A_BUTTON;
    }
    return 0;
}

bool32 BattleBot_IsAutoBattleActive(void)
{
    return sAutoInput && gMain.inBattle;
}

#else

bool32 BattleBot_IsEnabled(void) { return FALSE; }
void BattleBot_Update(void) {}
u16 BattleBot_GetInput(void) { return 0; }
bool32 BattleBot_IsAutoBattleActive(void) { return FALSE; }

#endif
