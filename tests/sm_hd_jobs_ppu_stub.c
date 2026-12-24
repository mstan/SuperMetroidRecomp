/* Renderer tests link the engine's raster jobs (hd_jobs.c) without its PPU
 * (ppu.c), which owns the brightness rule switch the jobs read. */
#include "snes/ppu_brightness.h"
int g_ppu_brightness_truncate = 0; /* the default: hardware's rounding */
