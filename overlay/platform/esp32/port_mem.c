#include "port_mem.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "port_attr.h"
#define PORT_MEM_PSRAM_ATTR PORT_BSS_ATTR
#else
#define PORT_MEM_PSRAM_ATTR
#endif

/*
 * EWRAM is the big one (the original game is at ~95% of its 256 KiB limit),
 * so put it in PSRAM on the ESP32-S3. VRAM is read constantly by the PPU and
 * stays in internal SRAM. The small regions stay internal too.
 */
PORT_MEM_PSRAM_ATTR uint8_t gPortEwram[PORT_EWRAM_SIZE] __attribute__((aligned(8)));
PORT_BSS_ATTR uint8_t gPortIwram[PORT_IWRAM_SIZE] __attribute__((aligned(8)));
PORT_BSS_ATTR uint8_t gPortVram[PORT_VRAM_SIZE] __attribute__((aligned(8)));
uint8_t gPortPltt[PORT_PLTT_SIZE] __attribute__((aligned(8)));
uint8_t gPortOam[PORT_OAM_SIZE] __attribute__((aligned(8)));
uint8_t gPortRegs[PORT_REG_SIZE] __attribute__((aligned(8)));

void PortMem_Init(void)
{
    memset(gPortEwram, 0, sizeof(gPortEwram));
    memset(gPortIwram, 0, sizeof(gPortIwram));
    memset(gPortVram, 0, sizeof(gPortVram));
    memset(gPortPltt, 0, sizeof(gPortPltt));
    memset(gPortOam, 0, sizeof(gPortOam));
    memset(gPortRegs, 0, sizeof(gPortRegs));
}

uint8_t *PortMem_GetEwram(void) { return gPortEwram; }
uint8_t *PortMem_GetIwram(void) { return gPortIwram; }
uint8_t *PortMem_GetVram(void)  { return gPortVram; }
uint8_t *PortMem_GetPltt(void)  { return gPortPltt; }
uint8_t *PortMem_GetOam(void)   { return gPortOam; }
uint8_t *PortMem_GetRegs(void)  { return gPortRegs; }
