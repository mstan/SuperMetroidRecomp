#include "sm_room_collision.h"
#include "sm_rooms.h"
static unsigned word(const uint8_t *r,unsigned a) { return r[a] | r[a+1]<<8; }
static int cell(int x) { return x<0 ? -((-x+15)/16) : x/16; }
void SmRoomCollisionSample(const uint8_t r[0x20000],bool horizontal,unsigned original_index,int *x,int *y) {
  if (horizontal) {
    *x=cell((int16_t)word(r,0x20));
    *y=cell((int16_t)word(r,0xafa)-(int)word(r,0xb00))+
        (int)word(r,0x1c)-(int)word(r,0x1a);
  } else {
    *y=cell((int16_t)word(r,0x20));
    /* The native tile index loses its high bit after ASL/LSR and the multiply
     * uses eight-bit rows. Recover X before either unsigned wrap can turn the
     * preceding column into a distant column of the following row. This
     * works for both native left-to-right and right-to-left span iterations. */
    int raw=(int)((original_index-(((word(r,0x20)>>4)&255)*word(r,0x7a5)))&0x7fff);
    *x=raw>=16384 ? raw-32768 : raw>=2048 ? raw-4096 : raw;
  }
}
int SmRoomCollisionBody(const uint8_t r[0x20000],bool horizontal,unsigned original_index,SmRoomsSlope *slope) {
  int x,y; SmRoomCollisionSample(r,horizontal,original_index,&x,&y);
  return SmRoomsCollisionCell(r,x,y,slope);
}
static struct { uint32_t at;uint8_t was,bts;bool lent; } slope_loan;
bool SmRoomCollisionLendSlope(uint8_t r[0x20000],const SmRoomsSlope *slope) {
  enum { kScratch=0xff00-0x6402 }; /* a byte index of $7F:6402; that end of the bank is unused */
  int width=(int)word(r,0x7a5);
  if (width<16 || width>0xf0) return false;
  int column=((slope->column%width)+width)%width;
  unsigned index=kScratch+(unsigned)((column-kScratch%width+width)%width);
  SmRoomCollisionEndSlope(r);
  slope_loan.at=0x16402+index;slope_loan.was=r[slope_loan.at];slope_loan.bts=slope->bts;slope_loan.lent=true;
  r[slope_loan.at]=slope->bts;
  r[0xdc4]=(uint8_t)index;r[0xdc5]=(uint8_t)(index>>8);
  return true;
}
void SmRoomCollisionEndSlope(uint8_t r[0x20000]) {
  if (slope_loan.lent && r[slope_loan.at]==slope_loan.bts) r[slope_loan.at]=slope_loan.was;
  slope_loan.lent=false;
}
int SmRoomCollisionInside(const uint8_t r[0x20000]) {
  return SmRoomsCollisionBlock(r,cell((int16_t)word(r,0x1a)),cell((int16_t)word(r,0x1c)));
}
