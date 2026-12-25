#pragma once
/* What a room's level holds at a point, as far as the rooms around it are
 * concerned: nothing, rock that no passage of the room touches, or something
 * the player can see there.
 *
 * Room allocations are rectangles of whole screens and may overlap: the room
 * behind a door in the middle of another room lies on screens that room never
 * uses. The original fills most of those with block $83FF, whose picture is
 * never meant to be seen, and a few with ordinary rock; other content uses
 * rock throughout. A neighbour shows over either. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef enum SmRoomCover {   /* the first of two rooms' covers is shown */
  SM_COVER_SEEN,   /* the room itself: air, objects, slopes, wall faces */
  SM_COVER_WALL,   /* solid all around: seen from no passage of this room */
  SM_COVER_FILLER, /* the same, and the picture its unused screens repeat */
  SM_COVER_NONE    /* outside the level, or the original's $83FF */
} SmRoomCover;
typedef struct SmRoomRock {
  uint64_t cells[256][4];   /* one bit per block */
  uint32_t filler[32];      /* one bit per block picture */
  uint16_t screens[16];     /* bit x of [y]: rock and nothing else */
  bool any;
} SmRoomRock;

static inline unsigned SmRoomCoverWord(const uint8_t *ram, unsigned at) { return ram[at] | (unsigned)ram[at+1]<<8; }
/* Rock is a solid block with only solid blocks (or door triggers, which lead
 * out of the room) around it, or any block of a screen that repeats one 2x2
 * pattern of solid blocks. Some unused screens are filled with a picture on
 * passable blocks: a pattern counts then too, unless it is the empty block.
 * A passable block (types 0 and 2) with the picture of such a screen looks
 * like rock and is taken for it anywhere in the room. */
static inline void SmRoomRockFind(const uint8_t *ram, SmRoomRock *out) {
  out->any=false;memset(out->screens,0,sizeof(out->screens));memset(out->filler,0,sizeof(out->filler));
  unsigned w=SmRoomCoverWord(ram,0x7a5),h=SmRoomCoverWord(ram,0x7a7);
  if (!w || !h || (w&15) || (h&15) || w>256 || h>256 || (uint64_t)w*h>0x3200) return;
  const uint8_t *level=ram+0x10002,*pictures=ram+0xa000,*empty=pictures+8*0xff;
  uint16_t filled[16]={0};uint32_t *filler=out->filler;
  for (unsigned sy=0; sy<h/16; ++sy) for (unsigned sx=0; sx<w/16; ++sx) {
    const uint8_t *top=level+2*(sy*16*w+sx*16);bool same=true;
    for (unsigned i=0; same && i<4; ++i) {
      unsigned block=SmRoomCoverWord(top,2*((i>>1)*w+(i&1)));
      same=(block>>12)==8 || (!(block>>12) && memcmp(pictures+8*(block&1023),empty,8));
    }
    for (unsigned y=0; same && y<16; ++y) for (unsigned x=0; x<16; ++x)
      if (SmRoomCoverWord(top,2*(y*w+x))!=SmRoomCoverWord(top,2*((y&1)*w+(x&1)))) { same=false;break; }
    if (!same) continue;
    filled[sy]|=(uint16_t)(1u<<sx);
    for (unsigned i=0; i<4; ++i) {
      unsigned block=SmRoomCoverWord(top,2*((i>>1)*w+(i&1)));
      filler[(block&1023)/32]|=1u<<(block%32);
    }
  }
  /* solid[y+1], widened: the block, the one before and the one after it */
  static uint64_t solid[258][4],wide[258][4];
  memset(solid,255,sizeof(solid[0])*(h+2));
  for (unsigned y=0; y<h; ++y) for (unsigned x=0; x<w; ++x) {
    unsigned block=SmRoomCoverWord(level,2*(y*w+x)),type=block>>12;
    if (type!=8 && type!=9 && !(!(type&~2u) && (filler[(block&1023)/32]&(1u<<(block%32)))))
      solid[y+1][x/64]&=~((uint64_t)1<<(x%64));
  }
  for (unsigned y=0; y<h+2; ++y) for (unsigned i=0; i<4; ++i)
    wide[y][i]=solid[y][i] & (solid[y][i]<<1 | (i ? solid[y][i-1]>>63 : 1)) &
        (solid[y][i]>>1 | (i<3 ? solid[y][i+1]<<63 : (uint64_t)1<<63));
  for (unsigned y=0; y<h; ++y) {
    for (unsigned i=0; i<4; ++i) out->cells[y][i]=wide[y][i] & wide[y+1][i] & wide[y+2][i];
    for (unsigned x=0; x<w; ++x) {
      unsigned block=SmRoomCoverWord(level,2*(y*w+x));uint64_t bit=(uint64_t)1<<(x%64);
      if ((block>>12)==9) out->cells[y][x/64]&=~bit;
      else if ((filled[y/16]&(1u<<(x/16))) ||
          (!((block>>12)&~2u) && (filler[(block&1023)/32]&(1u<<(block%32))))) out->cells[y][x/64]|=bit;
    }
  }
  out->any=true;
  for (unsigned sy=0; sy<h/16; ++sy) for (unsigned sx=0; sx<w/16; ++sx) {
    bool all=true;
    for (unsigned y=0; all && y<16; ++y) all=((out->cells[sy*16+y][sx/4]>>(16*(sx%4)))&0xffff)==0xffff;
    if (all) out->screens[sy]|=(uint16_t)(1u<<sx);
  }
}
/* x,y in the room's own pixels. */
static inline SmRoomCover SmRoomCoverAt(const uint8_t *ram, const SmRoomRock *rock, int x, int y) {
  unsigned w=SmRoomCoverWord(ram,0x7a5),h=SmRoomCoverWord(ram,0x7a7);
  if (x<0 || y<0 || (uint64_t)w*h>0x3200 || (unsigned)x/16>=w || (unsigned)y/16>=h) return SM_COVER_NONE;
  unsigned bx=(unsigned)x/16,by=(unsigned)y/16;
  unsigned block=SmRoomCoverWord(ram,0x10002+2*(by*w+bx));
  if (block==0x83ff) return SM_COVER_NONE;
  if (!rock->any || !(rock->cells[by][bx/64]>>(bx%64)&1)) return SM_COVER_SEEN;
  return rock->filler[(block&1023)/32]&(1u<<(block%32)) ? SM_COVER_FILLER : SM_COVER_WALL;
}
/* Is this point of a neighbour, which has `other` there, shown over the
 * current room? What the current room shows stays, and so do its walls behind
 * that unless the neighbour shows something there; its filler gives way to a
 * neighbour's walls too. A screen of nothing but rock gives way completely, as
 * one of $83FF does: the two rooms then look the same from both sides of their
 * door. */
static inline bool SmRoomYields(const uint8_t *ram, const SmRoomRock *rock, int x, int y, SmRoomCover other) {
  if (other==SM_COVER_NONE) return false;
  SmRoomCover own=SmRoomCoverAt(ram,rock,x,y);
  if (own==SM_COVER_NONE) return true;
  return own!=SM_COVER_SEEN && (other<own || (rock->screens[y/256]&(1u<<(x/256))));
}
