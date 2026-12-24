#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Simulation geometry, distinct from the read-only renderer. */
enum { SM_ACTIVITY_EXTRA_MAX = 214, SM_ACTIVITY_PROFILE = 3 };
_Static_assert(SM_ACTIVITY_PROFILE < 4, "the netplay profile byte has two bits for it");
/* The extra margin in effect: the requested one while its feature unit is
 * live (sm_host_units.h), else 0. */
unsigned SmActivityExtra(void);
/* The margin the settings (or the netplay profile) request. */
unsigned SmActivityRequestedExtra(void);
/* Player-owned native slots and linked missile indices survive a continuous
 * room handoff; only their room-relative positions and emitted trails move. */
void SmActivityRebaseProjectiles(uint8_t ram[0x20000], int x, int y);
bool SmActivityExtraValid(unsigned extra);
void SmActivityRestore(unsigned extra);
bool SmActivityAugmentQueues(uint8_t *ram, unsigned extra);
bool SmActivityFilterQueues(uint8_t *ram,uint32_t simulation,uint32_t interaction);
/* Shared horizontal part of native AD70/ADE7. Their original vertical
 * branches still decide the result, including their distinct Y padding. */
bool SmActivityEnemyHorizontalVisible(const uint8_t *ram,unsigned index,unsigned extra,bool normal);
/* A sprite's nine-bit column wraps every 512 pixels. The game draws nothing
 * so far away, but an awake creature at the end of the widest view reaches
 * there. The column to store for one drawn at screen position origin by the
 * spritemap entry offset: unchanged, or out of sight where it would wrap. */
uint16_t SmActivitySpriteColumn(uint16_t origin,uint16_t offset,uint16_t column,unsigned extra);

#if defined(SNES_HAS_LOBBY_CLIENT) && defined(RECOMP_LAUNCHER)
#include "netplay/snes_netplay.h"
static inline bool SmActivityGeometryMutable(void) { return !snes_netplay_active(); }
#else
static inline bool SmActivityGeometryMutable(void) { return true; }
#endif

void SmActivityInitialize(void);
bool SmActivityFrameBegin(void);
struct SmViewport;
void SmActivityViewport(struct SmViewport *view);
bool SmActivityNetworkWide(void);
