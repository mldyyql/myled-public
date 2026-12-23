#ifndef GUARD_PORT_MEM_H
#define GUARD_PORT_MEM_H

#include <stdint.h>

/*
 * Portable backing store for the GBA memory map. The game keeps writing the
 * same addresses (EWRAM/VRAM/PLTT/OAM/IO registers); on the ESP32 these are
 * plain buffers owned by the port instead of real GBA hardware.
 *
 * Sizes match the GBA:
 *   EWRAM 256 KiB, IWRAM 32 KiB, VRAM 96 KiB, palette 1 KiB, OAM 1 KiB,
 *   I/O registers 1 KiB.
 */

#define PORT_EWRAM_SIZE (256u * 1024u)
#define PORT_IWRAM_SIZE (32u * 1024u)
#define PORT_VRAM_SIZE  (96u * 1024u)
#define PORT_PLTT_SIZE  (1u * 1024u)
#define PORT_OAM_SIZE   (1u * 1024u)
#define PORT_REG_SIZE   (1u * 1024u)

/*
 * Backing arrays, not just getters: the game uses constructs such as
 * &REG_BG3HOFS in static initializers, so the port addresses must be
 * link-time constants. These arrays are the actual storage.
 */
extern uint8_t gPortEwram[PORT_EWRAM_SIZE];
extern uint8_t gPortIwram[PORT_IWRAM_SIZE];
extern uint8_t gPortVram[PORT_VRAM_SIZE];
extern uint8_t gPortPltt[PORT_PLTT_SIZE];
extern uint8_t gPortOam[PORT_OAM_SIZE];
extern uint8_t gPortRegs[PORT_REG_SIZE];

void PortMem_Init(void);

uint8_t *PortMem_GetEwram(void);
uint8_t *PortMem_GetIwram(void);
uint8_t *PortMem_GetVram(void);
uint8_t *PortMem_GetPltt(void);
uint8_t *PortMem_GetOam(void);
uint8_t *PortMem_GetRegs(void);

#endif /* GUARD_PORT_MEM_H */
