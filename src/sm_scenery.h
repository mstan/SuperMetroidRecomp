/* Super Metroid presentation recipes. Coordinates name 16-pixel blocks in
 * the original room; all artwork comes from the currently loaded cartridge.
 * These recipes never alter the level, collision, scroll cells or PLMs. */
/* Vertical loading can leave a cap in the streamed tilemap after its
 * scroll origin changes. Read the live four-block span on both sides
 * of each hatch, including the native PLM's opening/closing tiles. */
static int scenery_hatch_left(const uint8_t *ram,int y) {
  switch (read16(ram,0x79b)) {
    case 0x96ba: return y>=0 && y<6*16 ? 22*16 : -1;   /* Climb */
    case 0x92fd: return y>=76*16 && y<80*16 ? 22*16 : -1; /* Parlor */
    case 0x962a: return y>=0 && y<6*16 ? 6*16 : -1;    /* Red Brinstar elevator */
    case 0x948c: return y>=44*16 && y<48*16 ? 22*16 : -1; /* Crateria Kihunter */
    case 0x9d9c: case 0xafce: return y>=0 && y<6*16 ? 54*16 : -1;
    case 0x9dc7: case 0xb139: return y>=42*16 && y<48*16 ? 6*16 : -1;
    case 0xab8f: return y>=32*16 && y<38*16 ? 102*16 : -1;
    case 0xab07: return y>=74*16 && y<80*16 ? 6*16 : -1;
    case 0xa471: return y>=16*16 && y<22*16 ? 22*16 : -1;
    case 0xa4da: return y>=10*16 && y<16*16 ? 6*16 : -1;
    case 0xa56b: return y>=22*16 && y<26*16 ? 28*16 : -1;
    case 0xa6e2: return y>=6*16 && y<10*16 ? 0 : -1;
    case 0xda60: return y>=6*16 && y<10*16 ? 28*16 : y>=22*16 && y<26*16 ? 0 : -1;
    case 0xd9aa: return y>=6*16 && y<10*16 ? 12*16 : -1;
    case 0xd78f: return y>=38*16 && y<42*16 ? 0 : -1;
    case 0xd48e: return y>=0 && y<6*16 ? 6*16 : -1;
    case 0xa59f: return y>=22*16 && y<26*16 ? 0 : -1;
    case 0xcc6f: return y>=6*16 && y<10*16 ? 76*16 : -1;
    case 0xcd13: return y>=6*16 && y<10*16 ? 0 : -1;
    default: return -1;
  }
}
static bool scenery_hatch_frame(const uint8_t *ram,int x,int y) {
  if (read16(ram,0x79b)==0xa59f && x>=28*16 && x<32*16 &&
      y>=22*16 && y<26*16) return foreground_room_visible(ram);
  int left=scenery_hatch_left(ram,y);
  return left>=0 && x>=left && x<left+4*16 && foreground_room_visible(ram);
}
static bool scenery_hatch_line(const uint8_t *ram,int y) {
  return scenery_hatch_left(ram,y)>=0 && foreground_room_visible(ram);
}
typedef struct SmRockPattern {
  uint16_t room, x, y, expected;
} SmRockPattern;
static const SmRockPattern sm_rock_patterns[] = {
  {0x91f8,16,0,0x8111}, /* Landing Site: uninterrupted cave rock. */
  {0x92fd,16,0,0x8111}, /* Parlor. */
  {0x93fe,50,34,0x8111}, /* West Ocean. */
  {0x9461,0,0,0x8111}, /* The other side of the West Ocean hatch. */
  {0x948c,0,0,0x8111}, /* Kihunter shaft. */
  {0x95d4,0,4,0x8111}, /* Landing Site tunnel. */
  {0x99f9,9,0,0x82e1}, /* Crateria super missile shaft. */
  {0x975c,0,1,0x82e2}, /* Old Tourian pit. */
  {0xa1d8,1,2,0x805f}, /* Blue Brinstar missile pedestal. */
  {0x9f11,1,2,0x81e9}, /* Blue Brinstar vertical shaft. */
  {0x9f64,32,2,0x81eb}, /* Blue Brinstar climb. */
  {0x9e9f,127,34,0x81e9}, /* Morph Ball elevator. */
  {0xd30b,0,33,0x8210}, /* Maridia elevator, below the steel shaft. */
  {0xd27e,0,0,0x8210}, /* Upper sand passage. */
  {0xacb3,1,0,0x8164}, /* Bubble Mountain. */
  {0xb07a,1,0,0x8164}, /* Bubble passage to Speed Booster. */
  {0xa471,8,3,0x8131}, /* Kraid approach shaft plating. */
  {0xa4da,17,17,0x8131}, /* Lower passage outside the lair. */
  {0xd340,45,31,0x8210}, /* Plasma Spark: sandstone below the pocket. */
  {0xd387,0,0,0x8210}, /* The other side of the Plasma Spark hatch. */
};
typedef struct SmSceneryPortal {
  uint16_t room,door,destination;
  bool surroundings;
} SmSceneryPortal;
static const SmSceneryPortal sm_scenery_portals[]={
  {0x93fe,0x89e2,0x9461,true},{0x9461,0x8a12,0x93fe,true},
  {0xd340,0xa5b8,0xd387,false},{0xd387,0xa5d0,0xd340,false},
};
static const SmSceneryPortal *scenery_portal(const uint8_t *ram) {
  for (unsigned i=0;i<sizeof(sm_scenery_portals)/sizeof(*sm_scenery_portals);++i)
    if (sm_scenery_portals[i].room==read16(ram,0x79b)) return &sm_scenery_portals[i];
  return NULL;
}
typedef struct SmRockFill {
  uint16_t room, left, top, right, bottom, source_x, source_y, expected;
} SmRockFill;
static const SmRockFill sm_rock_fills[] = {
  {0x93fe,50,35,78,46,50,34,0x8111},
  {0x93fe,48,37,50,43,50,34,0x8111},
  {0x93fe,78,37,80,43,50,34,0x8111},
  {0xd340,49,0,63,22,45,31,0x8210},
  {0xd340,50,22,63,30,45,31,0x8210},
  {0xd340,48,21,50,27,45,31,0x8210},
};
typedef struct SmRockLayout {
  const uint8_t *rom;
  uint32_t source,compressed_hash;
  size_t compressed_size;
  uint16_t room,state;
  bool valid;
  uint16_t blocks[0x3200];
} SmRockLayout;
static SmRockLayout scenery_layouts[SM_ROOM_RESIDENTS+1];
static uint32_t scenery_hash(const uint8_t *bytes,size_t size) {
  uint32_t hash=2166136261u;
  for (size_t i=0;i<size;++i) hash=(hash^bytes[i])*16777619u;
  return hash;
}
static void scenery_prepare_layout(const uint8_t *ram,unsigned owner) {
  SmRockLayout *layout=&scenery_layouts[owner];
  unsigned room=read16(ram,0x79b),state=read16(ram,0x7bb);
  uint32_t expected=room==0x93fe ? 0x8c4b2363u : room==0xd340 ? 0xeb8d085cu :
      room==0xa59f ? 0xe63af215u : 0;
  if (!expected) { layout->valid=false;layout->compressed_size=0;return; }
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  unsigned width=room==0x93fe ? 128 : room==0xd340 ? 64 : 32;
  unsigned height=room==0xa59f ? 32 : 96;
  if (w!=width || h!=height) { layout->valid=false;layout->compressed_size=0;return; }
  const uint8_t *record=rom_bytes(0x8f,state,3);
  uint32_t address=record ? read16(record,0)|(uint32_t)record[2]<<16 : 0;
  const uint8_t *source=rom_bytes(address>>16,address&65535,1);
  if (!source) { layout->valid=false;layout->compressed_size=0;return; }
  size_t available=renderer_rom_size-(size_t)(source-renderer_rom);
  /* Observe loaded-image overlays as well as RAM changes. Only this named
   * room's declared compressed input is read; nothing scans the cartridge. */
  if (layout->rom==renderer_rom && layout->room==room && layout->state==state &&
      layout->source==address && layout->compressed_size && layout->compressed_size<=available &&
      scenery_hash(source,layout->compressed_size)==layout->compressed_hash) return;
  layout->rom=renderer_rom;layout->room=(uint16_t)room;layout->state=(uint16_t)state;
  layout->source=address;layout->valid=false;layout->compressed_size=0;
  uint8_t decoded[0x10000];size_t consumed=0;
  size_t size=SmWorldUnpack(scenery_rom_byte,&consumed,address,decoded,sizeof(decoded));
  if (consumed>available) return;
  layout->compressed_size=consumed;layout->compressed_hash=scenery_hash(source,consumed);
  size_t bytes=(size_t)w*h*2;
  if (size<bytes+2 || scenery_hash(decoded+2,bytes)!=expected) return;
  for (unsigned i=0;i<w*h;++i) layout->blocks[i]=read16(decoded,2+i*2);
  layout->valid=true;
}
static unsigned scenery_source(const uint8_t *ram,unsigned x,unsigned y,unsigned expected) {
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  if (!w || !h || (uint64_t)w*h>0x3200 || x>=w || y>=h) return 0;
  unsigned block=read16(ram,0x10002+2*(y*w+x));
  return block==expected ? block : 0;
}
static unsigned scenery_rock_pattern(const uint8_t *ram) {
  unsigned room=read16(ram,0x79b);
  for (unsigned i=0;i<sizeof(sm_rock_patterns)/sizeof(*sm_rock_patterns);++i) {
    const SmRockPattern *p=&sm_rock_patterns[i];
    if (p->room==room) return scenery_source(ram,p->x,p->y,p->expected);
  }
  return 0;
}
static bool scenery_back_cap(const uint8_t *ram,unsigned room,unsigned x,unsigned y,unsigned original,unsigned current) {
  /* These are the hidden reverse caps inside the two declared pockets.
   * Native opening draws replace their four cells; that animation must not
   * punch a hole in the visual continuation. Other changed cells still win. */
  unsigned cap_x=room==0x93fe && x==78 ? 78 : 49;
  unsigned cap_y=room==0x93fe ? 38 : room==0xd340 ? 22 : 0;
  if (!cap_y || x!=cap_x || y<cap_y || y>=cap_y+4) return false;
  unsigned row=y-cap_y,closed=row==0 || row==3 ? 12 : 44;
  if ((original&0x3ff)!=closed || (original>>12)!=(row ? 13 : 12)) return false;
  unsigned front=cap_x==78 ? 81 : 46;
  unsigned phase=SmDoorPhase(scenery_rom_byte,NULL,ram,front,cap_y);
  if (phase==SM_DOOR_SHUT) return false;
  unsigned blank=row==0 || row==3 ? 0x82 : 0xa2;
  if (current==0x00ff || current==(blank|(original&0xc00))) return true;
  for (unsigned frame=1;frame<=3;++frame)
    if (current==((row==0 || row==3 ? 0x8000 : 0)|(original&0xc00)|(closed+frame))) return true;
  return false;
}
/* The spike wall is a live destructible column. Each course disappears
 * with its own source, so a return after the collapse stays unobstructed. */
static unsigned scenery_spike_wall(const uint8_t *ram,int x,int y) {
  if (read16(ram,0x79b)!=0xa98d || x<0 || x>=32*16 || y<2*16 || y>=11*16 ||
      read16(ram,0x7a5)!=128 || read16(ram,0x7a7)!=16) return 0;
  unsigned by=(unsigned)y/16;
  /* Bubbles can cross the upper lip by one block. Its lifetime is
   * exactly that of the first destructible course below it. */
  unsigned row=by==2 ? 3 : by;
  if (!scenery_source(ram,34,row,0xa49c) || !scenery_source(ram,32,row,row&1 ? 0x8140 : 0x8120)) return 0;
  return scenery_source(ram,((unsigned)x/16)&1,by&1,(by&1 ? 0x8140 : 0x8120)+(((unsigned)x/16)&1));
}
static unsigned scenery_rock_fill(const uint8_t *ram,unsigned owner,int x,int y) {
  if (x<0 || y<0) return 0;
  /* The tunnel's roof and underside are empty solid courses with a
   * repeating cutout, rather than the all-blank filler used elsewhere. */
  if (read16(ram,0x79b)==0x95d4 && x<16*16 && y<16*16 &&
      read16(ram,0x7a5)==16 && read16(ram,0x7a7)==16 &&
      ((y<32 && scenery_source(ram,x/16,y/16,0x8844)) ||
       (y>=14*16 && scenery_source(ram,x/16,y/16,0x8044))))
    return scenery_source(ram,0,4,0x8111);
  unsigned room=read16(ram,0x79b),bx=(unsigned)x/16,by=(unsigned)y/16;
  const SmRockLayout *layout=&scenery_layouts[owner];
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  if (!layout->valid || layout->room!=room || layout->state!=read16(ram,0x7bb) ||
      !w || !h || (uint64_t)w*h>0x3200 || bx>=w || by>=h) return 0;
  unsigned original=layout->blocks[by*w+bx],current=read16(ram,0x10002+2*(by*w+bx));
  if (current!=original && !scenery_back_cap(ram,room,bx,by,original,current)) return 0;
  for (unsigned i=0;i<sizeof(sm_rock_fills)/sizeof(*sm_rock_fills);++i) {
    const SmRockFill *p=&sm_rock_fills[i];
    if (room==p->room && bx>=p->left && bx<p->right && by>=p->top && by<p->bottom)
      return scenery_source(ram,p->source_x,p->source_y,p->expected);
  }
  /* Each new ceiling piece follows one of the existing pieces, so the
   * original rock/destruction producer owns its lifetime, including reloads
   * into the defeated room. No synthetic boss/event flags are needed. */
  if (room==0xa59f && by==18 && bx>=17 && bx<30)
    return scenery_source(ram,2+bx-17,18,0x8109);
  return 0;
}
