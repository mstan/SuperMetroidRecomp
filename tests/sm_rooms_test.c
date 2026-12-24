#include "sm_rooms.h"
#include "sm_room_collision.h"
#include "sm_room_runtime.h"
#include "sm_room_preview.h"
#include "sm_shot_view.h"
#include "sm_door.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t active[0x20000], original[0x20000];
static uint8_t *cartridge;
static unsigned root_door_closures;
static uint8_t Read(void *unused,uint32_t address) {
  (void)unused;unsigned offset=((address>>16)&127)*32768u+(address&32767);
  return (address&0x8000) && offset<0x300000 ? cartridge[offset] : 255;
}
/* Owned-ROM provider for the active endpoint. The live game uses its actual
 * active bus; this probe runs that endpoint's native PLMs in a private VM. */
static bool root_door(unsigned x,unsigned y,unsigned direction,bool closing) {
  if (closing) ++root_door_closures;
  static uint16_t vram[0x8000];
  const SmWorldRoom *room=SmRoomPreviewRoom((uint16_t)SmShotWord(active,0x79b));
  SmRoomRuntime *r=SmRoomRuntimeCreateConfigured(Read,NULL,room,(uint16_t)SmShotWord(active,0x7bb),0,active,false);
  assert(r && SmRoomRuntimeCaptureActive(r,active,vram));
  bool ok=closing ? SmRoomRuntimeDoorClose(r,x,y,direction) : SmRoomRuntimeDoorOpen(r,x,y,direction);
  for (unsigned i=0; ok && i<64; ++i) ok=SmRoomRuntimeStepDoors(r);
  if (ok && SmRoomRuntimeEntryOnly(r,active)) {
    /* This callback represents the actual active bus. The resident
     * publication API intentionally declines boss-door promotion; copy
     * this endpoint's executed native PLM result without that filter. */
    const uint8_t *ram=SmRoomRuntimeRam(r);
    const unsigned arrays[]={0x1c37,0x1c87,0x1cd7,0x1d27,0x1d77,0x1dc7,0x1e17,0xde1c,0xde6c,0xdebc,0xdf0c};
    for (unsigned i=0;i<sizeof(arrays)/sizeof(*arrays);++i) memcpy(active+arrays[i],ram+arrays[i],80);
    unsigned width=SmShotWord(active,0x7a5),block=y*width+x,step=direction<2 ? width : 1;
    for (unsigned i=0;i<4;++i) {
      unsigned at=block+i*step;
      memcpy(active+0x10002+2*at,ram+0x10002+2*at,2);active[0x16402+at]=ram[0x16402+at];
    }
  } else ok=ok && SmRoomRuntimePromoteDoors(r,active,NULL);
  SmRoomRuntimeDestroy(r);return ok;
}
static int root_enemy(uint8_t source[0x20000],int dx,int dy,int x,int y,bool horizontal) {
  static uint16_t vram[0x8000];
  const SmWorldRoom *room=SmRoomPreviewRoom((uint16_t)SmShotWord(active,0x79b));
  SmRoomRuntime *r=SmRoomRuntimeCreateConfigured(Read,NULL,room,(uint16_t)SmShotWord(active,0x7bb),0,active,false);
  assert(r && SmRoomRuntimeCapture(r,active,vram));
  int result=SmRoomRuntimeEnemyBlock(r,source,dx,dy,x,y,horizontal);
  memcpy(active,SmRoomRuntimeRam(r),sizeof(active));SmRoomRuntimeDestroy(r);return result;
}
static void put(unsigned at,int value) { active[at]=(uint8_t)value; active[at+1]=(uint8_t)((unsigned)value>>8); }
static void samples(void) {
  /* Exercise both scan directions, half-body boundary overlap and the
   * cartridge's eight-bit multiply / fifteen-bit tile-index aliases. */
  for (unsigned width=16; width<=256; width+=16) for (int y=-1; y<257; y+=17) {
    put(0x7a5,(int)width); put(0x20,y*16);
    for (int x=-1; x<(int)width+2; ++x) {
      int native_x=x<0 ? 4096+x : x;
      int product=((unsigned)y&255)*width;
      unsigned index=(unsigned)(product+native_x)&0x7fff;
      put(0xdc4,0x1234); /* an extension changed the current anchor */
      int bx,by; SmRoomCollisionSample(active,false,index,&bx,&by);
      assert(bx==x && by==y);
      if (x==-1) {
        index=(unsigned)(product-1)&0x7fff;
        SmRoomCollisionSample(active,false,index,&bx,&by); assert(bx==x && by==y);
      }
    }
  }
  put(0x20,-1); put(0xafa,8); put(0xb00,21); put(0x1c,3);
  for (unsigned remaining=0; remaining<4; ++remaining) {
    put(0x1a,(int)remaining); int x,y; SmRoomCollisionSample(active,true,0,&x,&y);
    assert(x==-1 && y==2-(int)remaining);
  }
  puts("native collision sample coordinates survive both boundary/scan-direction wraps");
}
static void world_shots(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  for (unsigned logic=0; logic<2; ++logic) for (unsigned mode=0; mode<2; ++mode) {
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic!=0,mode!=0));
    unsigned cap=0x10002+2*(22*144+142);
    active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic!=0,mode!=0));
    put(0xdde,0);put(0xc18,0x8000);put(0xc40,0x8123);put(0xb64,2321);put(0xb78,392);
    put(0xbb4,4);put(0xbc8,4);put(0x1a,0);put(0x1e,0);put(0x26,0);put(0x28,0);put(0x1c,2324);put(0x18,2321);
    uint16_t index=0xffff;
    assert(SmRoomsShotBlock(active,true,&index)==1 && SmShotWord(active,0x28)==65535);
    assert(SmShotWord(active,0xb64)==2321 && SmShotWord(active,0xb78)==392);
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*a=malloc(bound),*b=malloc(bound);assert(saved && a && b);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes);
    static uint8_t after_hit[0x20000];memcpy(after_hit,active,sizeof(active));
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic!=0,mode!=0));
    const SmRoomScene *scene=SmRoomsScene();bool open=false;
    for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==0x93aa)
      open=(SmShotWord(scene->rooms[i].ram,0x10002+2*(6*32+1))>>12)==4 ||
          (SmShotWord(scene->rooms[i].ram,0x10002+2*(6*32+1))>>12)==0;
    assert(open);size_t na=SmRoomsSave(a,bound);assert(na);
    assert(SmRoomsLoad(saved,bytes));memcpy(active,after_hit,sizeof(active));
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic!=0,mode!=0));
    size_t nb=SmRoomsSave(b,bound);assert(na==nb && !memcmp(a,b,na));
    free(saved);free(a);free(b);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("inactive-face native beam hit, player slot ownership and exact mid-hit restore pass On/Off and Native/Continuous");
}
static void uncapped_entrance(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  for (unsigned d=0; d<8; ++d) {
    unsigned header=Read(NULL,0x8fe68a+2*d) | Read(NULL,0x8fe68b+2*d)<<8;
    assert(SmDoorHasArrivalCap(d)==(header!=0));
  }
  memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
  put(0x915,1024);put(0xafa,1150);
  for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,false,true));
  assert(SmRoomsDoorPhase(0x8922)==SM_DOOR_OPEN);
  const SmRoomScene *scene=SmRoomsScene();const uint8_t *ram=NULL;
  for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==0x95d4) ram=scene->rooms[i].ram;
  assert(ram);unsigned corner=SmShotWord(ram,0x10002);
  unsigned cap=0x10002+2*(70*144+142);
  active[cap+1]&=15; /* open only the real source cap */
  for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,false,true));
  scene=SmRoomsScene();ram=NULL;
  for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==0x95d4) ram=scene->rooms[i].ram;
  assert(ram && SmShotWord(ram,0x10002)==corner);
  for (unsigned i=0; i<40; ++i)
    assert(SmShotWord(ram,0x1c87+2*i)!=0 || !SmDoorHeader(SmShotWord(ram,0x1c37+2*i)));
  memcpy(active,original,sizeof(active));
  puts("uncapped native arrival keeps its geometric link and never inserts a corner bubble");
}
static void morph_entrance(const uint8_t *rom) {
  memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
  assert(SmRoomsFrame(active,true,213,false,true));
  const SmWorldRoom *room=SmRoomPreviewRoom(0xd0b9);assert(room);
  SmRoomRuntime *r=SmRoomRuntimeCreateConfigured(Read,NULL,room,room->default_state,0,original,false);assert(r);
  uint8_t *source=malloc(sizeof(active));assert(source);memcpy(source,SmRoomRuntimeRam(r),sizeof(active));SmRoomRuntimeDestroy(r);
  for (unsigned logic=0; logic<2; ++logic) {
    memcpy(active,source,sizeof(active));SmRoomsSetRom(rom,0x300000);
    put(0x998,8);put(0x911,256);put(0x915,512);put(0xaf6,280);put(0xafa,665);put(0xafe,5);put(0xb00,7);
    for (unsigned i=0; i<2; ++i) assert(SmRoomsFrame(active,true,213,logic!=0,true));
    const SmRoomScene *scene=SmRoomsScene();const SmRoomImage *neighbor=NULL;
    for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==0xcfc9) neighbor=&scene->rooms[i];
    assert(neighbor && neighbor->placement.x==-512 && neighbor->placement.y==0 && neighbor->placement.right==256);
    assert(neighbor->placement.incoming==0xa438); /* shared allocation cached through the upper hatch */
    SmRoomPlacement p;assert(SmRoomsDoor(0xa45c,&p) && p.incoming==0xa45c && p.right==256);
    assert(SmRoomsPlanarDoor(0xa45c,&p) && p.incoming==0xa45c && p.right==256);
    assert(SmRoomsDoorPhase(0xa45c)==SM_DOOR_OPEN);
    assert(SmRoomsDoor(0xa438,&p) && p.incoming==0xa438 && p.right==0); /* per-entrance departure plane */
    for (unsigned i=0; i<40; ++i)
      assert(SmShotWord(neighbor->ram,0x1c87+2*i)!=0 || !SmDoorHeader(SmShotWord(neighbor->ram,0x1c37+2*i)));
    assert(SmRoomsCollisionBlock(active,16,41)==0 && SmRoomsCollisionBlock(active,15,41)==0);
    assert(SmRoomsCollisionBlock(active,16,40)==-1 && SmRoomsCollisionBlock(active,16,42)==-1);
    assert(SmRoomsCollisionBlock(active,15,42)==16); /* retain the actual one-cell-high tunnel floor */
    uint16_t definition;put(0xaf6,256);assert(!SmRoomsCrossing(active,&definition,&p));
    put(0xaf6,255);assert(SmRoomsCrossing(active,&definition,&p) && definition==0xa45c && p.right==256);
    put(0xafa,680);assert(!SmRoomsCrossing(active,&definition,&p));
  }
  free(source);memcpy(active,original,sizeof(active));
  puts("uncapped Morph passage shares its canvas, resolves incoming aliases, keeps native floor/ceiling and requires the real trigger row On/Off");
}
static void nonplanar_save_return(const uint8_t *rom) {
  /* The native Crocomire save return enters screen12. Its authored cap field
   * points at block174, while the physical reverse doorway is block207.
   * Retain that cartridge data and the cached room for ordinary transitions;
   * it cannot authorize an immediate reciprocal planar handoff. */
  memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
  assert(SmRoomsFrame(active,true,43,false,true));
  const SmWorldRoom *room=SmRoomPreviewRoom(0xb192);assert(room);
  SmRoomRuntime *r=SmRoomRuntimeCreateConfigured(Read,NULL,room,room->default_state,0,active,false);assert(r);
  memcpy(active,SmRoomRuntimeRam(r),sizeof(active));SmRoomRuntimeDestroy(r);
  put(0x998,8);put(0x911,0);put(0x915,0);put(0xaf6,41);put(0xafa,139);put(0xafe,5);put(0xb00,16);
  for(unsigned i=0;i<2;++i)assert(SmRoomsFrame(active,true,43,true,true));
  SmRoomPlacement p;assert(SmRoomsDoor(0x9822,&p) && p.room==0xa923);
  assert(!SmRoomsPlanarDoor(0x9822,&p));
  assert(Read(NULL,0x839826)==174 && Read(NULL,0x839828)==12);
  /* Native cap opening must reach the other physical face before crossing.
   * A completed native transition alone did not establish this contract. */
  for (unsigned side=0;side<2;++side) for (unsigned logic=0;logic<2;++logic) {
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
    assert(SmRoomsFrame(active,true,213,logic!=0,true));
    unsigned source=side ? 0xa923:0xb192,destination=side ? 0xb192:0xa923;
    const SmWorldRoom *from=SmRoomPreviewRoom((uint16_t)source);assert(from);
    r=SmRoomRuntimeCreateConfigured(Read,NULL,from,from->default_state,0,active,false);assert(r);
    memcpy(active,SmRoomRuntimeRam(r),sizeof(active));SmRoomRuntimeDestroy(r);
    put(0x998,8);put(0x911,side ? 3072:0);put(0x915,side ? 256:0);
    put(0xaf6,side ? 3223:41);put(0xafa,side ? 395:139);put(0xafe,5);put(0xb00,16);
    SmRoomsSetDoorEvent(root_door);
    for (unsigned tick=0;tick<2;++tick) assert(SmRoomsFrame(active,true,213,logic!=0,true));
    /* Mirrored physical faces need not form a planar cartridge transition.
     * The reverse entry must not activate a cached room with its stale
     * incoming pointer before the original native trigger owns the load. */
    assert(!SmRoomsPlanarDoor(side ? 0x93ba:0x9822,&p));
    const uint8_t *other=NULL;
    const SmRoomScene *scene=SmRoomsScene();
    for (unsigned i=0;i<scene->count;++i) if (scene->rooms[i].placement.room==destination) other=scene->rooms[i].ram;
    assert(other);
    unsigned dx=side ? 1:206,dy=side ? 6:22;
    assert(SmDoorPhase(Read,NULL,other,dx,dy)==SM_DOOR_SHUT);
    /* Execute the real blue-cap PLM provider; never set an open tile/result. */
    assert(root_door(side ? 206:1,side ? 22:6,side ? 0:1,false));
    for (unsigned tick=0;tick<64;++tick) assert(SmRoomsFrame(active,true,213,logic!=0,true));
    scene=SmRoomsScene();other=NULL;
    for (unsigned i=0;i<scene->count;++i) if (scene->rooms[i].placement.room==destination) other=scene->rooms[i].ram;
    assert(other);
    unsigned phase=SmDoorPhase(Read,NULL,other,dx,dy);
    unsigned type=SmShotWord(other,0x10002+2*(dy*SmShotWord(other,0x7a5)+dx))>>12;
    printf("Croco side%u logic%u opposite phase%u tile type%u\n",side,logic,phase,type);fflush(stdout);
    assert((phase==SM_DOOR_OPEN || phase==SM_DOOR_OPENING) && (type==0 || type==4));
    assert(Read(NULL,0x839826)==174 && Read(NULL,0x839828)==12);
  }
  SmRoomsSetDoorEvent(NULL);
  memcpy(active,original,sizeof(active));
  puts("Crocomire native cap opening mirrors both physical faces, logic On/Off, while preserving native non-planar transition ownership");
}
static const uint8_t *hall(void) {
  const SmRoomScene *scene=SmRoomsScene();
  for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==0x93aa) return scene->rooms[i].ram;
  assert(0 && "resident hall missing");return NULL;
}
static void beam(int x,int y) {
  memset(active+SM_SHOT_POOL,0,SM_SHOT_POOL_BYTES);
  put(0xb64,x);put(0xb78,y);put(0xbb4,4);put(0xbc8,4);
  put(0xc18,0x8000);put(0xc2c,2);put(0xc40,0x8123);put(0xcce,1);
}
static void world_combat(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  int target_x=0,target_y=0;
  for (unsigned run=0; run<2; ++run) {
    bool logic=run==0;
    memcpy(active,original,sizeof(active));memset(active+SM_SHOT_POOL,0,SM_SHOT_POOL_BYTES);
    SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    unsigned cap=0x10002+2*(22*144+142);
    active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    const uint8_t *ram=hall();unsigned enemy=SmShotWord(ram,0x17ac),health=0;
    if (logic) {
      assert(enemy<2048 && !(enemy&63));enemy+=0xf78;health=SmShotWord(ram,enemy+20);
      target_x=(int)SmShotWord(ram,enemy+2)+2304;target_y=(int)SmShotWord(ram,enemy+6)+256;
      assert(health>2);
    }
    beam(target_x,target_y);
    uint8_t pool[SM_SHOT_POOL_BYTES];memcpy(pool,active+SM_SHOT_POOL,sizeof(pool));
    assert(SmRoomsFrame(active,true,213,logic,true));
    assert(!memcmp(pool,active+SM_SHOT_POOL,sizeof(pool)));
    if (logic) assert(SmShotWord(hall(),enemy+20)==health);
    memset(active+SM_SHOT_POOL,0,SM_SHOT_POOL_BYTES);active[cap+1]&=15;
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    ram=hall();
    if (logic) {
      enemy=SmShotWord(ram,0x17ac);assert(enemy<2048);enemy+=0xf78;
      target_x=(int)SmShotWord(ram,enemy+2)+2304;target_y=(int)SmShotWord(ram,enemy+6)+256;
      health=SmShotWord(ram,enemy+20);assert(health>2);
    }
    beam(target_x,target_y);
    static uint8_t before_hit[sizeof(active)],after_hit[sizeof(active)];memcpy(before_hit,active,sizeof(active));
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes);
    assert(SmRoomsFrame(active,true,213,logic,true));
    if (logic) {
      if (!(SmShotWord(active,0xc04)&16)) {
        const uint8_t *r=hall();
        fprintf(stderr,"world hit no impact: target %d,%d enemy %04X props %04X map %04X inv %u health %u source %04X bts %02X arrival %u\n",
            target_x,target_y,SmShotWord(r,enemy),SmShotWord(r,enemy+14),SmShotWord(r,enemy+22),SmShotWord(r,enemy+40),
            SmShotWord(r,enemy+20),SmShotWord(active,cap),active[0x16402+143+22*144],SmRoomsDoorPhase(0x893a));
        for (unsigned k=0; k<32; ++k) if (SmShotWord(r,0xf78+64*k))
          fprintf(stderr,"enemy %u id%04X pos%u,%u props%04X map%04X active%04X\n",k,SmShotWord(r,0xf78+64*k),
              SmShotWord(r,0xf7a+64*k),SmShotWord(r,0xf7e +64*k),SmShotWord(r,0xf86+64*k),SmShotWord(r,0xf8e +64*k),SmShotWord(r,0x17ac+2*k));
      }
      assert(SmShotWord(active,0xc04)&16);
      assert(SmShotWord(hall(),enemy) && SmShotWord(hall(),enemy+20)<health);
    } else assert(!memcmp(before_hit+SM_SHOT_POOL,active+SM_SHOT_POOL,SM_SHOT_POOL_BYTES));
    memcpy(after_hit,active,sizeof(active));size_t na=SmRoomsSave(end,bound);assert(na);
    assert(SmRoomsLoad(saved,bytes));memcpy(active,before_hit,sizeof(active));
    assert(SmRoomsFrame(active,true,213,logic,true));size_t nb=SmRoomsSave(again,bound);
    assert(nb==na && !memcmp(end,again,na) && !memcmp(active,after_hit,sizeof(active)));
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("world enemy beam hits require an open native connection; Off, closed caps and exact hit restore pass");
}
static void world_grapple(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  int x=0,y=0;unsigned target=0;
  for (unsigned run=0; run<2; ++run) {
    bool logic=run==0;memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    unsigned cap=0x10002+2*(22*144+142);active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    if (logic) {
      const uint8_t *ram=hall();target=SmShotWord(ram,0x17ac);
      assert(target<2048 && !(target&63));
      x=(int)SmShotWord(ram,0xf7a+target)+2304;y=(int)SmShotWord(ram,0xf7e +target)+256;
    }
    put(0xd08,x);put(0xd0c,y);put(0xd32,0xc703);uint16_t response=0,definition=0;uint8_t flags=0;
    assert(SmRoomsGrapple(active,&response,&definition,&flags) && !definition); /* closed source and opposed cap */
    put(0xd08,2328);put(0xd0c,360);SmGrappleResult tile={0,0,0,0};
    assert(SmRoomsGrappleBlock(active,&tile)==0 && (tile.flags&0x41)==1); /* real closed opposed bubble */
    active[cap+1]&=15;for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    put(0xd08,2312);put(0xd0c,360);tile=(SmGrappleResult){0,0,0x4321,0x41};
    assert(SmRoomsGrappleBlock(active,&tile)==0 && !(tile.flags&0x41)); /* actual entrance type9 is air */
    put(0xd08,2328);tile=(SmGrappleResult){0,0,0x4321,0x41};
    assert(SmRoomsGrappleBlock(active,&tile)==0 && !(tile.flags&0x41)); /* opened bubble and neighboring terrain On/Off */
    put(0xd08,100);put(0xd0c,100);assert(SmRoomsGrappleBlock(active,&tile)==-1); /* native Root terrain stays native */
    if (logic) { const uint8_t *ram=hall();x=(int)SmShotWord(ram,0xf7a+target)+2304;y=(int)SmShotWord(ram,0xf7e +target)+256; }
    put(0xd08,x);put(0xd0c,y);put(0xd32,0xc703);
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes);static uint8_t checkpoint[0x20000],finished[0x20000];memcpy(checkpoint,active,sizeof(active));
    definition=0xd6ff;response=0; /* a native Root NoInteract target blocks the fallback */
    assert(SmRoomsGrapple(active,&response,&definition,&flags) && definition==0xd6ff && !response);
    definition=0;assert(SmRoomsGrapple(active,&response,&definition,&flags));
    assert((definition!=0)==logic);
    assert(SmRoomsFrame(active,true,213,logic,true));memcpy(finished,active,sizeof(active));size_t n=SmRoomsSave(end,bound);assert(n);
    assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active));definition=response=0;flags=0;
    assert(SmRoomsGrapple(active,&response,&definition,&flags) && SmRoomsFrame(active,true,213,logic,true));
    size_t m=SmRoomsSave(again,bound);assert(n==m && !memcmp(end,again,n) && !memcmp(active,finished,sizeof(active)));
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("resident native grapple acquisition requires open connection and On logic, preserves Root-first NoInteract and restores exactly");
}
static const SmRoomImage *image(unsigned room) {
  const SmRoomScene *scene=SmRoomsScene();
  for (unsigned i=0; i<scene->count; ++i) if (scene->rooms[i].placement.room==room) return &scene->rooms[i];
  assert(0 && "handoff resident missing");return NULL;
}
static void image_vram(uint16_t *out,const SmRoomImage *in) {
  for (unsigned i=0; i<0x8000; ++i) out[i]=(uint16_t)SmShotWord(in->vram,2*i);
}
static void neighbor_pickups(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  static uint8_t previous[0x20000],checkpoint[0x20000],finished[0x20000];
  static uint16_t vram[0x8000],previous_vram[0x8000];
  for (unsigned mode=0; mode<3; ++mode) {
    bool logic=mode!=1;
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    const SmRoomImage *r=image(0x93aa);SmRoomPlacement entry=r->placement;
    memcpy(previous,active,sizeof(active));memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,0,false,NULL));
    put(0x998,8);put(0xaf6,40);put(0xafa,144);
    assert(SmRoomsFrame(active,true,213,logic,true));assert(root_door(1,6,1,false));
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    /* Seed a native small-energy drop immediately before departure. Only
     * native pickup execution may consume it or change the player's energy. */
    unsigned slot=34;
    const unsigned at[]={0x1997,0x1a03,0x1b47,0x1b8f,0x1bb3,0x1bd7,0x1aff,0x1b23,0x1a4b,0x1a93,0xf410};
    const unsigned value[]={0xf337,0xefe0,0xed8d,0x7fff,0x1010,0x3000,2,400,1,144,0xffff};
    for (unsigned i=0; i<sizeof(at)/sizeof(*at); ++i) put(at[i]+slot,(int)value[i]);
    put(0x198d,0x8000);
    memcpy(previous,active,sizeof(active));memcpy(previous_vram,vram,sizeof(vram));
    r=image(0x91f8);entry=r->placement;memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    put(0x998,8);put(0xaf6,2250);put(0xb10,2250);put(0xafa,400);put(0xb14,400);
    put(0x9c2,100);put(0x9c4,500);put(0xd32,0xc4f0);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,1,false,NULL));
    if (mode==2) assert(root_door(142,22,0,true));
    /* Save at a completed frame boundary, with the drop still out of range. */
    assert(SmRoomsFrame(active,true,213,logic,true));assert(SmShotWord(active,0x9c2)==100);
    put(0xaf6,2303);put(0xb10,2303);
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);
    assert(saved && end && again);size_t bytes=SmRoomsSave(saved,bound);assert(bytes);
    memcpy(checkpoint,active,sizeof(active));size_t final_bytes=0;
    for (unsigned pass=0; pass<2; ++pass) {
      if (pass) { assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active)); }
      for (unsigned i=0; i<3; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
      assert(SmShotWord(active,0x9c2)==(mode==0 ? 105 : 100));
      if (mode) assert(SmShotWord(image(0x93aa)->ram,0x1a03+slot)==0xefe0);
      size_t n=SmRoomsSave(pass ? again : end,bound);assert(n);
      if (!pass) { final_bytes=n;memcpy(finished,active,sizeof(active)); }
      else assert(n==final_bytes && !memcmp(end,again,n) && !memcmp(active,finished,sizeof(active)));
    }
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("neighbor native pickups reward once through open door; closed door and logic Off retain drops; exact whole-world restore");
}
static void world_actor_blocks(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  static uint8_t previous[0x20000],checkpoint[0x20000],finished[0x20000],foreign[0x20000];
  static uint16_t vram[0x8000],previous_vram[0x8000];
  memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
  for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,true,true));
  const SmRoomImage *r=image(0x93aa);SmRoomPlacement entry=r->placement;
  memcpy(previous,active,sizeof(active));memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
  assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,0,false,NULL));
  put(0x998,8);put(0xaf6,40);put(0xafa,144);
  assert(SmRoomsFrame(active,true,213,true,true));assert(root_door(1,6,1,false));
  for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,true,true));
  unsigned neighbor_block=8*SmShotWord(active,0x7a5)+2;
  put(0x10002+2*neighbor_block,0xa123);active[0x16402+neighbor_block]=15;
  memset(active+SM_ENEMY_POOL,0,2048);memset(active+0x1997,0,36);
  memcpy(previous,active,sizeof(active));memcpy(previous_vram,vram,sizeof(vram));
  r=image(0x91f8);entry=r->placement;memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
  put(0x998,8);put(0xaf6,2250);put(0xafa,400);
  assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,1,false,NULL));assert(SmRoomsFrame(active,true,213,true,true));
  assert(SmShotWord(image(0x93aa)->ram,0x10002+2*neighbor_block)==0xa123);
  unsigned index=31*64,alias=24*144+146;
  put(0xe54,(int)index);put(SM_ENEMY_POOL+index,0xe87f);put(0xf7a+index,2332);put(0xf7e +index,400);
  put(0xf82+index,8);put(0xf84+index,8);put(0x18,2337);put(0x1a,2344);put(0x1c,1);put(0x1e,1);
  put(0x10002+2*alias,0xa456);active[0x16402+alias]=15;
  size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
  size_t bytes=SmRoomsSave(saved,bound);assert(bytes);memcpy(checkpoint,active,sizeof(active));size_t final_bytes=0;
  for (unsigned pass=0; pass<2; ++pass) {
    if (pass) { assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active)); }
    uint16_t tile_index=(uint16_t)(2*alias);
    assert(SmRoomsEnemyBlock(active,active,0,0,true,&tile_index)==0);
    assert(SmShotWord(active,0x10002+2*alias)==0xa456);
    assert(SmRoomsFrame(active,true,213,true,true));r=image(0x93aa);
    assert(SmShotWord(r->ram,0x10002+2*neighbor_block)==0x123);
    size_t n=SmRoomsSave(pass ? again : end,bound);assert(n);
    if (!pass) { final_bytes=n;memcpy(finished,active,sizeof(active)); }
    else assert(n==final_bytes && !memcmp(end,again,n) && !memcmp(active,finished,sizeof(active)));
  }
  memcpy(foreign,image(0x93aa)->ram,sizeof(foreign));
  SmShotPut(foreign,0xe54,(int)index);SmShotPut(foreign,SM_ENEMY_POOL+index,0xe87f);
  SmShotPut(foreign,0xf7a+index,1);SmShotPut(foreign,0xf7e +index,144);SmShotPut(foreign,0xf82+index,8);SmShotPut(foreign,0xf84+index,8);
  SmShotPut(foreign,0x18,-9);SmShotPut(foreign,0x1a,-24);SmShotPut(foreign,0x1c,1);SmShotPut(foreign,0x1e,1);
  unsigned root_block=24*144+142;put(0x10002+2*root_block,0xa234);active[0x16402+root_block]=15;
  uint16_t tile_index=0xfffe;assert(SmRoomsEnemyBlock(active,foreign,2304,256,true,&tile_index)==0);
  assert(SmShotWord(active,0x10002+2*root_block)==0x234 && SmShotWord(foreign,0xf7a+index)==1);
  free(saved);free(end);free(again);SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("actor reactions reach both room owners; native breakable blocks change only their real room; exact world restore");
}
static void world_power_bombs(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  for (unsigned enabled=0; enabled<2; ++enabled) {
    bool logic=enabled!=0;memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    unsigned cap=0x10002+2*(22*144+142);active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    const uint8_t *ram=hall();uint8_t closed[2048];memcpy(closed,ram+0xf78,sizeof(closed));
    put(0xa78,1);put(0xce2,2290);put(0xce4,400);put(0xcea,255<<8);
    for (unsigned i=0; i<5; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    assert(!memcmp(closed,hall()+0xf78,sizeof(closed)));
    put(0xa78,0);put(0xcea,0);active[cap+1]&=15;
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    ram=hall();unsigned target=0,health=0;
    if (logic) {
      for (unsigned i=0; i<32; ++i) {
        unsigned at=0xf78+64*i,id=SmShotWord(ram,at);if (!id || id==0xdaff) continue;
        unsigned vulnerability=Read(NULL,0xa0003cu+id) | Read(NULL,0xa0003du+id)<<8;
        unsigned power=Read(NULL,0xb4000fu+(vulnerability ? vulnerability : 0xec1c));
        if (power!=255 && (power&127) && SmShotWord(ram,at+2)<230 && !SmShotWord(ram,at+40)) { target=at;break; }
      }
      assert(target);health=SmShotWord(ram,target+20);assert(health);
      put(0xce4,(int)SmShotWord(ram,target+6)+256);
    }
    put(0xa78,0);put(0xcea,255<<8); /* ordinary, unfrozen native blast */
    static uint8_t checkpoint[0x20000],finished[0x20000];memcpy(checkpoint,active,sizeof(active));
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes);
    assert(SmRoomsFrame(active,true,213,logic,true));
    if (logic) assert(!SmShotWord(hall(),target) || SmShotWord(hall(),target+20)<health);
    else for (unsigned i=0; i<32; ++i) assert(!SmShotWord(hall(),0xf78+64*i));
    size_t final_bytes=SmRoomsSave(end,bound);assert(final_bytes);memcpy(finished,active,sizeof(active));
    unsigned result=logic ? SmShotWord(hall(),target+20) : 0;
    for (unsigned i=0; i<5; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    if (logic) assert(SmShotWord(hall(),target+20)==result);
    assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active));
    assert(SmRoomsFrame(active,true,213,logic,true));size_t repeated=SmRoomsSave(again,bound);
    assert(repeated==final_bytes && !memcmp(end,again,final_bytes) && !memcmp(active,finished,sizeof(active)));
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("native world power-bomb damage requires open connection and logic On; closed/Off, repeat-hit immunity and exact blast restore pass");
}
static void active_rules(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  for (unsigned enabled=0; enabled<2; ++enabled) {
    bool logic=enabled!=0;memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    for (unsigned slot=30; slot<32; ++slot) {
      unsigned index=slot*64;put(SM_ENEMY_POOL+index,0xe87f);put(0xf7a+index,slot==30 ? 2200 : 2299);put(0xf7e +index,400);
      assert(SmRoomsActiveRules(active,slot)==(SM_ROOM_SIMULATES|SM_ROOM_INTERACTS));
    }
    put(0xf7a+31*64,2308);
    for (unsigned ep=16; ep<18; ++ep) {
      put(0x1997+2*ep,0x9db0);put(0x1a4b+2*ep,2299);put(0x1a93+2*ep,400);
      put(0x1bd7+2*ep,ep==16 ? 0x2000 : 0x14);put(0x1bb3+2*ep,ep==16 ? 0 : 0x0404);
      assert(SmRoomsActiveRules(active,32+ep)==(SM_ROOM_SIMULATES|SM_ROOM_INTERACTS));put(0x1a4b+2*ep,2308);
    }
    unsigned expected=logic ? SM_ROOM_SIMULATES|SM_ROOM_INTERACTS : 0;
    assert(SmRoomsActiveRules(active,31)==expected && SmRoomsActiveRules(active,49)==expected);
    assert(SmRoomsActiveRules(active,48)==(logic ? expected : SM_ROOM_SIMULATES));
    for (unsigned list=0; list<2; ++list) {
      unsigned base=list ? 0x17ec : 0x17ac;put(base,30*64);put(base+2,31*64);put(base+4,65535);put(list ? 0x17a6 : 0x17a4,4);
    }
    assert(SmRoomsFilterActiveQueues(active));
    assert(SmShotWord(active,0x17a4)==(logic ? 4u : 2u) && SmShotWord(active,0x17a6)==(logic ? 4u : 2u));
    assert(SmShotWord(active,SM_ENEMY_POOL+31*64)==0xe87f && SmShotWord(active,0x1997+34)==0x9db0);
    unsigned cap=0x10002+2*(22*144+142);active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    assert(SmRoomsActiveRules(active,30)==(SM_ROOM_SIMULATES|SM_ROOM_INTERACTS));
    assert(SmRoomsActiveRules(active,31)==(logic ? SM_ROOM_SIMULATES : 0));
    assert(SmRoomsActiveRules(active,49)==(logic ? SM_ROOM_SIMULATES : 0));
    assert(SmRoomsActiveRules(active,48)==SM_ROOM_SIMULATES);
    put(SM_ENEMY_POOL+31*64,0xe1ff);
    assert(SmRoomsActiveRules(active,31)==SM_ROOM_SIMULATES); /* visual NPC stays live behind the closed foreign door */
    put(0xe54,31*64);put(0x1997+30,0x9db0);put(0x1a4b+30,2308);put(0x1a93+30,400);put(0x1bd7+30,0x14);put(0x1bb3+30,0x0404);
    SmRoomsEntityBorn(active,active,0,0,47,1);
    assert(SmRoomsActiveRules(active,47)==SM_ROOM_SIMULATES); /* native visual child inherits room/role */
    put(SM_ENEMY_POOL+31*64,0xe87f);assert(SmRoomsActiveRules(active,31)==(logic ? SM_ROOM_SIMULATES : 0));
    assert(SmRoomsFilterActiveQueues(active));assert(SmShotWord(active,0x17a4)==(logic ? 4u : 2u) && SmShotWord(active,0x17a6)==2);
    put(0x17ac,31*64);put(0x17ae,65535);put(0x17a4,2);put(0x17ec,65535);put(0x17a6,0);
    put(SM_ENEMY_POOL+31*64,0xdaff);assert(SmRoomsFilterActiveQueues(active));assert(SmShotWord(active,0x17a4)==2);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("active resource slots follow spatial On/Off and closed-door rules; queues retain occupied slots, Root actors, native reserved slots and visual FX");
}
static void resource_retention(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  static uint8_t previous[0x20000],checkpoint[0x20000],finished[0x20000];
  static uint16_t vram[0x8000],previous_vram[0x8000];
  for (unsigned mode=0; mode<2; ++mode) {
    bool logic=mode==0;
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    const SmRoomImage *r=image(0x93aa);SmRoomPlacement entry=r->placement;
    memcpy(previous,active,sizeof(active));memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,0,false,NULL));
    put(0x998,8);put(0xaf6,40);put(0xafa,139);
    assert(SmRoomsFrame(active,true,213,logic,true));assert(root_door(1,6,1,false));
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    /* Position an already-crossed native spit in Landing Site, far enough
     * from its resource room that the latter is outside the preview query. */
    unsigned slot=34;
    const unsigned at[]={0x1997,0x1a03,0x1b47,0x1b6b,0x1b8f,0x1bb3,0x1bd7,0x1ab7,0x1adb,0x1a27,0x1a6f,0x1a4b,0x1a93,0x19bb,0xf380};
    const unsigned value[]={0x9db0,0x9e1e,0x9dda,0x8420,0x7fff,0x0404,0x14,0xfc00,0,0,0,(uint16_t)-448,122,0,0};
    for (unsigned i=0; i<sizeof(at)/sizeof(*at); ++i) put(at[i]+slot,(int)value[i]);
    put(0x198d,0x8000);
    memcpy(previous,active,sizeof(active));memcpy(previous_vram,vram,sizeof(vram));
    r=image(0x91f8);entry=r->placement;memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    put(0x998,8);put(0xaf6,1800);put(0xb10,1800);put(0xafa,400);put(0xb14,400);
    put(0x911,1600);put(0x915,256);put(0x9c2,500);put(0x9c4,500);put(0x18a8,0);put(0x18aa,0);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,1,false,NULL));
    assert(SmRoomsFrame(active,true,213,logic,true));
    put(0x911,1600-SmRoomsScene()->camera_dx);
    assert(SmRoomsFrame(active,true,213,logic,true));
    for (unsigned i=0; i<SmRoomPreviewCount(); ++i) {
      SmRoomPlacement p;assert(SmRoomPreviewPlacement(i,&p));assert(p.room!=0x93aa);
    }
    r=image(0x93aa);assert(r->object_rooms[49]==0x91f8);
    assert((int16_t)SmShotWord(r->ram,0x1a4b+slot)<-448);
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes && SmRoomsValidate(saved,bytes));memcpy(checkpoint,active,sizeof(active));
    unsigned steps=0;
    for (; steps<30 && SmShotWord(active,0x9c2)==500; ++steps) assert(SmRoomsFrame(active,true,213,logic,true));
    assert(SmShotWord(active,0x9c2)==480);
    /* Once the transferred object is consumed, its invisible resource pool
     * must be released rather than accumulating dormant rooms forever. */
    assert(SmRoomsFrame(active,true,213,logic,true));++steps;
    for (unsigned i=0; i<SmRoomsScene()->count; ++i) assert(SmRoomsScene()->rooms[i].placement.room!=0x93aa);
    size_t final_bytes=SmRoomsSave(end,bound);assert(final_bytes);memcpy(finished,active,sizeof(active));
    assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active));
    for (unsigned i=0; i<steps; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    size_t repeated_bytes=SmRoomsSave(again,bound);
    assert(repeated_bytes==final_bytes && !memcmp(end,again,final_bytes) && !memcmp(active,finished,sizeof(active)));
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("foreign native projectile retains its invisible resource room, hits once On/Off, releases consumed pool, and restores exactly");
}
static void retained_projectile(const uint8_t *rom) {
  if (SmShotWord(original,0x79b)!=0x91f8) return;
  static uint8_t previous[0x20000],checkpoint[0x20000],finished[0x20000];
  static uint16_t vram[0x8000],previous_vram[0x8000];
  for (unsigned mode=0; mode<3; ++mode) {
    bool logic=mode==0;
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    const SmRoomImage *r=image(0x93aa);SmRoomPlacement entry=r->placement;
    memcpy(previous,active,sizeof(active));memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,0,false,NULL));
    put(0x998,8);put(0xaf6,40);put(0xafa,139);put(0x9c2,500);put(0x9c4,500);put(0x18a8,0);put(0x18aa,0);
    assert(SmRoomsFrame(active,true,213,logic,true));
    assert(root_door(1,6,1,false));
    for (unsigned i=0; i<60; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    assert(SmRoomsScene()->open_rooms);
    /* A native moving projectile is a setup prerequisite. Its actual private
     * cartridge movement, terrain reaction and player damage are the result. */
    unsigned slot=34;
    const unsigned at[]={0x1997,0x1a03,0x1b47,0x1b6b,0x1b8f,0x1bb3,0x1bd7,0x1ab7,0x1adb,0x1a27,0x1a6f,0x1a4b,0x1a93,0x19bb,0xf380};
    const unsigned value[]={0x9db0,0x9e1e,0x9dda,0x8420,0x7fff,0x0404,0x14,0xfc00,0,0,0,40,122,0,0};
    for (unsigned i=0; i<sizeof(at)/sizeof(*at); ++i) put(at[i]+slot,(int)value[i]);
    put(0x198d,0x8000);
    if (mode==2) put(0x1a4b+slot,4);
    assert(SmRoomsFrame(active,true,213,logic,true));
    if (mode==2) { put(0x1a4b+slot,-4);assert(SmRoomsFrame(active,true,213,logic,true)); }
    memcpy(previous,active,sizeof(active));memcpy(previous_vram,vram,sizeof(vram));
    r=image(0x91f8);entry=r->placement;memcpy(active,r->ram,sizeof(active));image_vram(vram,r);
    put(0x998,8);put(0xaf6,2280);put(0xafa,400);put(0x9c2,500);put(0x9c4,500);put(0x18a8,0);put(0x18aa,0);
    assert(SmRoomsHandoff(previous,previous_vram,active,vram,&entry,1,false,NULL));
    assert(SmRoomsFrame(active,true,213,logic,true));r=image(0x93aa);
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*end=malloc(bound),*again=malloc(bound);assert(saved && end && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes && SmRoomsValidate(saved,bytes));memcpy(checkpoint,active,sizeof(active));
    bool crossed=r->object_rooms[49]==0x91f8;unsigned steps=0;
    for (unsigned frame=0; frame<20; ++frame) {
      assert(SmRoomsFrame(active,true,213,logic,true));r=image(0x93aa);
      ++steps;
      if (r->object_rooms[49]==0x91f8) crossed=true;
      if (mode==1) assert((int16_t)SmShotWord(r->ram,0x1a4b+slot)==40 && !r->object_rooms[49]);
      if (SmShotWord(active,0x9c2)<500) break;
    }
    if (mode==1) assert(!crossed && SmShotWord(active,0x9c2)==500);
    else {
      if (!crossed || SmShotWord(active,0x9c2)>=500)
        fprintf(stderr,"retained mode%u crossed%u hp%u id%04x x%d y%d owner%04x\n",mode,crossed,SmShotWord(active,0x9c2),
            SmShotWord(r->ram,0x1997+slot),(int16_t)SmShotWord(r->ram,0x1a4b+slot),
            (int16_t)SmShotWord(r->ram,0x1a93+slot),r->object_rooms[49]);
      assert(crossed && SmShotWord(active,0x9c2)<500);
    }
    size_t final_bytes=SmRoomsSave(end,bound);assert(final_bytes);memcpy(finished,active,sizeof(active));
    assert(SmRoomsLoad(saved,bytes));memcpy(active,checkpoint,sizeof(active));
    for (unsigned i=0; i<steps; ++i) assert(SmRoomsFrame(active,true,213,logic,true));
    size_t repeated_bytes=SmRoomsSave(again,bound);
    assert(repeated_bytes==final_bytes && !memcmp(end,again,final_bytes) && !memcmp(active,finished,sizeof(active)));
    free(saved);free(end);free(again);
  }
  SmRoomsSetDoorEvent(NULL);memcpy(active,original,sizeof(active));
  puts("retained native projectile crosses into Root and damages Samus; Off freezes neighbors but preserves already-crossed objects; exact midflight restore");
}
static void upward_arrival(const uint8_t *rom,const char *path) {
  static uint8_t arrival[0x20000],previous[0x20000],after[0x20000];
  static uint16_t vram[0x8000];
  FILE *f=fopen(path,"rb");assert(f && fread(arrival,1,sizeof(arrival),f)==sizeof(arrival));fclose(f);
  bool spore=SmShotWord(original,0x79b)==0x9d9c;
  assert(spore ? SmShotWord(arrival,0x79b)==0x9dc7 :
      SmShotWord(original,0x79b)==0xcefb && SmShotWord(arrival,0x79b)==0xcfc9);
  unsigned door=spore ? 0x8e3e : 0xa330;
  int source_x=spore ? 896 : 128,arrival_x=spore ? 128 : 384;
  int arrival_y=spore ? 764 : 2044,inner_frame=spore ? 720 : 1984;
  for (unsigned logic=0;logic<2;++logic) {
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);SmRoomsSetDoorEvent(root_door);
    put(0xaf6,source_x);put(0xafa,18);put(0xb36,1);put(0x911,spore ? 768 : 0);put(0x915,0);
    for (unsigned i=0;i<60;++i) assert(SmRoomsFrame(active,true,43,logic!=0,true));
    assert(SmRoomsUpwardDoorCarry(active));
    /* A captured departure must restore before any preview has rendered.
     * Its outgoing door is verified against authored ROM metadata. */
    size_t cold_bound=SmRoomsStateBound();void *cold=malloc(cold_bound);assert(cold);
    size_t cold_bytes=SmRoomsSave(cold,cold_bound);assert(cold_bytes);
    SmRoomsSetRom(rom,0x300000);
    assert(SmRoomsValidate(cold,cold_bytes) && SmRoomsLoad(cold,cold_bytes));
    assert(SmRoomsUpwardDoorCarry(active));free(cold);
    SmRoomPlacement destination;assert(SmRoomsDoor((uint16_t)door,&destination));
    put(0xafa,-4);memcpy(previous,active,sizeof(active));
    memcpy(active,arrival,sizeof(active));put(0xaf6,arrival_x);put(0xafa,arrival_y);put(0xb36,1);
    /* The seamless loader now leaves a real upward arrival open while the
     * feet cross; reproduce that native PLM operation in this owned ROM VM. */
    assert(SmRoomsHandoff(previous,vram,active,vram,&destination,3,false,NULL));
    if (spore) assert(root_door(6,46,2,false));
    assert(SmRoomsFrame(active,true,43,logic!=0,true));
    if (spore && !SmRoomsUpwardDoorCarry(active)) {
      size_t n=SmRoomsStateBound();uint32_t *h=malloc(n);assert(h);assert(SmRoomsSave(h,n));
      fprintf(stderr,"Spore arrival root=%04x door=%04x carry=%04x phase=%u sourceY=%d bottom=%d incoming=%04x x=%u y=%u ry=%u\n",
          h[3],SmShotWord(active,0x78d),h[11],SmDoorPhase(Read,NULL,active,6,46),(int16_t)SmShotWord(previous,0xafa),destination.bottom,destination.incoming,SmShotWord(active,0xaf6),SmShotWord(active,0xafa),SmShotWord(active,0xb00));free(h);
    }
    assert(SmRoomsUpwardDoorCarry(active)); /* regression: carry survives center handoff */
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*again=malloc(bound);assert(saved && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes && SmRoomsValidate(saved,bytes));
    memcpy(after,active,sizeof(active));
    memcpy(again,saved,bytes);((uint32_t *)again)[11]=0xa324; /* valid horizontal header is no upward phase */
    assert(!SmRoomsValidate(again,bytes) && !SmRoomsLoad(again,bytes));
    assert(SmRoomsSave(again,bound)==bytes && !memcmp(saved,again,bytes));
    put(0xb36,2);assert(SmRoomsUpwardDoorCarry(active)); /* released jump is automatic transit */
    put(0x998,15);assert(!SmRoomsUpwardDoorCarry(active));put(0x998,8);assert(SmRoomsUpwardDoorCarry(active));
    unsigned closures=root_door_closures;
    put(0xafa,inner_frame-(int)SmShotWord(active,0xb00)-1);assert(!SmRoomsUpwardDoorCarry(active));
    assert(root_door_closures==closures); /* queries do not run native PLMs */
    assert(SmRoomsFrame(active,true,43,logic!=0,true));
    assert(root_door_closures==closures+1); /* close after the feet clear */
    put(0xafa,arrival_y);put(0xb36,1);assert(!SmRoomsUpwardDoorCarry(active)); /* one transit, no auto-bounce */
    assert(SmRoomsLoad(saved,bytes));memcpy(active,after,sizeof(active));assert(SmRoomsUpwardDoorCarry(active));
    assert(SmRoomsSave(again,bound)==bytes && !memcmp(saved,again,bytes));
    put(0xaf6,arrival_x-44);assert(!SmRoomsUpwardDoorCarry(active));
    assert(SmRoomsLoad(saved,bytes));memcpy(active,after,sizeof(active));
    assert(SmRoomsFrame(active,false,43,logic!=0,true) && !SmRoomsUpwardDoorCarry(active));
    free(saved);free(again);
  }
  SmRoomsSetDoorEvent(NULL);
  puts("Native upward cap: capture, full-body arrival, deferred closure, released jump, pause, exact phase restore and one-shot cancellation pass On/Off");
}
int main(int argc,char **argv) {
  if (argc!=3 && argc!=4 && argc!=5) return 2;
  samples();
  uint8_t *rom=malloc(0x300000); assert(rom);
  FILE *f=fopen(argv[1],"rb"); assert(f); assert(fread(rom,1,0x300000,f)==0x300000); fclose(f);
  cartridge=rom;
  SmRoomsSetEnemyReaction(root_enemy);
  f=fopen(argv[2],"rb"); assert(f); assert(fread(active,1,sizeof(active),f)==sizeof(active)); fclose(f);
  memcpy(original,active,sizeof(active));
  if (argc==4 && !strcmp(argv[3],"planar")) {
    SmRoomsSetDoorEvent(root_door);
    nonplanar_save_return(rom);morph_entrance(rom);
    SmRoomsSetRom(NULL,0);free(rom);return 0;
  }
  if (argc==5 && !strcmp(argv[4],"upward")) { upward_arrival(rom,argv[3]);SmRoomsSetRom(NULL,0);free(rom);return 0; }
  if (SmShotWord(original,0x79b)==0xdf45 && (original[0x56]&7)==7) {
    for (unsigned logic=0; logic<2; ++logic) {
      memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
      assert(SmRoomsFrame(active,true,43,logic!=0,true));
      put(0xaf6,254);put(0xafa,651);put(0xafe,6);
      assert(SmRoomsEntryFrameAir(active,1));
      put(0xaf6,210);assert(!SmRoomsEntryFrameAir(active,1));put(0xaf6,254);
      assert(!SmRoomsEntryFrameAir(active,0));
      assert(SmRoomsCollisionBlock(active,15,40)==0);
      assert(SmRoomsCollisionBlock(active,15,42)!=0);
      put(0xaf6,234);assert(SmRoomsCollisionBlock(active,15,40)==-1);
      put(0xaf6,254);put(0x78d,0);assert(SmRoomsCollisionBlock(active,15,40)==-1);
    }
    puts("actual Ceres Mode7 incoming scenic wall admits a straddling body only; cleared body, unrelated wall and wrong entry stay solid, On/Off");
    SmRoomsSetRom(NULL,0);free(rom);return 0;
  }
  for (unsigned logic=0; logic<2; ++logic) {
    SmRoomsSetRom(rom,0x300000);
    for (unsigned frame=0; frame<60; ++frame) assert(SmRoomsFrame(active,true,213,logic!=0,true));
    const SmRoomScene *scene=SmRoomsScene(); assert(scene && scene->count && scene->logic==logic);
    if (!logic) for (unsigned i=0; i<scene->count; ++i) for (unsigned slot=0; slot<32; ++slot)
      assert(!scene->rooms[i].ram[0xf78+slot*64] && !scene->rooms[i].ram[0xf79+slot*64]);
    size_t bound=SmRoomsStateBound(); void *saved=malloc(bound),*a=malloc(bound),*b=malloc(bound); assert(saved && a && b);
    size_t bytes=SmRoomsSave(saved,bound); assert(bytes && SmRoomsValidate(saved,bytes));
    assert(!SmRoomsLoad(saved,bytes-1));
    assert(SmRoomsFrame(active,true,213,logic!=0,true)); size_t na=SmRoomsSave(a,bound); assert(na);
    assert(SmRoomsLoad(saved,bytes));
    assert(SmRoomsFrame(active,true,213,logic!=0,true)); size_t nb=SmRoomsSave(b,bound); assert(nb==na && !memcmp(a,b,na));
    assert(!memcmp(active,original,sizeof(active)));
    if (active[0x79b]==0xf8 && active[0x79c]==0x91 &&
        original[0xaf7]==8 && original[0xafa]>=0x60 && original[0xafb]==1) {
      SmRoomPlacement destination; uint16_t door=0;
      assert(SmRoomsCollisionBlock(active,143,24)==0);
      assert(SmRoomsCollisionBlock(active,144,24)==0);
      assert(SmRoomsCollisionBlock(active,145,24)==0);
      assert(SmRoomsCollisionBlock(active,144,21)==16);
      SmEprojTile tile;
      assert(SmRoomsEprojTile(active,active,0,0,143,24,&tile) && !(tile.tile>>12));
      assert(SmRoomsEprojTile(active,active,0,0,145,24,&tile) && (tile.tile>>12)<8);
      put(0xaf6,2303); put(0xafa,400);
      assert(!SmRoomsCrossing(active,&door,&destination));
      put(0xaf6,2304);
      assert(SmRoomsCrossing(active,&door,&destination) && door==0x893a &&
          destination.room==0x93aa && destination.x==2304 && destination.y==256);
      memcpy(active,original,sizeof(active));
      /* At 4:3 the native camera stops before the continuous doorway. Keep
       * the body visible and move presentation by the same two pixels per
       * tick, rather than waiting for an offscreen center crossing. */
      int previous_camera=0;
      for (int x=2290; x<2304; x+=2) {
        put(0xaf6,x);
        assert(SmRoomsFrame(active,true,0,logic!=0,true));
        int camera=SmRoomsScene()->camera_dx;
        assert(abs(camera-previous_camera)<=2);
        assert(x-2048-camera<=243);
        previous_camera=camera;
      }
      memcpy(active,original,sizeof(active));
      /* A source closing event must retain the real opposing cap collision.
       * This fixture changes the source tile only; native paired PLMs close
       * the resident face and the border query must then report solid. */
      unsigned cap=0x10002+2*(22*144+142);
      active[cap+1]=(uint8_t)((active[cap+1]&15)|0xc0);
      for (unsigned frame=0; frame<60; ++frame) assert(SmRoomsFrame(active,true,213,logic!=0,true));
      assert(SmRoomsCollisionBlock(active,145,24)==16);
      assert(SmRoomsEprojTile(active,active,0,0,145,24,&tile) && (tile.tile>>12)>=8);
      memcpy(active,original,sizeof(active));
      puts("open portal samples, exact center-crossing ownership and closed opposing cap collision pass");
    }
    printf("logic %s: %u resident rooms, 60 native ticks, exact whole-manager save/load continuation; active RAM unchanged\n",logic ? "On" : "Off",SmRoomsScene()->count);
    free(saved); free(a); free(b);
  }
  world_shots(rom);
  uncapped_entrance(rom);
  morph_entrance(rom);
  nonplanar_save_return(rom);
  world_combat(rom);
  world_grapple(rom);
  neighbor_pickups(rom);
  world_actor_blocks(rom);
  active_rules(rom);
  world_power_bombs(rom);
  retained_projectile(rom);
  resource_retention(rom);
  if (SmShotWord(original,0x79b)==0x91f8) {
    static uint16_t native_vram[0x8000];
    memcpy(active,original,sizeof(active));SmRoomsSetRom(rom,0x300000);
    assert(SmRoomsFrame(active,true,213,true,false));
    unsigned n=0;const SmWorldDoor *doors=SmRoomPreviewDoors(0x91f8,&n);bool found=false;
    for (unsigned i=0;i<n;++i) {
      SmRoomPlacement destination;
      if (SmRoomsDoor(doors[i].definition,&destination)) { put(0x78d,doors[i].definition);found=true;break; }
    }
    assert(found);put(0x998,9);
    SmRoomsNativeFrame(active,native_vram,true);assert(SmRoomsFrame(active,true,213,true,false));
    assert(SmRoomsScene()->native && SmRoomSceneValid(SmRoomsScene()));
    size_t bound=SmRoomsStateBound();void *saved=malloc(bound),*again=malloc(bound);assert(saved && again);
    size_t bytes=SmRoomsSave(saved,bound);assert(bytes && SmRoomsValidate(saved,bytes));
    assert(!SmRoomsValidate(saved,bytes-1));
    assert(SmRoomsLoad(saved,bytes) && SmRoomsScene()->native);
    assert(SmRoomsSave(again,bound)==bytes && !memcmp(saved,again,bytes));
    put(0x998,8);SmRoomsNativeFrame(active,native_vram,true);
    assert(SmRoomsFrame(active,true,213,true,false) && !SmRoomsScene()->native);
    free(saved);free(again);memcpy(active,original,sizeof(active));
    puts("native transition owns departing resources and restores them byte-exactly; truncated images rejected and gameplay releases the cache");
  }
  if (argc==4) {
    f=fopen(argv[3],"rb"); assert(f); assert(fread(original,1,sizeof(original),f)==sizeof(original)); fclose(f);
    assert((original[0x79b] | original[0x79c]<<8)==0x96ba);
    assert((original[0xb36] | original[0xb37]<<8)==1); /* captured cartridge up-state */
    for (unsigned logic=0; logic<2; ++logic) {
      memcpy(active,original,sizeof(active)); SmRoomsSetRom(rom,0x300000);
      put(0xaf6,384); put(0xafa,18);
      for (unsigned frame=0; frame<60; ++frame) assert(SmRoomsFrame(active,true,213,logic!=0,true));
      put(0xb36,2); assert(!SmRoomsUpwardDoorCarry(active));
      put(0xb36,0); assert(!SmRoomsUpwardDoorCarry(active)); put(0xb36,1);
      put(0xaf6,16); assert(!SmRoomsUpwardDoorCarry(active)); put(0xaf6,384);
      put(0x998,9); assert(!SmRoomsUpwardDoorCarry(active));
      put(0x998,8);assert(SmRoomsUpwardDoorCarry(active));
    }
    puts("up-door native carry requires an open pair, upward movement, aligned body and gameplay, On and Off");
  }
  SmRoomsSetRom(NULL,0); free(rom); return 0;
}
