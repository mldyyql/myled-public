#ifndef GUARD_PORT_ATTR_H
#define GUARD_PORT_ATTR_H

#ifdef PLATFORM_ESP32
#include "esp_attr.h"
#define PORT_BSS_ATTR EXT_RAM_BSS_ATTR
#else
#define PORT_BSS_ATTR
#endif

#endif
