#ifndef GUARD_PORT_RESOURCES_H
#define GUARD_PORT_RESOURCES_H

#include <stdbool.h>
#include "gba/types.h"

bool PortResources_Init(void);
const u8 *PortResources_Get(const char *src, const char *ext, u32 *size);
bool PortResources_Read(const char *src, const char *ext, void *dst, u32 dstSize);
const char *PortResources_PackPath(void);

#endif
