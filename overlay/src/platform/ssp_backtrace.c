/*
 * Stack-protector failure hook for the portable PC build.
 *
 * GCC's -fstack-protector-all emits calls to __stack_chk_fail(); the default
 * one only prints "stack smashing detected" without a location. On Windows we
 * can capture the call stack ourselves, so we do that and print RVAs that can
 * be mapped with nm against the debug build.
 */

#if defined(PORTABLE) && !defined(PLATFORM_ESP32)

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#include "global.h"

void __stack_chk_fail(void)
{
    void *frames[40];
    unsigned short i, count;
    HMODULE base = GetModuleHandle(NULL);

    count = RtlCaptureStackBackTrace(0, 40, frames, NULL);
    {
        void *ra0 = __builtin_return_address(0);
        void *ra1 = __builtin_return_address(1);

        printf("STACKSMASH base=%p frames=%u ra0_rva=%08lX ra1_rva=%08lX\n",
               (void *)base, (unsigned)count,
               (unsigned long)((char *)ra0 - (char *)base),
               (unsigned long)((char *)ra1 - (char *)base));
    }
    for (i = 0; i < count; i++)
    {
        printf("  #%02u rva=%08lX\n", i,
               (unsigned long)((char *)frames[i] - (char *)base));
    }
    fflush(stdout);
    ExitProcess(4);
}

void __stack_chk_fail_local(void)
{
    __stack_chk_fail();
}

#endif
