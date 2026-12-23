#ifdef PLATFORM_ESP32
#include "global.h"

/* Cries, battle animations, contest AI and multiboot data are linked from
 * esp32/data/*.o again (the app partition is large enough now). Only the
 * remaining multiboot program that is not used by the portable build stays
 * stubbed, if anything is needed here later. */

#endif
