#ifndef GUARD_TRADE_DEBUG_H
#define GUARD_TRADE_DEBUG_H

#include <stdio.h>

#define TRADE_DEBUG_LOG 0

#if TRADE_DEBUG_LOG
#define TDBG(fmt, ...) do { printf("[TDBG] id=%u " fmt "\n", (unsigned)GetMultiplayerId(), ##__VA_ARGS__); fflush(stdout); } while (0)
#else
#define TDBG(fmt, ...) ((void)0)
#endif

#endif /* GUARD_TRADE_DEBUG_H */
