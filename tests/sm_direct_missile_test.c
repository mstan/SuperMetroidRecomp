#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "sm_direct_missile.h"
#include "runner_input.h"
#include "mods/sm_mod_support.h"

/* The action is one feature unit (sm_mod_support.h): both firing observers,
 * the grapple routine it compares $0D32 with and the RAM it substitutes. Its
 * engine decision and unwinding are tested in sm_mod_units_test.c. */
static unsigned units;
static bool unit_live = true;
static void (*unit_changed)(bool, const char *);
static bool *unit_flag;
int SmModArmUnit(const SmModUnit *u) {
  assert(!strcmp(u->name,"direct missile action") && u->hook_count==2 && !u->operand_count);
  assert(u->hooks[0]==0x90DD3D && u->hooks[1]==0x90DD5F);
  assert(u->routine_count==1 && u->routines[0]==0x9BC4F0 && u->state_count==4 && u->live && u->on_change && u->unwind_restored);
  ++units; unit_flag=u->live; unit_changed=u->on_change;
  *u->live=unit_live; u->on_change(unit_live,unit_live ? "" : "test");
  return 0;
}
uint8 g_ram[0x20000];
extern uint32_t SmDirectMissileBeginHook(CpuState *,uint32_t);
extern uint32_t SmDirectMissileEndHook(CpuState *,uint32_t);
static void w(unsigned a,unsigned v) { g_ram[a]=(uint8_t)v;g_ram[a+1]=(uint8_t)(v>>8); }
static unsigned r(unsigned a) { return g_ram[a]|g_ram[a+1]<<8; }
int main(void) {
  CpuState cpu={0};cpu.ram=g_ram;
  /* Off (its checks fail on the loaded image): the observers never act. */
  unit_live=false;SmDirectMissileReset();assert(units==1 && !SmDirectMissileLive());
  unit_live=true;SmDirectMissileReset();assert(units==2 && SmDirectMissileLive());
  assert(SmDirectMissileInputsValid(0xC9FFFFFFu));
  assert(!SmDirectMissileInputsValid(1u<<25));
  assert(!SmDirectMissileInputsValid(1u<<29));
  /* Exhaustively retain both pad words and all three action bits per seat. */
  for (unsigned x=0;x<=SNES_INPUT_SEAT_MASK;++x) {
    uint32_t both=SnesInputPackSeat((uint16_t)x,0)|SnesInputPackSeat((uint16_t)(x^0x7fff),1)|(3u<<30);
    assert(SnesInputSeat(both,0)==x && SnesInputSeat(both,1)==(x^0x7fff));
    assert((both>>30)==3);
  }
  uint32_t in=SnesInputPackSeat(0x1000,1);
  SmDirectMissileFrame(&in);assert(!g_sm_direct_missile.pending && in==0);
  in=SnesInputPackSeat(0x1000,0)|0x123;
  SmDirectMissileFrame(&in);assert(in==0x123 && g_sm_direct_missile.pending);
  w(0x998,8);w(0xD32,0xC4F0);w(0x9C6,2);w(0x9D2,3);w(0xA04,3);
  w(0x9B2,0x40);w(0x8F,0x8000);w(0xE00,0x2000);
  SmDirectMissileBeginHook(&cpu,0x90DD3D);
  assert(g_sm_direct_missile.active && r(0x9D2)==1 && r(0xA04)==0 && r(0x8F)==0x8040);
  /* A mid-handler snapshot preserves the bracket; native ammo writes remain. */
  SmDirectMissileState snapshot=g_sm_direct_missile;
  assert(SmDirectMissileStateValid(&snapshot));w(0x9C6,1);
  memset(&g_sm_direct_missile,0,sizeof(g_sm_direct_missile));g_sm_direct_missile=snapshot;
  SmDirectMissileEndHook(&cpu,0x90DD5F);
  assert(!g_sm_direct_missile.active && r(0x9D2)==3 && r(0xA04)==3 && r(0x8F)==0x8000 && r(0xE00)==0x2000 && r(0x9C6)==1);
  in=SnesInputPackSeat(0x1000,0);SmDirectMissileFrame(&in);
  assert(!g_sm_direct_missile.pending); /* one native shot per physical press */
  in=0;SmDirectMissileFrame(&in);in=SnesInputPackSeat(0x1000,0);SmDirectMissileFrame(&in);
  w(0xA78,1);SmDirectMissileBeginHook(&cpu,0x90DD3D);assert(!g_sm_direct_missile.active);
  /* The unit going off mid-bracket (an image edit) unwinds the substitution
   * before guest code resumes; while off, a press does not fire. */
  w(0xA78,0);w(0x9D2,3);w(0xA04,3);w(0x8F,0x8000);w(0xE00,0x2000);
  in=0;SmDirectMissileFrame(&in);in=SnesInputPackSeat(0x1000,0);SmDirectMissileFrame(&in);
  SmDirectMissileBeginHook(&cpu,0x90DD3D);
  assert(g_sm_direct_missile.active && r(0x9D2)==1 && r(0xA04)==0);
  *unit_flag=false;unit_changed(false,"test");
  assert(!g_sm_direct_missile.active && r(0x9D2)==3 && r(0xA04)==3 && r(0x8F)==0x8000 && r(0xE00)==0x2000);
  in=0;SmDirectMissileFrame(&in);in=SnesInputPackSeat(0x1000,0);SmDirectMissileFrame(&in);
  SmDirectMissileBeginHook(&cpu,0x90DD3D);assert(!g_sm_direct_missile.active && r(0x9D2)==3);
  snapshot.active=2;assert(!SmDirectMissileStateValid(&snapshot));
  puts("direct missile: seat transport, edge, native firing bracket and snapshot continuation pass");
  return 0;
}
