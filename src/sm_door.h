#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "mods/sm_world.h"
enum { SM_DOOR_SHUT, SM_DOOR_OPENING, SM_DOOR_OPEN, SM_DOOR_CLOSING };
/* Native SpawnDoorClosingPLM indexes 8F:E68A with the full direction.
 * Directions 0..3 have zero entries and no arrival cap; their cap X/Y
 * fields can be placeholders and must never become synthetic bubbles. */
static inline bool SmDoorHasArrivalCap(unsigned direction) {
  return direction>=4 && direction<8;
}
/* Big Pink's hidden tunnel has no bubble, but the paired entrance
 * in the hopper room has a gray kill-quota hatch at (30,6). Use it
 * for arrival and clearance only. The tunnel must stay unpaired for
 * shot mirroring, or its always-open phase would unlock the room. */
static inline bool SmDoorArrivalHatch(unsigned door,unsigned direction) {
  return SmDoorHasArrivalCap(direction) || (door==0x8e02 && direction==1);
}
static inline unsigned SmDoorWord(const uint8_t *p) { return p[0] | p[1]<<8; }
static inline bool SmDoorHeader(unsigned h) {
  /* The Bomb Torizo hatch has its own wait-for-Bombs closing list and
   * boss-bit pre-instruction. It uses the same primary/closing header layout. */
  return h==0xbaf4 || h==0xc83e || (h>=0xc842 && h<=0xc8b4 && !((h-0xc842)%6)) ||
      (h>=0xc8ba && h<=0xc8c6 && !((h-0xc8ba)%4));
}
static inline unsigned SmDoorPhase(SmWorldRead read,void *context,const uint8_t *ram,unsigned x,unsigned y) {
  unsigned w=SmDoorWord(ram+0x7a5),h=SmDoorWord(ram+0x7a7);
  if (x>=w || y>=h || (uint64_t)w*h>0x3200) return SM_DOOR_SHUT;
  unsigned block=2*(y*w+x);
  for (unsigned i=0; i<40; ++i) if (SmDoorWord(ram+0x1c87+2*i)==block) {
    unsigned header=SmDoorWord(ram+0x1c37+2*i);
    if (header==0xbaf4) {
      unsigned instruction=SmDoorWord(ram+0x1d27+2*i);
      if (instruction>=0xba4c && instruction<0xba7f) return SM_DOOR_CLOSING;
    }
    if (header>=0xc8ba && header<=0xc8c6 && !((header-0xc8ba)%4)) return SM_DOOR_CLOSING;
    if (header>=0xc842 && header<=0xc8b4 && !((header-0xc842)%6)) {
      uint32_t p=0x840000u+header;
      unsigned primary=read(context,p+2) | read(context,p+3)<<8;
      unsigned closing=read(context,p+4) | read(context,p+5)<<8;
      unsigned instruction=SmDoorWord(ram+0x1d27+2*i);
      if (header<0xc8a2 ? instruction>=closing && instruction<primary :
          instruction>=closing && instruction<closing+28) return SM_DOOR_CLOSING;
    }
    if ((header>=0xc8a2 && header<=0xc8b4 && !((header-0xc8a2)%6)) ||
        (header>=0xc842 && header<0xc8a2 && SmDoorWord(ram+0x1cd7+2*i)==0x8aa6)) return SM_DOOR_OPENING;
  }
  unsigned type=SmDoorWord(ram+0x10002+block)>>12;
  return type==0 || type==4 ? SM_DOOR_OPEN : SM_DOOR_SHUT;
}
typedef struct SmDoorOneWay { unsigned x,y,back_x,back_y,orientation; } SmDoorOneWay;
/* An authored permanent grey cap can have its reverse blue face in the same
 * allocation (the Etecoon return is one). Require the native two-column
 * trigger frame, not just two nearby cap-looking tiles. */
static inline bool SmDoorOneWayAt(SmWorldRead read,void *context,const uint8_t *ram,
    unsigned entry,SmDoorOneWay *out) {
  unsigned header=read(context,0x8f0000u+entry)|(unsigned)read(context,0x8f0001u+entry)<<8;
  if (header<0xc842 || header>0xc854 || (header-0xc842)%6) return false;
  unsigned argument=read(context,0x8f0004u+entry)|(unsigned)read(context,0x8f0005u+entry)<<8;
  unsigned selector=((argument>>8)&0x7c)>>1;
  unsigned pre=read(context,0x84be4bu+selector)|(unsigned)read(context,0x84be4cu+selector)<<8;
  if (pre!=0xbe1c) return false; /* Native PlayDudSound: no unlocking condition. */
  unsigned x=read(context,0x8f0002u+entry),y=read(context,0x8f0003u+entry),orientation=(header-0xc842)/6;
  int dx=orientation==0 ? 1 : orientation==1 ? -1 : 0;
  int dy=orientation==2 ? 1 : orientation==3 ? -1 : 0;
  unsigned w=SmDoorWord(ram+0x7a5),h=SmDoorWord(ram+0x7a7);
  int bx=(int)x+3*dx,by=(int)y+3*dy;
  if (!w || !h || (uint64_t)w*h>0x3200 || bx<0 || by<0 ||
      x+(orientation>=2 ? 3u : 0u)>=w || y+(orientation<2 ? 3u : 0u)>=h ||
      (unsigned)bx+(orientation>=2 ? 3u : 0u)>=w || (unsigned)by+(orientation<2 ? 3u : 0u)>=h) return false;
  for (unsigned i=1;i<=2;++i) {
    unsigned at=2*((y+i*dy)*w+x+i*dx);
    if ((SmDoorWord(ram+0x10002+at)>>12)!=9) return false;
  }
  *out=(SmDoorOneWay){x,y,(unsigned)bx,(unsigned)by,orientation};return true;
}
static inline bool SmDoorOnDisabledSide(const SmDoorOneWay *door,int x,int y) {
  unsigned d=door->orientation;
  return d==0 ? x<((int)door->x+2)*16 : d==1 ? x>=((int)door->x-1)*16 :
      d==2 ? y<((int)door->y+2)*16 : y>=((int)door->y-1)*16;
}
static inline bool SmDoorBlockedBack(SmWorldRead read,void *context,const uint8_t *ram,
    int player_x,int player_y,unsigned x,unsigned y) {
  unsigned state=SmDoorWord(ram+0x7bb);
  unsigned cursor=read(context,0x8f0014u+state)|(unsigned)read(context,0x8f0015u+state)<<8;
  for (unsigned i=0;(cursor&0x8000) && i<256;++i,cursor+=6) {
    if (!(read(context,0x8f0000u+cursor)|read(context,0x8f0001u+cursor))) break;
    SmDoorOneWay door;
    if (!SmDoorOneWayAt(read,context,ram,cursor,&door) || !SmDoorOnDisabledSide(&door,player_x,player_y)) continue;
    if (door.orientation<2 ? x==door.back_x && y>=door.back_y && y<door.back_y+4 :
        y==door.back_y && x>=door.back_x && x<door.back_x+4) return true;
  }
  return false;
}
/* Called only on renderer-owned frame copies. Collision, native PLMs and
 * progression retain the original one-way contract. Each face shows the
 * availability of the side the player currently occupies. */
static inline void SmDoorMirrorView(SmWorldRead read,void *context,uint8_t *ram,int player_x,int player_y) {
  unsigned state=SmDoorWord(ram+0x7bb),w=SmDoorWord(ram+0x7a5);
  unsigned cursor=read(context,0x8f0014u+state)|(unsigned)read(context,0x8f0015u+state)<<8;
  for (unsigned n=0;(cursor&0x8000) && n<256;++n,cursor+=6) {
    if (!(read(context,0x8f0000u+cursor)|read(context,0x8f0001u+cursor))) break;
    SmDoorOneWay door;if (!SmDoorOneWayAt(read,context,ram,cursor,&door)) continue;
    bool disabled=SmDoorOnDisabledSide(&door,player_x,player_y);
    unsigned sx=disabled ? door.x : door.back_x,sy=disabled ? door.y : door.back_y;
    unsigned tx=disabled ? door.back_x : door.x,ty=disabled ? door.back_y : door.y;
    for (unsigned i=0;i<4;++i) {
      unsigned step=door.orientation<2 ? i*w : i;
      unsigned source=SmDoorWord(ram+0x10002+2*(sy*w+sx+step));
      unsigned value=source==0x00ff ? source : source^(door.orientation<2 ? 0x400 : 0x800);
      unsigned at=0x10002+2*(ty*w+tx+step);ram[at]=(uint8_t)value;ram[at+1]=(uint8_t)(value>>8);
    }
  }
}
/* Body-only policy after the native weapon/quota handler starts opening.
 * Resolve native extension blocks, and admit only actual door-cap BTS values.
 * Closed, closing, ordinary shot blocks and trigger cells keep their policy. */
static inline bool SmDoorOpeningBodyClear(SmWorldRead read,void *context,const uint8_t *ram,int x,int y) {
  unsigned w=SmDoorWord(ram+0x7a5),h=SmDoorWord(ram+0x7a7);
  if ((uint64_t)w*h>0x3200) return false;
  for (unsigned i=0;i<16;++i) {
    if (x<0 || y<0 || (unsigned)x>=w || (unsigned)y>=h) return false;
    unsigned index=(unsigned)y*w+(unsigned)x;
    unsigned type=SmDoorWord(ram+0x10002+2*index)>>12;
    int bts=(int8_t)ram[0x16402+index];
    if (type==5 && bts) { x+=bts;continue; }
    if (type==13 && bts) { y+=bts;continue; }
    if (type!=8 && type!=12) return false;
    if (type==12 && (bts<0x40 || bts>0x44)) return false;
    /* Draw commands replace the extension types with solid animation tiles,
     * retaining FF/FE/FD BTS. The live PLM owns its four-cell cap, so those
     * cells must be admitted along with the anchor. */
    for (unsigned slot=0;slot<40;++slot) {
      unsigned header=SmDoorWord(ram+0x1c37+2*slot);
      if (header<0xc842 || header>0xc8b4 || (header-0xc842)%6) continue;
      unsigned block=SmDoorWord(ram+0x1c87+2*slot);
      if (block&1) continue;
      unsigned anchor=block/2,ax=anchor%w,ay=anchor/w,orientation=((header-0xc842)/6)%4;
      bool span=orientation<2 ? (unsigned)x==ax && (unsigned)y>=ay && (unsigned)y<ay+4 :
          (unsigned)y==ay && (unsigned)x>=ax && (unsigned)x<ax+4;
      if (span && SmDoorPhase(read,context,ram,ax,ay)==SM_DOOR_OPENING) return true;
    }
    return false;
  }
  return false;
}
