#ifndef GUARD_BATTLE_BOT_H
#define GUARD_BATTLE_BOT_H

#include "global.h"

bool32 BattleBot_IsEnabled(void);
void BattleBot_Update(void);
u16 BattleBot_GetInput(void);
bool32 BattleBot_IsAutoBattleActive(void);

#endif // GUARD_BATTLE_BOT_H
