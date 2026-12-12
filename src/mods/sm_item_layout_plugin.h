#pragma once
#include "mod_hook.h"
struct Interp816;
void SmItemLayoutEntry(struct Interp816 *cpu, uint8_t ram[0x20000]);
void SmItemLayoutReset(void);
uint32 SmItemLayoutHeaderHook(CpuState *cpu,uint32 pc);
