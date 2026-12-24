/* A neighbouring room that cannot be decoded, built or run is left out: the
 * other rooms stay, the game's own memory is untouched, it is said once, and
 * the saved state leaves out the same rooms. Real cartridge data (SM_TEST_ROM;
 * exit 77 without it), damaged in memory only. */
#include "sm_rooms.h"
#include "sm_room_collision.h"
#include "sm_room_preview.h"
#include "sm_room_runtime.h"
#include "sm_shot_view.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *cartridge,*pristine;
static uint8_t active[0x20000],before[0x20000];
static size_t at(uint32_t a) { return ((a>>16)&127)*32768u+(a&32767); }
static uint8_t Read(void *unused,uint32_t a) {
  (void)unused;size_t offset=at(a);return (a&0x8000) && offset<0x300000 ? cartridge[offset] : 255;
}
static unsigned rom_word(uint32_t a) { return Read(NULL,a)|(unsigned)Read(NULL,a+1)<<8; }
static void put(unsigned a,unsigned v) { active[a]=(uint8_t)v;active[a+1]=(uint8_t)(v>>8); }
static bool shown(uint16_t room) {
  const SmRoomScene *s=SmRoomsScene();
  for (unsigned i=0; s && i<s->count; ++i) if (s->rooms[i].placement.room==room) return true;
  return false;
}
static unsigned shown_count(void) { const SmRoomScene *s=SmRoomsScene();return s ? s->count : 0; }
static bool frame(void) { return SmRoomsFrame(active,true,213,true,true); }
static void enter(uint16_t header,unsigned screen_x,unsigned screen_y) {
  SmRoomsSetRom(cartridge,0x300000);
  static uint8_t seed[0x20000];
  const SmWorldRoom *room=SmRoomPreviewRoom(header);assert(room);
  SmRoomRuntime *r=SmRoomRuntimeCreateConfigured(Read,NULL,room,room->default_state,0,seed,false);
  assert(r && !*SmRoomRuntimeError(r));
  memcpy(active,SmRoomRuntimeRam(r),sizeof(active));SmRoomRuntimeDestroy(r);
  put(0x998,8);put(0x911,screen_x*256);put(0x915,screen_y*256);
  put(0xaf6,screen_x*256+128);put(0xafa,screen_y*256+128);put(0xafe,5);put(0xb00,21);
}
/* `LDA $2137`: a neighbour has no PPU to read. */
static void break_code(uint32_t a) {
  const uint8_t code[]={0xad,0x37,0x21};memcpy(cartridge+at(a),code,sizeof(code));
}

/* Change one level cell of a neighbour whose memory is `ram`: through a saved
 * state, the only way into its machine. */
static void edit(uint8_t *ram,unsigned block,unsigned tile,uint8_t bts) {
  size_t bound=SmRoomsStateBound();uint8_t *state=malloc(bound);assert(state);
  size_t bytes=SmRoomsSave(state,bound);unsigned found=0;assert(bytes);
  for (size_t i=0; i+0x10000<=bytes; ++i) if (state[i]==ram[0x10000] && !memcmp(state+i,ram+0x10000,0xff00)) {
    SmShotPut(state+i,2+2*block,tile);state[i+0x6402+block]=bts;++found;i+=0xff00;
  }
  assert(found && SmRoomsLoad(state,bytes));free(state);
  SmShotPut(ram,0x10002+2*block,tile);ram[0x16402+block]=bts;
}
/* The one-block tunnel D0B9 -> CFC9 ($83:A45C), its far side edited in the
 * neighbour's own memory. */
static void tunnel(void) {
  enter(0xd0b9,1,2);put(0xaf6,280);put(0xafa,665);put(0xb00,7);
  assert(frame() && frame());
  const SmRoomScene *s=SmRoomsScene();const SmRoomImage *neighbor=NULL;
  for (unsigned i=0; i<s->count; ++i) if (s->rooms[i].placement.room==0xcfc9) neighbor=&s->rooms[i];
  assert(neighbor && neighbor->placement.x==-512 && neighbor->placement.y==0);
  SmRoomPlacement p;uint16_t definition;
  assert(SmRoomsPlanarDoor(0xa45c,&p));
  put(0xaf6,255);assert(SmRoomsCrossing(active,&definition,&p) && definition==0xa45c);
  put(0xafa,680);assert(!SmRoomsCrossing(active,&definition,&p));
  /* A floor that slopes takes the rolling center into the row below while
   * the body still fills the opening. */
  put(0xafa,674);assert(SmRoomsCrossing(active,&definition,&p) && definition==0xa45c);
  put(0xafa,665);
  static uint8_t beyond[0x20000];memcpy(beyond,neighbor->ram,sizeof(beyond));
  unsigned bw=SmShotWord(beyond,0x7a5),floor=42*bw+47,air=41*bw+47;SmRoomsSlope slope;
  assert(SmRoomsCollisionCell(active,15,42,&slope)==16);
  edit(beyond,floor,0x1000,0x40);
  assert(SmRoomsCollisionCell(active,15,42,&slope)==SM_COLLISION_SLOPE && slope.bts==0x40 && slope.column==15);
  assert(SmRoomsCollisionBlock(active,15,42)==16);
  /* The cartridge reads the byte at $7F:6402+$0DC4 and takes the column
   * from $0DC4 modulo the room's width. */
  memcpy(before,active,sizeof(before));
  for (int column=-2; column<3; ++column) {
    unsigned width=SmShotWord(active,0x7a5);slope.column=column;slope.bts=0x57;
    assert(SmRoomCollisionLendSlope(active,&slope));
    unsigned index=SmShotWord(active,0xdc4);
    assert(index%width==(unsigned)(column+(int)width)%width && active[0x16402+index]==0x57 && 0x6402+index>0xfa02);
    SmRoomCollisionEndSlope(active);put(0xdc4,SmShotWord(before,0xdc4));
    assert(!memcmp(active,before,sizeof(before)));
  }
  /* A block in the way beyond the plane leaves the door to the cartridge;
   * the neighbour's own hatch does not, and neither does open air. */
  put(0xaf6,261);
  assert(!SmRoomsDoorwayBlocked(active,0xa45c) && SmRoomsCollisionBlock(active,16,41)==0);
  static const struct { uint16_t tile;uint8_t bts;bool blocked; } ahead[]={
      {0x8000,0,true},{0xb000,15,true},{0xc000,0,true},{0xf000,0,true},{0xc000,0x41,false},{0x2000,0,false},{0x1000,0x40,false}};
  for (unsigned i=0; i<sizeof(ahead)/sizeof(*ahead); ++i) {
    edit(beyond,air,ahead[i].tile,ahead[i].bts);
    assert(SmRoomsDoorwayBlocked(active,0xa45c)==ahead[i].blocked);
    assert(SmRoomsCollisionBlock(active,16,41)==(ahead[i].blocked ? -1 : 0));
  }
  puts("a sloped floor beyond a tunnel is answered as the game does, and blocks beyond a door leave it to the game");
}
static unsigned events,event_x,event_y;
static bool door_event(unsigned x,unsigned y,unsigned orientation,bool closing) {
  (void)orientation;(void)closing;++events;event_x=x;event_y=y;return true;
}
/* The red hatch of 92FD at 30,54 ($83:8976 -> 98E2) and the blue one behind
 * it. The far one opening (a wave beam reaches it) leaves the lock shut; a
 * plain hatch follows its partner. */
static void lock(void) {
  for (unsigned plain=0; plain<2; ++plain) {
    enter(0x92fd,1,3);put(0xaf6,30*16-40);put(0xafa,57*16);
    SmRoomsSetDoorEvent(door_event);events=0;
    unsigned block=2*(54*SmShotWord(active,0x7a5)+30),slot=40;
    for (unsigned i=0; i<40; ++i) if (SmShotWord(active,0x1c87+2*i)==block && SmShotWord(active,0x1c37+2*i)==0xc88a) slot=i;
    assert(slot<40);
    if (plain) put(0x1c37+2*slot,0);
    if (SmShotWord(active,0x10002+block)>>12!=12) put(0x10002+block,0xc000);
    assert(frame() && frame() && !events);
    const SmRoomScene *s=SmRoomsScene();const SmRoomImage *neighbor=NULL;
    for (unsigned i=0; i<s->count; ++i) if (s->rooms[i].placement.room==0x98e2) neighbor=&s->rooms[i];
    assert(neighbor);
    static uint8_t far_side[0x20000];memcpy(far_side,neighbor->ram,sizeof(far_side));
    assert(SmShotWord(far_side,0x10002+2*(6*SmShotWord(far_side,0x7a5)+1))>>12==12);
    edit(far_side,6*SmShotWord(far_side,0x7a5)+1,0,0);
    assert(frame() && frame());
    assert(events==plain && (!plain || (event_x==30 && event_y==54)));
  }
  SmRoomsSetDoorEvent(NULL);
  puts("a locked hatch keeps its lock when the hatch behind it opens; a plain one follows");
}
int main(void) {
  const char *path=getenv("SM_TEST_ROM");FILE *f=path ? fopen(path,"rb") : NULL;
  if (!f) { puts("skipped: set SM_TEST_ROM to the original ROM");return 77; }
  cartridge=malloc(0x300000);pristine=malloc(0x300000);assert(cartridge && pristine);
  size_t n=fread(cartridge,1,0x300000,f);fclose(f);assert(n==0x300000);memcpy(pristine,cartridge,n);

  tunnel();
  lock();

  /* A neighbour with a live enemy, somewhere along the Parlor. */
  SmRoomsSetRom(cartridge,0x300000);
  const SmWorldRoom *parlor=SmRoomPreviewRoom(0x92fd);assert(parlor);
  uint16_t room=0,state=0;uint32_t init=0,run=0;unsigned sx=0,sy=0,all=0;
  for (sy=0; !room && sy<parlor->height; ++sy) for (sx=0; !room && sx<parlor->width; ++sx) {
    enter(0x92fd,sx,sy);assert(frame() && frame());
    const SmRoomScene *s=SmRoomsScene();all=shown_count();
    for (unsigned i=0; !room && s && i<s->count && s->count>1; ++i) for (unsigned e=0; e<32; ++e) {
      unsigned id=SmShotWord(s->rooms[i].ram,0xf78+64*e);if (!id) continue;
      unsigned bank=Read(NULL,0xa0000cu+id);
      init=bank<<16|rom_word(0xa00012u+id);run=bank<<16|rom_word(0xa00018u+id);
      if (init==run) continue;
      room=s->rooms[i].placement.room;state=s->rooms[i].placement.state;break;
    }
    if (room) break;
  }
  assert(room);--sy;
  if (!shown(room)) ++sy;   /* the search left the loops one step on */
  enter(0x92fd,sx,sy);assert(frame() && shown(room));all=shown_count();
  printf("neighbour %04X (state %04X) of 92FD at screen %u,%u, %u shown\n",room,state,sx,sy,all);

  /* Its enemy cannot be set up: left out, said once, the others stay. */
  break_code(init);enter(0x92fd,sx,sy);memcpy(before,active,sizeof(active));
  assert(!frame() && !shown(room) && shown_count()==all-1);
  assert(!memcmp(active+0x10000,before+0x10000,0x10000));
  for (unsigned i=0; i<5; ++i) assert(frame() && !shown(room) && shown_count()==all-1);
  /* Leaving and coming back asks again. */
  size_t bound=SmRoomsStateBound();void *a=malloc(bound),*b=malloc(bound);assert(a && b);
  size_t bytes=SmRoomsSave(a,bound);assert(bytes && SmRoomsValidate(a,bytes) && !SmRoomsValidate(a,bytes-1));

  /* Its enemy fails while it runs: gone at the next frame boundary. */
  memcpy(cartridge,pristine,0x300000);break_code(run);enter(0x92fd,sx,sy);
  bool failed=false;
  for (unsigned i=0; i<8 && !failed; ++i) failed=!frame();
  assert(failed && !shown(room) && shown_count()==all-1);
  assert(frame() && !shown(room));

  /* The saved state leaves out the same room, on an intact cartridge too. */
  memcpy(cartridge,pristine,0x300000);
  assert(SmRoomsLoad(a,bytes) && !shown(room) && SmRoomsSave(b,bound)==bytes && !memcmp(a,b,bytes));
  assert(frame() && !shown(room));
  put(0x998,9);(void)frame();put(0x998,8);assert(frame() && shown(room) && shown_count()==all);
  /* A borrowed terrain cell is part of the state while it is out. */
  size_t plain=SmRoomsSave(a,bound);
  *SmRoomsEprojLoan()=(SmEprojLoan){.active=true,.slot=4,.tile=0x8123,.bts=7,.dx=16,.dy=-32};
  bytes=SmRoomsSave(a,bound);assert(bytes==plain+sizeof(SmEprojLoan) && SmRoomsValidate(a,bytes));
  *SmRoomsEprojLoan()=(SmEprojLoan){0};
  assert(SmRoomsLoad(a,bytes) && SmRoomsEprojLoan()->active && SmRoomsEprojLoan()->dy==-32);
  SmRoomsReset();assert(!SmRoomsEprojLoan()->active);

  /* Its level leads nowhere. */
  memset(cartridge+at(0x8f0000u+state),0,3);enter(0x92fd,sx,sy);
  for (unsigned i=0; i<4; ++i) assert(frame() && !shown(room));
  memcpy(cartridge,pristine,0x300000);

  /* An empty enemy set: the game reads just below its list, where the
   * cartridge answers nothing (Mother Brain's room, the hall before it). */
  const uint16_t empty[]={0xdd58,0xda60};
  static uint8_t seed[0x20000];
  SmRoomsSetRom(cartridge,0x300000);
  for (unsigned i=0; i<2; ++i) {
    const SmWorldRoom *r=SmRoomPreviewRoom(empty[i]);assert(r);
    SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,r->default_state,0,seed,true);
    assert(m);if (*SmRoomRuntimeError(m)) fprintf(stderr,"%04X: %s\n",empty[i],SmRoomRuntimeError(m));
    assert(!*SmRoomRuntimeError(m));SmRoomRuntimeDestroy(m);
  }
  /* A fresh room starts without the active room's fixed colour. */
  { const SmWorldRoom *r=SmRoomPreviewRoom(0x92fd);assert(r);
    memset(seed+0x74,0x3f,3);seed[0x57]=0xff;
    SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,r->default_state,0,seed,false);assert(m && !*SmRoomRuntimeError(m));
    const uint8_t *ram=SmRoomRuntimeRam(m);assert(ram[0x74]==0x20 && ram[0x75]==0x40 && ram[0x76]==0x80 && !ram[0x57]);
    SmRoomRuntimeDestroy(m);memset(seed,0,sizeof(seed)); }

  /* Every room shown beside another can take over from the one the loader has
   * just prepared, also the two whose list keeps a door script from an
   * earlier, taller layout (9C5E, D72A): below their level, owning no cell. */
  unsigned rooms=0;static uint8_t loaded[0x20000];
  for (unsigned h=0x9000; h<0xe200; ++h) {
    const SmWorldRoom *r=SmRoomPreviewRoom((uint16_t)h);if (!r) continue;
    SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,r->default_state,0,seed,false);
    assert(m && !*SmRoomRuntimeError(m));memcpy(loaded,SmRoomRuntimeRam(m),sizeof(loaded));bool redraw=true;
    if (!SmRoomRuntimePromoteDoors(m,loaded,&redraw)) { fprintf(stderr,"%04X: %s\n",h,SmRoomRuntimePromoteProblem());assert(0); }
    assert(!redraw && !memcmp(loaded+0x10000,SmRoomRuntimeRam(m)+0x10000,0x10000));
    SmRoomRuntimeDestroy(m);++rooms;
  }
  /* 91F8 with three items that bring their own art, one already collected:
   * the crossing gives each remaining item the art slot its room gave it,
   * and the collected one no slot at all. */
  { const SmWorldRoom *r=SmRoomPreviewRoom(0x91f8);assert(r);
    unsigned state=r->default_state;const uint8_t list[]={0x57,0xef,20,60,0x30,0,0x63,0xef,24,60,0x31,0,0x23,0xef,28,60,0x32,0,0,0};
    memcpy(cartridge+at(0x8fff00),list,sizeof(list));cartridge[at(0x8f0000u+state+0x14)]=0;cartridge[at(0x8f0000u+state+0x15)]=0xff;
    seed[0xd870+0x30/8]=1; /* argument $30: the first of the list */
    SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,r->default_state,0,seed,false);assert(m && !*SmRoomRuntimeError(m));
    memcpy(loaded,SmRoomRuntimeRam(m),sizeof(loaded)); /* as the loader leaves them: spawned, not yet run */
    assert(SmRoomRuntimeStepDoors(m) && SmRoomRuntimeStepDoors(m));const uint8_t *ram=SmRoomRuntimeRam(m);
    unsigned before=0,own=0,after=0;
    for (unsigned i=0; i<40; ++i) { before+=loaded[0x1c38+2*i]>=0xee;own+=ram[0x1c38+2*i]>=0xee; }
    assert(SmRoomRuntimePromoteDoors(m,loaded,NULL));
    for (unsigned i=0; i<40; ++i) after+=loaded[0x1c38+2*i]>=0xee;
    if (before!=3 || own!=2 || after!=2) fprintf(stderr,"items %u, in the room %u, after %u\n",before,own,after);
    assert(before==3 && own==2 && after==2 && !memcmp(loaded+0x1c2d,ram+0x1c2d,10));
    SmRoomRuntimeDestroy(m);memset(seed,0,sizeof(seed)); }
  /* The same room with a gate whose shoot block is listed first: the loader's
   * copy of that block has nothing left to do. */
  { const SmWorldRoom *r=SmRoomPreviewRoom(0x91f8);assert(r);
    const uint8_t list[]={0x36,0xc8,24,60,2,0,0x2a,0xc8,24,60,0,0x80,0,0};
    memcpy(cartridge+at(0x8fff00),list,sizeof(list));
    SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,r->default_state,0,seed,false);assert(m && !*SmRoomRuntimeError(m));
    memcpy(loaded,SmRoomRuntimeRam(m),sizeof(loaded));
    assert(SmRoomRuntimeStepDoors(m) && SmRoomRuntimeStepDoors(m) && SmRoomRuntimePromoteDoors(m,loaded,NULL));
    unsigned blocks=0,gates=0,own=0;const uint8_t *ram=SmRoomRuntimeRam(m);
    for (unsigned i=0; i<40; ++i) {
      unsigned id=loaded[0x1c37+2*i]|loaded[0x1c38+2*i]<<8;blocks+=id==0xc836;gates+=id==0xc82a;own+=ram[0x1c37+2*i]==0x36 && ram[0x1c38+2*i]==0xc8;
    }
    assert(!own && !blocks && gates==1 && !memcmp(loaded+0x10002,ram+0x10002,0x6400));
    SmRoomRuntimeDestroy(m); }
  /* The baby Metroid's scene waits for the entry: neither it nor its prey is
   * in the room next door, the corpses are. Leaving drops it again. */
  { const SmWorldRoom *r=SmRoomPreviewRoom(0xdcb1);assert(r);
    static uint16_t art[0x8000];
    for (unsigned s=0; s<2; ++s) {
      SmRoomRuntime *m=SmRoomRuntimeCreateConfigured(Read,NULL,r,s ? 0xdcc3 : 0xdcdd,0,seed,true);assert(m && !*SmRoomRuntimeError(m));
      memcpy(loaded,SmRoomRuntimeRam(m),sizeof(loaded));assert(!SmRoomRuntimeEntryOnly(m,loaded));
      unsigned corpses=0,others=0,first=32;
      for (unsigned i=0; i<32; ++i) {
        unsigned id=loaded[0xf78+64*i]|loaded[0xf79+64*i]<<8,kind=loaded[0xfb4+64*i];
        assert(id!=0xeebf && (id!=0xed7f || kind==2));corpses+=id==0xed7f;others+=id && id!=0xed7f;if (!id && first==32) first=i;
      }
      assert(corpses==1 && others && first<30);
      loaded[0xf78+64*first]=0xbf;loaded[0xf79+64*first]=0xee;loaded[0xfb8+64*first]=0x7f;loaded[0xfb9+64*first]=0xed;
      assert(SmRoomRuntimeEntryOnly(m,loaded));
      assert(SmRoomRuntimeCapture(m,loaded,art) && !SmRoomRuntimeEntryOnly(m,SmRoomRuntimeRam(m)));
      SmRoomRuntimeDestroy(m);
    } }
  printf("%u rooms can take over\n",rooms);assert(rooms>250);
  SmRoomsSetRom(NULL,0);free(a);free(b);free(cartridge);free(pristine);
  puts("ok: sm_rooms_failures");return 0;
}
