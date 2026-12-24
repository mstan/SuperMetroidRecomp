#include "sm_direct_missile.h"
#include "mod_hook.h"
#include "mods/sm_mod_support.h"
#include "runner_input.h"
#include "common_rtl.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

SmDirectMissileState g_sm_direct_missile;
static uint16_t word(const CpuState *cpu, unsigned a) {
  return (uint16_t)(cpu->ram[a] | cpu->ram[a+1] << 8);
}
static void set_word(CpuState *cpu, unsigned a, uint16_t v) {
  cpu->ram[a]=(uint8_t)v; cpu->ram[a+1]=(uint8_t)(v>>8);
}
/* The action is one feature unit (sm_mod_support.h): both observers plus
 * what the bracket assumes -- the grapple beam's inactive handler, whose
 * address it compares $0D32 with -- and the original RAM it writes. When the
 * unit goes off (an image edit changed one of them) an open bracket is
 * unwound at once: the selection, cancel flag and pad words it substituted are
 * restored before guest code resumes, so the HUD never keeps the forced
 * missile selection.
 *
 * Callee changes are tolerated on purpose, so nothing the bracket calls into
 * is declared beyond the two observer routines: between the observers the
 * game runs its OWN firing path (HudSelectionHandler_Normal's missile branch,
 * ammo/slot/cooldown checks, projectile spawn, HUD drawing), which a
 * changed image may rewrite. The bracket's contract with that code is
 * RAM-level only: selection $09D2 = 1 (missiles), cancel flag $0A04 = 0 and
 * the new-press word, i.e. exactly the state the player produces by
 * selecting missiles by hand and firing, and it restores the player's words
 * afterwards. Whatever the content's missile code does with that state is
 * what it does for a hand-selected missile, so its changes cannot make the
 * action wrong. What the bracket itself assumes is declared: the observer
 * sites' routines (certified own bytes), the inactive-grapple routine whose
 * address it compares $0D32 with, and the original RAM it writes. */
static bool g_direct_live;
static void DirectMissileUnwind(void) {
  SmDirectMissileState *s=&g_sm_direct_missile;
  if (s->active) {
    CpuState cpu={0}; cpu.ram=g_ram;
    set_word(&cpu,0x9D2,s->selection); set_word(&cpu,0xA04,s->cancel);
    set_word(&cpu,0x8F,s->new_keys); set_word(&cpu,0xE00,s->filtered);
  }
  s->active=0; s->pending=0;
}
static void DirectMissileUnitChanged(bool live, const char *reason) {
  (void)reason;
  if (!live) DirectMissileUnwind();
}
void SmDirectMissileReset(void) {
  memset(&g_sm_direct_missile,0,sizeof(g_sm_direct_missile));
  static const uint32_t kHooks[]={0x90DD3D,0x90DD5F};
  static const uint32_t kRoutines[]={0x9BC4F0};       /* GrappleBeamFunc_Inactive */
  static const SnesModRamRange kState[]={{0x7E008F,0x7E0090},{0x7E09D2,0x7E09D3},
      {0x7E0A04,0x7E0A05},{0x7E0E00,0x7E0E01}};
  SmModUnit unit={.name="direct missile action",.hooks=kHooks,.hook_count=2,
      .routines=kRoutines,.routine_count=1,.state=kState,.state_count=4,
      .live=&g_direct_live,.on_change=DirectMissileUnitChanged,
      .unwind_restored=DirectMissileUnwind};   /* the bracket is part of a snapshot */
  (void)SmModArmUnit(&unit);
}
bool SmDirectMissileLive(void) { return g_direct_live; }
int SmDirectMissileStateValid(const SmDirectMissileState *s) {
  return s->held<=1 && s->pending<=1 && s->active<=1 && (!s->active || s->selection<=6);
}
int SmDirectMissileInputsValid(uint32_t inputs) {
  /* This title declares one action. Player 2's same action remains isolated. */
  return !(inputs & 0x36000000u);
}
void SmDirectMissileFrame(uint32_t *inputs) {
  if (!SmDirectMissileInputsValid(*inputs)) {
    fprintf(stderr,"[sm-input] unsupported recorded game actions: %08x\n",(unsigned)*inputs);
    abort();
  }
  const unsigned held=(SnesInputSeat(*inputs,0)>>12)&1u;
  g_sm_direct_missile.pending=held && !g_sm_direct_missile.held;
  g_sm_direct_missile.held=(uint16_t)held;
  *inputs &= ~0x3f000000u; /* Recorded intent must never reach guest joypads. */
}
/* Normal firing already excludes morphing and unsuitable movement states.
 * The stock routine owns ammo, slots, cooldown, direction, sound and effects.
 * Its selected-item reads occur only within this bracket, before HUD drawing.
 * Preserve the bracket in execution snapshots if a scheduler yield occurs. */
uint32_t SmDirectMissileBeginHook(CpuState *cpu, uint32_t pc24) {
  (void)pc24;
  SmDirectMissileState *s=&g_sm_direct_missile;
  if (!g_direct_live || !s->pending || s->active || word(cpu,0x998)!=8 || word(cpu,0xA78) ||
      word(cpu,0xD32)!=0xC4F0 || !word(cpu,0x9C6)) return 0;
  s->pending=0; s->active=1;
  s->selection=word(cpu,0x9D2); s->cancel=word(cpu,0xA04);
  s->new_keys=word(cpu,0x8F); s->filtered=word(cpu,0xE00);
  set_word(cpu,0x9D2,1); set_word(cpu,0xA04,0);
  set_word(cpu,0x8F,(uint16_t)(s->new_keys|word(cpu,0x9B2)));
  return 0;
}
uint32_t SmDirectMissileEndHook(CpuState *cpu, uint32_t pc24) {
  (void)pc24;
  SmDirectMissileState *s=&g_sm_direct_missile;
  if (s->active) {
    set_word(cpu,0x9D2,s->selection); set_word(cpu,0xA04,s->cancel);
    set_word(cpu,0x8F,s->new_keys); set_word(cpu,0xE00,s->filtered);
    s->active=0;
  }
  return 0;
}
