#include "sm_room_collision.h"
#include "sm_video.h"
#include "sm_rooms.h"
#include "sm_room_art.h"
#include "sm_shot_view.h"
#include "sm_activity.h"
#include "mod_hook.h"
#include "common_rtl.h"
#include "mods/sm_spin_hazards.h"
#include <stdio.h>
/* The body dispatch PCs are shared with the elective screw-attack block
 * behavior. That callback applies this core room query before its own policy. */
static unsigned entity_phase;
/* The hooks are held by feature units (sm_host_units.c): connected rooms,
 * seamless doors and extra activity each hold all of theirs while their checks
 * hold on the loaded image, or none. Shared hooks (body dispatch, fire geyser)
 * stay held while any owner holds them, so every callback below gates on its
 * own unit's live state. No hook is armed here, and no frame is declined for a
 * feature that is off. */
static struct { SmEprojLoan loan;uint16_t tile;uint8_t bts;unsigned room,state; } suspended;
void SmRoomCollisionSuspend(void) {
  SmEprojLoan *loan=SmRoomsEprojLoan();
  entity_phase=0;suspended.loan=*loan;
  SmRoomCollisionEndSlope(g_ram);
  if (!loan->active) return;
  suspended.tile=(uint16_t)SmShotWord(g_ram,0x10002);suspended.bts=g_ram[0x16402];
  suspended.room=SmShotWord(g_ram,0x79b);suspended.state=SmShotWord(g_ram,0x7bb);
  uint16_t unused=0;(void)SmEprojEnd(g_ram,&unused,loan->horizontal,loan);
}
void SmRoomCollisionResume(void) {
  if (!suspended.loan.active) return;
  if (SmConnectedRoomsEnabled() && suspended.room==SmShotWord(g_ram,0x79b) &&
      suspended.state==SmShotWord(g_ram,0x7bb)) {
    *SmRoomsEprojLoan()=suspended.loan;
    SmEprojLend(g_ram,suspended.tile,suspended.bts,&suspended.loan);
  }
  suspended.loan.active=false;
}
uint32 SmRoomSolidEntryHook(CpuState *cpu,uint32 pc24) {
  if (SmSeamlessEnabled() && cpu->X<2048 && !(cpu->X&63) &&
      SmRoomsEntryFrameAir(cpu->ram,cpu->X/64)) return (pc24&0xff0000u)|0xa9e9;
  return 0;
}
uint32 SmRoomActivityHook(CpuState *cpu,uint32 pc24) {
  unsigned pc=pc24&65535,extra=SmActivityExtra();
  if (extra && cpu->_flag_N && SmActivityEnemyHorizontalVisible(cpu->ram,SmShotWord(cpu->ram,0xe54),extra,pc==0xadf5 || pc==0xae05)) {
    cpu->_flag_N=0;cpu->P&=(uint8_t)~0x80;
  }
  return 0;
}
uint32 SmSpriteColumnHook(CpuState *cpu,uint32 pc24) {
  (void)pc24;
  unsigned extra=SmActivityExtra();
  if (extra && !cpu->m_flag && !cpu->x_flag)
    cpu->A=SmActivitySpriteColumn(cpu_read16(cpu,0,(uint16)(cpu->D+0x14)),cpu_read16(cpu,cpu->DB,cpu->Y),cpu->A,extra);
  return 0;
}
uint32 SmRoomEntityHook(CpuState *cpu,uint32 pc24) {
  unsigned pc=pc24&0x7fffff;
  if (pc==0x069a6c || pc==0x069b01) {
    /* The two expanding rings test X before even computing Y. Keep the
     * original angular step, vertical limit, hit test and expiry list. */
    int extra=(int)SmActivityExtra(),x=(int16_t)cpu->A;
    if (extra && !cpu->m_flag && !cpu->x_flag && cpu->X<36 && !(cpu->X&1) &&
        SmRoomIs(SmShotWord(cpu->ram,0x79b),SM_ROLE_PHANTOON) &&
        x>=-extra && x<256+extra) return pc24+7;
    return 0;
  }
  if (pc==0x208fd4) {
    entity_phase=1;
    (void)SmRoomsFilterActiveQueues(cpu->ram); /* queues it does not understand stay the game's own */
  }
  else if (pc==0x068104) entity_phase=2;
  else if (pc==0x209168 || pc==0x20a391 || pc==0x068124) entity_phase=0;
  else if ((pc==0x068091 || pc==0x0680fe) && cpu->A<36 && !(cpu->A&1))
    SmRoomsEntityBorn(cpu->ram,cpu->ram,0,0,32+cpu->A/2,entity_phase);
  else if (pc==0x209419 && cpu->X<2048 && !(cpu->X&63))
    SmRoomsEntityBorn(cpu->ram,cpu->ram,0,0,cpu->X/64,entity_phase);
  else if ((pc==0x138070 || pc==0x1381d0) && cpu->X<20 && !(cpu->X&1))
    SmRoomsEntityBorn(cpu->ram,cpu->ram,0,0,50+cpu->X/2,3);
  else if (pc==0x068118 && cpu->X<36 && !(cpu->X&1) &&
      !(SmRoomsActiveRules(cpu->ram,32+cpu->X/2)&SM_ROOM_SIMULATES)) return (pc24&0xff0000u)|0x811e;
  return 0;
}
uint32 SmRoomInteractionHook(CpuState *cpu,uint32 pc24) {
  if ((pc24&0x7fffff)==0x20a07a && SmCombatSpinHazardsActive() &&
      SmSpinProtectsFireGeyser(cpu->ram)) return (pc24&0xff0000u)|0xa0b7;
  if (!SmConnectedRoomsEnabled()) return 0;
  unsigned pc=pc24&0xffff,index,slot,target;
  if (pc==0xa326) entity_phase=1; /* native PB death/drop children inherit their actor's spatial room */
  if ((pc24&0x7fffff)==0x068d5c) {
    index=cpu->X;if (index>=36 || (index&1)) return 0;
    slot=32+index/2;target=0x8d98; /* RTS after PHX/PHY cleanup; no prologue was executed */
  } else if ((pc24&0x7fffff)==0x06efea) {
    index=cpu->X;if (index>=36 || (index&1)) return 0;
    slot=32+index/2;target=0xf0aa; /* native PLY/PLX/RTS, after lifespan decrement */
  } else if (pc==0x9923 || pc==0x99f9) {
    index=cpu->X;if (index>=36 || (index&1)) return 0;
    slot=32+index/2;target=pc==0x9923 ? 0x996b : 0x9a59;
  } else {
    index=SmShotWord(cpu->ram,0xe54);if (index>=2048 || (index&63)) return 0;
    slot=index/64;
    target=pc==0xa326 ? 0xa391 : pc==0xa07a ? 0xa0b7 : pc==0x9a5a ? 0x9b7e : pc==0xa143 ? 0xa15e :
        pc==0x9b7f ? 0x9d16 : pc==0xa236 ? 0xa251 : 0x9d65;
  }
  return (SmRoomsActiveRules(cpu->ram,slot)&SM_ROOM_INTERACTS) ? 0 : (pc24&0xff0000u)|target;
}
static bool active_eproj_tile(void *context,const uint8_t source[0x20000],int x,int y,SmEprojTile *tile) {
  (void)context;return SmRoomsEprojTile(source,source,0,0,x,y,tile);
}
uint32 SmRoomEnemyBlockHook(CpuState *cpu,uint32 pc24) {
  if (!SmConnectedRoomsEnabled()) return 0;
  bool horizontal=(pc24&65535)==0xc845;uint16_t original=cpu->X,index=original;
  int result=SmRoomsEnemyBlock(cpu->ram,cpu->ram,0,0,horizontal,&index);cpu->X=index;
  if (result<0) {
    if (index!=original) cpu->A=(uint16_t)SmShotWord(cpu->ram,0x10002+index);
    return 0;
  }
  cpu->_flag_C=result!=0;cpu->_flag_N=(index&0x8000)!=0;cpu->_flag_Z=index==0;
  cpu->P=(uint8_t)((cpu->P&~0x83) | cpu->_flag_C | cpu->_flag_Z<<1 | cpu->_flag_N<<7);
  return (pc24&0xff0000u) | (horizontal ? 0xc858 : 0xc88c);
}
uint32 SmRoomEprojBlockHook(CpuState *cpu,uint32 pc24) {
  unsigned pc=pc24&65535;
  if (pc==0x8886 || pc==0x889e) {
    if (SmConnectedRoomsEnabled())
      SmEprojBegin(cpu->ram,&cpu->X,pc==0x8886,active_eproj_tile,NULL,SmRoomsEprojLoan());
  } else if (SmEprojEnd(cpu->ram,&cpu->X,pc==0x889d,SmRoomsEprojLoan())) {
    cpu->_flag_N=(cpu->X&0x8000)!=0;cpu->_flag_Z=cpu->X==0;
    cpu->P=(uint8_t)((cpu->P&~0x82) | cpu->_flag_Z<<1 | cpu->_flag_N<<7);
  }
  return 0;
}
uint32 SmRoomInsideDispatchHook(CpuState *cpu,uint32 pc24) {
  (void)pc24;
  if (SmSeamlessEnabled() && SmRoomCollisionInside(cpu->ram)>=0)
    cpu->X=0; /* native ordinary-air reaction: no foreign PLM/script execution */
  return 0;
}
uint32 SmRoomShotBoundsHook(CpuState *cpu,uint32 pc24) {
  if (!SmConnectedRoomsEnabled() || !SmRoomsShotsActive(cpu->ram)) return 0;
  /* The following block reaction resolves signed world cells. Keep the
   * cartridge's movement, radii, span loops, impacts and wave-beam rules. */
  unsigned pc=pc24&65535;
  cpu->_flag_N=pc==0xa3bb || pc==0xa44d ? 0 : 1;
  cpu->P=(uint8_t)((cpu->P&~0x80) | (cpu->_flag_N ? 0x80 : 0));
  return 0;
}
uint32 SmRoomShotDispatchHook(CpuState *cpu,uint32 pc24) {
  (void)pc24;
  if (SmConnectedRoomsEnabled() && SmRoomsShotsActive(cpu->ram) && cpu->X==18 &&
      SmRoomsShotDoorAir(cpu->ram,0,0,SmShotWord(cpu->ram,0xdc4))) cpu->X=0;
  return 0;
}
uint32 SmRoomShotBlockHook(CpuState *cpu,uint32 pc24) {
  if (!SmConnectedRoomsEnabled()) return 0;
  bool horizontal=(pc24&65535)==0xa1b5;
  uint16_t index=cpu->X;
  int result=SmRoomsShotBlock(cpu->ram,horizontal,&index);
  cpu->X=index;
  if (result<0) return 0;
  /* Match the native PLX/RTS result. Every caller consumes carry and the
   * native span counters, then overwrites A before using it again. */
  cpu->_flag_C=result!=0; cpu->_flag_N=(index&0x8000)!=0; cpu->_flag_Z=index==0;
  cpu->P=(uint8_t)((cpu->P&~0x83) | cpu->_flag_C | cpu->_flag_Z<<1 | cpu->_flag_N<<7);
  return (pc24&0xff0000u) | (horizontal ? 0xa1d5 : 0xa1f6);
}
