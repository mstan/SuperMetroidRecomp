/* Presentation recipes at work (the tables: sm_room_art.h). All artwork comes
 * from the currently loaded cartridge. */
static bool scenery_hatch(const uint8_t *ram,int y,const int *x) {
  const SmRoomArt *art=g_sm_room_art;
  if (!art->hatch_count) return false;
  unsigned room=read16(ram,0x79b);
  for (unsigned i=0;i<art->hatch_count;++i) {
    const SmRoomHatch *h=&art->hatches[i];
    if (h->room==room && y>=h->top*16 && y<h->bottom*16 &&
        (!x || (*x>=h->left*16 && *x<h->left*16+4*16))) return foreground_room_visible(ram);
  }
  return false;
}
static bool scenery_hatch_frame(const uint8_t *ram,int x,int y) { return scenery_hatch(ram,y,&x); }
static bool scenery_hatch_line(const uint8_t *ram,int y) { return scenery_hatch(ram,y,NULL); }
static const SmSceneryPortal *scenery_portal(const uint8_t *ram) {
  const SmRoomArt *art=g_sm_room_art;
  for (unsigned i=0;i<art->portal_count;++i)
    if (art->portals[i].room==read16(ram,0x79b)) return &art->portals[i];
  return NULL;
}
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
  const SmRoomArt *art=g_sm_room_art;const SmRockLayoutId *known=NULL;
  for (unsigned i=0;i<art->layout_count && !known;++i) if (art->layouts[i].room==room) known=&art->layouts[i];
  if (!known) { layout->valid=false;layout->compressed_size=0;return; }
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  if (w!=known->width || h!=known->height) { layout->valid=false;layout->compressed_size=0;return; }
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
  if (size<bytes+2 || scenery_hash(decoded+2,bytes)!=known->hash) return;
  for (unsigned i=0;i<w*h;++i) layout->blocks[i]=read16(decoded,2+i*2);
  layout->valid=true;
}
static unsigned scenery_source(const uint8_t *ram,unsigned x,unsigned y,unsigned expected) {
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  if (!w || !h || (uint64_t)w*h>0x3200 || x>=w || y>=h) return 0;
  unsigned block=read16(ram,0x10002+2*(y*w+x));
  return block==expected ? block : 0;
}
static unsigned scenery_rock_pattern(const uint8_t *ram,uint16_t *top) {
  unsigned room=read16(ram,0x79b);
  for (unsigned i=0;i<g_sm_room_art->pattern_count;++i) {
    const SmRockPattern *p=&g_sm_room_art->patterns[i];
    if (p->room==room) { *top=p->top;return scenery_source(ram,p->x,p->y,p->expected); }
  }
  *top=0;return 0;
}
static bool scenery_back_cap(const uint8_t *ram,unsigned room,unsigned x,unsigned y,unsigned original,unsigned current) {
  /* These are the hidden reverse caps inside the two declared pockets.
   * Native opening draws replace their four cells; that animation must not
   * punch a hole in the visual continuation. Other changed cells still win. */
  const SmRoomArt *art=g_sm_room_art;const SmRockBackCap *cap=NULL;
  for (unsigned i=0;i<art->back_cap_count && !cap;++i) {
    const SmRockBackCap *c=&art->back_caps[i];
    if (c->room==room && c->x==x && y>=c->y && y<c->y+4u) cap=c;
  }
  if (!cap) return false;
  unsigned cap_y=cap->y;
  unsigned row=y-cap_y,closed=row==0 || row==3 ? 12 : 44;
  if ((original&0x3ff)!=closed || (original>>12)!=(row ? 13 : 12)) return false;
  unsigned phase=SmDoorPhase(scenery_rom_byte,NULL,ram,cap->front_x,cap_y);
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
  if (x<0 || x>=32*16 || y<2*16 || y>=11*16 || read16(ram,0x7a5)!=128 || read16(ram,0x7a7)!=16 ||
      !SmRoomIs(read16(ram,0x79b),SM_ROLE_SPIKE_WALL)) return 0;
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
  if ((foreground_roles[owner]&SM_ROLE_CUTOUT_ROCK) && x<16*16 && y<16*16 &&
      read16(ram,0x7a5)==16 && read16(ram,0x7a7)==16 &&
      ((y<32 && scenery_source(ram,x/16,y/16,0x8844)) ||
       (y>=14*16 && scenery_source(ram,x/16,y/16,0x8044))))
    return scenery_source(ram,0,4,0x8111);
  unsigned room=read16(ram,0x79b),bx=(unsigned)x/16,by=(unsigned)y/16;
  const SmRockLayout *layout=&scenery_layouts[owner];
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  /* Crateria's long tunnels use a flipped cutout on both outer courses.
   * Keep air, doors, water and any blocks changed by the room untouched. */
  if ((foreground_roles[owner]&SM_ROLE_CUTOUT_ROCK) && foreground_patterns[owner] &&
      w>16 && h && (uint64_t)w*h<=0x3200 && bx<w && by<h &&
      (by<foreground_pattern_tops[owner]+2u || by+2>=h) &&
      (read16(ram,0x10002+2*(by*w+bx))&0xf3ff)==0x8044)
    return foreground_patterns[owner];
  if (!layout->valid || layout->room!=room || layout->state!=read16(ram,0x7bb) ||
      !w || !h || (uint64_t)w*h>0x3200 || bx>=w || by>=h) return 0;
  unsigned original=layout->blocks[by*w+bx],current=read16(ram,0x10002+2*(by*w+bx));
  if (current!=original && !scenery_back_cap(ram,room,bx,by,original,current)) return 0;
  for (unsigned i=0;i<g_sm_room_art->fill_count;++i) {
    const SmRockFill *p=&g_sm_room_art->fills[i];
    if (room==p->room && bx>=p->left && bx<p->right && by>=p->top && by<p->bottom)
      return scenery_source(ram,p->source_x+(p->run ? bx-p->left : 0),p->source_y,p->expected);
  }
  return 0;
}
