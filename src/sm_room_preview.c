#include "sm_room_preview.h"
#include "mods/sm_world.h"
#include "sm_room_art.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kResidents = 16, kLevelBytes = 65536 };
typedef struct Preview {
  uint16_t room, state, incoming;
  int x, y, width, height;
  int left, top, right, bottom;
  unsigned level_bytes;
  uint8_t scroll_x, scroll_y;
  bool level_background;
  bool water;
  uint16_t water_y;
  uint16_t water_colors[3];
  uint8_t water_options;
  uint8_t padding[256];
  uint8_t level[kLevelBytes], definitions[8192], tiles[65536], palette[512];
} Preview;
static const uint8_t *image;
static size_t image_size;
static SmWorld world;
static bool attempted, ready;
static Preview *residents[kResidents];
static unsigned count;
/* Rooms whose level, tiles or background do not decode: said once, and not
 * decoded again every frame. */
static struct { uint16_t room,state; } undecodable[32];
static unsigned undecodable_count;
static int camera_x, camera_y;
static uint16_t word(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint8_t read_byte(void *unused, uint32_t a) {
  (void)unused;
  size_t offset = ((a >> 16) & 127) * 32768u + (a & 32767);
  return (a & 0x8000) && offset < image_size ? image[offset] : 0xff;
}
static unsigned read_word(uint32_t a) { return read_byte(NULL,a) | read_byte(NULL,a+1) << 8; }
static uint32_t read_long(uint32_t a) { return read_word(a) | (uint32_t)read_byte(NULL,a+2) << 16; }
static void clear(void) {
  for (unsigned i = 0; i < count; ++i) { free(residents[i]); residents[i] = NULL; }
  count = 0;
}
void SmRoomPreviewSetRom(const uint8_t *rom, size_t size) {
  clear(); image = rom; image_size = size; attempted = ready = false; undecodable_count = 0;
}
static bool ensure_world(void) {
  if (!attempted) {
    attempted = true;
    ready = image && image_size == SmWorldProfileNow()->image_size && SmWorldLoad(&world,read_byte,NULL);
    if (ready && world.dropped) fprintf(stderr,"[rooms] %u room(s) left out of the world: %s\n",
        world.dropped,world.error);
    else if (!ready && world.error[0]) fprintf(stderr,"[rooms] no room model: %s\n",world.error);
    /* Some station exits name a cap in an earlier screen (e.g. $9822).
     * Normalize only the connected-room copy, and only when the native
     * arrival screen has a unique physical return to this save station. */
    for (unsigned i=0; ready && i<world.marker_count; ++i) {
      const SmWorldMarker *m=&world.markers[i];
      if (m->kind!=SM_MAP_SAVE) continue;
      const SmWorldRoom *room=SmWorldFindRoom(&world,m->room);
      if (!room || room->door_count!=1) continue;
      SmWorldDoor *exit=&world.doors[room->first_door];
      unsigned x,y;
      if (exit->reciprocal && SmWorldDoorHatch(&world,exit,&x,&y)) {
        exit->arrival_x=(uint8_t)x;
        exit->arrival_y=(uint8_t)y;
      }
    }
  }
  return ready;
}
static bool background(Preview *p, uint16_t state, uint16_t incoming) {
  uint8_t scratch[65536] = {0};
  for (unsigned i=0x9000; i<0xa000; i+=2) { p->tiles[i]=0x38; p->tiles[i+1]=3; }
  unsigned cursor = read_word(0x8f0000u+state+22);
  for (unsigned commands=0; (cursor&0x8000) && commands<256; ++commands) {
    uint32_t a=0x8f0000u+cursor; unsigned command=read_word(a); cursor+=2; a+=2;
    if (!command) return true;
    if (command==14) {
      if (read_word(a)!=incoming) { cursor+=9; continue; }
      cursor+=2; a+=2; command=2;
    }
    if (command==4) {
      unsigned destination=read_word(a+3);
      if (!SmWorldUnpack(read_byte,NULL,read_long(a),scratch+destination,sizeof(scratch)-destination)) return false;
      cursor+=5;
    } else if (command==2 || command==8) {
      uint32_t source=read_long(a);
      unsigned destination=(read_word(a+3)&0x7fff)*2, bytes=read_word(a+5);
      if (bytes>sizeof(p->tiles)-destination) return false;
      for (unsigned i=0; i<bytes; ++i) {
        uint32_t address=source+i;
        p->tiles[destination+i]=(address>>16)==0x7e ? scratch[address&65535] : read_byte(NULL,address);
      }
      cursor+=7;
    } else if (command==10 || command==12) {
      unsigned first=command==12 ? 0x8000 : 0x9000;
      for (unsigned i=first; i<0xa000; i+=2) { p->tiles[i]=0x38; p->tiles[i+1]=3; }
    } else if (command!=6) return false;
  }
  return !(cursor&0x8000);
}
static bool decode(Preview *p, const SmWorldRoom *room, uint16_t state, uint16_t incoming) {
  uint32_t s = 0x8f0000u | state;
  unsigned graphics = read_byte(NULL,s+3);
  if (graphics >= 29) return false;
  uint32_t tileset = 0x8f0000u | read_word(0x8fe7a7 + 2*graphics);
  size_t bytes = SmWorldUnpack(read_byte,NULL,read_long(s),p->level,sizeof(p->level));
  unsigned blocks = (unsigned)room->width * room->height * 256;
  if (bytes < 2) return false;
  p->level_bytes = word(p->level);
  if ((p->level_bytes & 1) || p->level_bytes < blocks*2 ||
      2 + p->level_bytes + p->level_bytes/2 > bytes) return false;
  p->scroll_x=read_byte(NULL,s+12); p->scroll_y=read_byte(NULL,s+13);
  p->level_background=!(p->scroll_x&1) && 2u+2*p->level_bytes+p->level_bytes/2<=bytes;
  /* The common room elements occupy tile definitions 0..255 and VRAM
   * bytes $5000..$7FFF; each tileset supplies its own remaining definitions. */
  uint32_t common_blocks,common_tiles;
  if (!SmWorldCommonTiles(read_byte,NULL,&common_blocks,&common_tiles) || !(room->area==6 ?
      SmWorldUnpack(read_byte,NULL,read_long(tileset),p->definitions,sizeof(p->definitions)) :
      SmWorldUnpack(read_byte,NULL,common_blocks,p->definitions,2048) &&
      SmWorldUnpack(read_byte,NULL,read_long(tileset),p->definitions+2048,6144)) ||
      !SmWorldUnpack(read_byte,NULL,common_tiles,p->tiles+0x5000,0x3000) ||
      !SmWorldUnpack(read_byte,NULL,read_long(tileset+3),p->tiles,32768) ||
      !SmWorldUnpack(read_byte,NULL,read_long(tileset+6),p->palette,sizeof(p->palette))) return false;
  if (!background(p,state,incoming)) return false;
  unsigned fx=SmRoomIs(room->header,SM_ROLE_OPEN_WATER) ? read_word(s+6) : 0;
  for (unsigned entries=0;(fx&0x8000) && entries<256;++entries,fx+=16) {
    unsigned door=read_word(0x830000u+fx);
    if (door==0xffff) break;
    if (door && door!=incoming) continue;
    /* These adjacent Crateria rooms share the native additive water FX.
     * Other effects retain their existing presentation owner. */
    p->water=read_byte(NULL,0x830009u+fx)==6 &&
        read_byte(NULL,0x83000bu+fx)==0x18 && read_byte(NULL,0x83000fu+fx)==0x48;
    if (p->water) {
      p->water_y=(uint16_t)read_word(0x830002u+fx);
      p->water_options=read_byte(NULL,0x83000cu+fx);
      for (unsigned i=0;i<3;++i) {
        p->water_colors[i]=(uint16_t)read_word(0x89aa4au+2*i);
      }
    }
    break;
  }
  p->room = room->header; p->state = state; p->incoming = incoming;
  p->width = room->width * 256; p->height = room->height * 256;
  for (unsigned sy=0; sy<room->height; ++sy) for (unsigned sx=0; sx<room->width; ++sx) {
    bool empty=true;
    for (unsigned by=0; empty && by<16; ++by) for (unsigned bx=0; bx<16; ++bx)
      if (word(p->level+2+2*((sy*16+by)*room->width*16+sx*16+bx))!=0x83ff) { empty=false; break; }
    p->padding[sy*16+sx]=empty;
  }
  return true;
}
static bool known_undecodable(const SmWorldRoom *room, uint16_t state) {
  for (unsigned i=0; i<undecodable_count; ++i)
    if (undecodable[i].room==room->header && undecodable[i].state==state) return true;
  return false;
}
static void note_undecodable(const SmWorldRoom *room, uint16_t state) {
  if (undecodable_count==sizeof(undecodable)/sizeof(*undecodable)) return;
  undecodable[undecodable_count].room=room->header; undecodable[undecodable_count++].state=state;
  fprintf(stderr,"[rooms] room %04X (state %04X) is not shown beside others: its level, tiles or background do not decode\n",
      room->header,state);
}
static bool overlaps(int x, int y, int w, int h, int left, int top, int right, int bottom) {
  return x < right && x+w > left && y < bottom && y+h > top;
}
void SmRoomPreviewArrivalHatch(const SmWorldDoor *door,unsigned *x,unsigned *y) {
  SmWorldDoorHatch(&world,door,x,y);
  /* The internal Green Brinstar door stores a screen-relative cap. */
  if (door->source==door->destination && SmRoomIs(door->source,SM_ROLE_INNER_HATCH) &&
      (door->direction&3)<2) *x=16*door->arrival_screen_x+(*x&15);
}
void SmRoomArrivalCap(unsigned definition, unsigned *x, unsigned *y) {
  unsigned a=0x830000u+definition;
  *x=read_byte(NULL,a+4); *y=read_byte(NULL,a+5);
  if ((*x/16==read_byte(NULL,a+6) && *y/16==read_byte(NULL,a+7)) || !ensure_world()) return;
  for (unsigned i=0; i<world.door_count; ++i) {
    const SmWorldDoor *d=&world.doors[i];
    if (d->definition==definition && d->direction>=4) {
      SmRoomPreviewArrivalHatch(d,x,y); return;
    }
  }
}
static void preview_arrival(const SmWorldDoor *door,int *x,int *y) {
  unsigned cap_x,cap_y; SmRoomPreviewArrivalHatch(door,&cap_x,&cap_y);
  *x=(int)(cap_x/16); *y=(int)(cap_y/16);
}
void SmRoomPreviewPrepare(const uint8_t ram[0x20000], int left, int top, int right, int bottom) {
  camera_x=(int16_t)word(ram+0x911); camera_y=(int16_t)word(ram+0x915);
  if (!ensure_world()) return;
  const SmWorldRoom *active = SmWorldFindRoom(&world,word(ram+0x79b));
  if (!active) { clear(); return; }
  if ((unsigned)active->width*active->height>0x3200/256) { clear(); return; }
  if (word(ram+0x7a5)!=active->width*16u || word(ram+0x7a7)!=active->height*16u) { clear(); return; }
  /* Breadth first, rooted at the actual active room. Door positions rather
   * than the automap locate rooms. Elevators/warps have no planar preview. */
  struct Placement { const SmWorldRoom *room; int x,y,left,top,right,bottom; } queue[kResidents+1];
  unsigned head = 0, total = 1;
  bool seen[SM_WORLD_ROOMS] = {false};
  seen[active-world.rooms] = true;
  /* Portal ownership is independent of the current viewport. Keep complete
   * loaded rooms available to interpolation and a live aspect change. */
  queue[0] = (struct Placement){active,0,0,-65536,-65536,65536,65536};
  Preview *old[kResidents]; unsigned old_count = count;
  memcpy(old,residents,sizeof(old)); count = 0;
  while (head < total) {
    struct Placement from = queue[head++];
    for (unsigned i = 0; i < from.room->door_count; ++i) {
      const SmWorldDoor *d = &world.doors[from.room->first_door+i];
      const SmWorldRoom *to = SmWorldFindRoom(&world,d->destination);
      if (!to || to==active || d->block_x < 0 || (d->flags & 0x80) ||
          (d->direction<4 && !d->reciprocal)) continue;
      unsigned dir = d->direction & 3;
      static const int dx[] = {1,-1,0,0}, dy[] = {0,0,1,-1};
      int ax,ay;preview_arrival(d,&ax,&ay);
      int x = from.x + (d->block_x/16 + dx[dir] - ax)*256;
      int y = from.y + (d->block_y/16 + dy[dir] - ay)*256;
      /* Door alignment can overlap authored allocations (Kraid's exit is a
       * stock example). Clip previews to the far side of the connection,
       * rather than discarding the entire destination as non-planar. */
      int cl=from.left, ct=from.top, cr=from.right, cb=from.bottom;
      int plane_x=from.x+(d->block_x/16+(dir==0))*256;
      int plane_y=from.y+(d->block_y/16+(dir==2))*256;
      /* The refill alcove fits in the upper cutout of the antechamber.
       * Its right wall touches the top left of the arena, even though the
       * only playable route goes out left and back through the lower door. */
      if (SmRoomIs(active->header,SM_ROLE_BARE_LEFT) && d->definition==0x91b6 &&
          dir==0 && x==active->width*256 && !y && plane_x==x)
        cr=x+to->width*256;
      if (dir==0 && cl<plane_x) cl=plane_x;
      if (dir==1 && cr>plane_x) cr=plane_x;
      if (dir==2 && ct<plane_y) ct=plane_y;
      if (dir==3 && cb>plane_y) cb=plane_y;
      int vl=cl>left ? cl : left, vt=ct>top ? ct : top;
      int vr=cr<right ? cr : right, vb=cb<bottom ? cb : bottom;
      if (vl>=vr || vt>=vb || !overlaps(x,y,to->width*256,to->height*256,vl,vt,vr,vb)) continue;
      uint16_t state = SmWorldRoomStateForDoor(to,read_byte,NULL,ram,d->definition);
      if (seen[to-world.rooms]) {
        /* Multiple real entrances can expose different portions of one
         * allocation. Union only overlapping rectangles on the same axis;
         * never fill an unrelated corner, duplicate a room, or mix states. */
        for (unsigned j=0; j<count; ++j) {
          Preview *p=residents[j];
          if (p->room!=to->header || p->state!=state || p->x!=x || p->y!=y) continue;
          if (p->top==ct && p->bottom==cb && cl<=p->right && cr>=p->left) {
            if (cl<p->left) p->left=cl;
            if (cr>p->right) p->right=cr;
          } else if (p->left==cl && p->right==cr && ct<=p->bottom && cb>=p->top) {
            if (ct<p->top) p->top=ct;
            if (cb>p->bottom) p->bottom=cb;
          } else break;
          for (unsigned k=head; k<total; ++k) if (queue[k].room==to && queue[k].x==x && queue[k].y==y) {
            queue[k].left=p->left;queue[k].top=p->top;queue[k].right=p->right;queue[k].bottom=p->bottom;
          }
          break;
        }
        continue;
      }
      if (total==kResidents+1) continue;
      Preview *p = NULL;
      for (unsigned j = 0; j < old_count; ++j)
        if (old[j] && old[j]->room == to->header && old[j]->state == state && old[j]->incoming == d->definition) {
          p = old[j]; old[j] = NULL; break;
        }
      if (!p) {
        if (known_undecodable(to,state)) continue;
        p = calloc(1,sizeof(*p));
        if (!p) continue;
        if (!decode(p,to,state,d->definition)) { free(p); note_undecodable(to,state); continue; }
      }
      p->left=cl; p->top=ct; p->right=cr; p->bottom=cb;
      p->x=x; p->y=y; residents[count++]=p;
      seen[to-world.rooms]=true;
      queue[total++] = (struct Placement){to,x,y,cl,ct,cr,cb};
    }
  }
  for (unsigned j = 0; j < old_count; ++j) free(old[j]);
}
unsigned SmRoomPreviewCount(void) { return count; }
bool SmRoomPreviewPlacement(unsigned index, SmRoomPlacement *out) {
  if (index>=count || !out) return false;
  const Preview *p=residents[index];
  *out=(SmRoomPlacement){.room=p->room,.state=p->state,.incoming=p->incoming,.reserved=0,
      .x=p->x,.y=p->y,.width=p->width,.height=p->height,
      .left=p->left,.top=p->top,.right=p->right,.bottom=p->bottom};
  return true;
}
const SmWorldRoom *SmRoomPreviewRoom(uint16_t header) { return ensure_world() ? SmWorldFindRoom(&world,header) : NULL; }
const SmWorldDoor *SmRoomPreviewDoors(uint16_t header,unsigned *n) {
  const SmWorldRoom *room=SmRoomPreviewRoom(header);
  if (n) *n=room ? room->door_count : 0;
  return room ? world.doors+room->first_door : NULL;
}
const uint8_t *SmRoomPreviewVram(unsigned index) { return index<count ? residents[index]->tiles : NULL; }
static unsigned tile_pixel(const Preview *p, unsigned tile, int x, int y) {
  unsigned tx=(x&7)^((tile&0x4000) ? 7 : 0), ty=(y&7)^((tile&0x8000) ? 7 : 0);
  unsigned at=(tile&1023)*32+ty*2, shift=7-tx;
  return ((p->tiles[at]>>shift)&1) | (((p->tiles[at+1]>>shift)&1)<<1) |
      (((p->tiles[at+16]>>shift)&1)<<2) | (((p->tiles[at+17]>>shift)&1)<<3);
}
static unsigned block_tile(const Preview *p, unsigned block, int x, int y) {
  unsigned qx=((x/8)&1)^((block>>10)&1), qy=((y/8)&1)^((block>>11)&1);
  return word(p->definitions+(block&1023)*8+(qy*2+qx)*2)^((block&0xc00)<<4);
}
static int parallax(int camera, unsigned rate) { return rate ? rate==1 ? 0 : camera*(int)(rate&254)/256 : camera; }
static unsigned image_tile(const SmRoomImage *p,unsigned block,int x,int y) {
  unsigned qx=((x/8)&1)^((block>>10)&1), qy=((y/8)&1)^((block>>11)&1);
  return word(p->ram+0xa000+(block&1023)*8+(qy*2+qx)*2)^((block&0xc00)<<4);
}
static unsigned image_pixel(const SmRoomImage *p,unsigned tile,int x,int y,unsigned base,unsigned bpp) {
  unsigned tx=(x&7)^((tile&0x4000) ? 7 : 0), ty=(y&7)^((tile&0x8000) ? 7 : 0);
  unsigned a=(base+(tile&1023)*bpp*8+ty*2)&65535, shift=7-tx;
  unsigned pixel=((p->vram[a]>>shift)&1) | (((p->vram[(a+1)&65535]>>shift)&1)<<1);
  if (bpp==4) pixel|=(((p->vram[(a+16)&65535]>>shift)&1)<<2) | (((p->vram[(a+17)&65535]>>shift)&1)<<3);
  return pixel;
}
/* Lava HDMA drives BG2 vertical scroll from a rotating 16-entry table.
 * Read only the wave component. The resident camera and the active VRAM
 * ring have different origins, and VOFS wraps at 512. */
static int heat_offset(const uint8_t *ram,int line) {
  if (line<0 || line>224 || !(word(ram+0x197e)&2)) return 0;
  for (unsigned i=0;i<12;i+=2) {
    if (!word(ram+0x18b4+i) || word(ram+0x18cc+i)!=0xc3fd) continue;
    unsigned table=word(ram+0x18d8+i);
    if (table<0xc0b1 || table>=0xc0e1 || (table-0xc0b1)%3) continue;
    unsigned wave=((table-0xc0b1)/3+(unsigned)line)&15;
    int delta=(int)word(ram+0x9c46+2*wave)-(int)word(ram+0xb7);
    delta=((delta+256)&511)-256;
    return abs(delta)<=4 ? delta : 0;
  }
  return 0;
}
/* Both ocean rooms stream BG2 a row at a time. Outside the active
 * camera the library map in VRAM still contains the loader's fill. */
static unsigned ocean_sky_tile(const uint8_t *ram,int x,int y,int *bx) {
  unsigned phase=0;
  for (unsigned band=0;band<23;++band) {
    uint32_t descriptor=0x88aec1u+8*band;
    if (y<(int)read_word(descriptor)) break;
    phase=word(ram+read_word(descriptor+6)+2);
  }
  *bx=x+(int)phase;
  unsigned source=read_word(0x88ada6u+2*(y/256));
  return read_word(0x8a0000u+source+((y&255)/8)*64+2*(((unsigned)*bx/8)&31));
}
bool SmRoomSceneSample(const SmRoomImage *p,int x,int y,int view_x,int view_y,uint16_t layers[3],const uint16_t *shared_vram) {
  if (!p || !layers) return false;
  const SmRoomPlacement *v=&p->placement;
  int lx=x-v->x, ly=y-v->y;
  unsigned w=word(p->ram+0x7a5),h=word(p->ram+0x7a7);
  if (!w || !h || (uint64_t)w*h>0x3200 || lx<0 || ly<0 || lx>=(int)w*16 || ly>=(int)h*16 ||
      x<v->left || x>=v->right || y<v->top || y>=v->bottom) return false;
  unsigned block=word(p->ram+0x10002+2*((ly/16)*w+lx/16));
  if (block==0x83ff) return false;
  memset(layers,0,3*sizeof(*layers));
  unsigned tile=image_tile(p,block,lx,ly);
  unsigned pixel=image_pixel(p,tile,lx,ly,(p->ram[0x5d]&15)*8192,4);
  if (pixel) layers[0]=(uint16_t)(((tile&0x2000 ? 12 : 8)<<12) | (((tile>>10)&7)*16+pixel));
  /* A resident is visible before its camera can start scrolling.
   * Pin the parallax origin to a legal room camera like the active loader.
   * The foreground and the viewport still travel across the full seam. */
  int cx=view_x-v->x,cy=view_y-v->y;
  if (cx<0) cx=0;
  if (cy<0) cy=0;
  if (cx>v->width-256) cx=v->width-256;
  if (cy>v->height-224) cy=v->height-224;
  int bx=lx-cx+parallax(cx,p->ram[0x91b]),by=ly-cy+parallax(cy,p->ram[0x91c]);
  unsigned type=word(p->ram+0x196e);
  if (type==2 || type==4) by+=heat_offset(p->ram,y-view_y);
  bool valid=true;
  if (p->ram[0x91b]==0x81 && ly<1536 && SmRoomIs(v->room,SM_ROLE_OCEAN_SKY)) {
    tile=ocean_sky_tile(p->ram,lx-cx,ly,&bx);by=ly;
  } else if (!(p->ram[0x91b]&1)) {
    valid=bx>=0 && by>=0 && bx<(int)w*16 && by<(int)h*16;
    if (valid) tile=image_tile(p,word(p->ram+0x19602+2*((by/16)*w+bx/16)),bx,by);
  } else {
    /* Cleared Kraid switches BG2 to one 32-column page. The hidden
     * second page still contains the loader's fill word. Do not show it
     * at the Varia threshold when the resident camera crosses X=256. */
    unsigned columns=p->ram[0x59]==0x48 && SmRoomIs(word(p->ram+0x7bb),SM_ROLE_NARROW_BG2) ? 32 : 64;
    unsigned tx=((unsigned)bx/8)&(columns-1),ty=((unsigned)by/8)&31;
    tile=word(p->vram+0x9000+2*((tx&31)+ty*32+(tx>=32 ? 1024 : 0)));
  }
  pixel=valid ? image_pixel(p,tile,bx,by,(p->ram[0x5d]>>4)*8192,4) : 0;
  if (pixel) layers[1]=(uint16_t)(((tile&0x2000 ? 11 : 7)<<12) | 0x100 | (((tile>>10)&7)*16+pixel));
  if (type==2 || type==4 || type==6) {
    int surface=(int16_t)word(p->ram+(type==6 ? 0x195e : 0x1962));
    if (surface>=0 && ly>=surface-8 && SmRoomLiquidInside(p->ram,lx)) {
      unsigned fy=ly<surface ? 248u+(unsigned)(ly-surface+8) : 256u+((unsigned)(ly-surface)&255);
      unsigned tx=((unsigned)lx/8)&31,ty=fy/8;
      tile=word(p->vram+0xb000+2*(tx+(ty&31)*32+(ty>=32 ? 1024 : 0)));
      /* The private tilemap selects the room's own FX. The common
       * two-bit characters live alongside the HUD at VRAM $4000 and
       * are not part of a room tileset. Use their displayed phase. */
      if (shared_vram && (p->ram[0x5e]&15)==4 && (tile&1023)<256) {
        unsigned px=(lx&7)^((tile&0x4000) ? 7 : 0);
        unsigned py=(fy&7)^((tile&0x8000) ? 7 : 0);
        unsigned bits=shared_vram[0x4000+(tile&1023)*8+py];
        pixel=((bits>>(7-px))&1)|(((bits>>(15-px))&1)<<1);
      } else pixel=image_pixel(p,tile,lx,(int)fy,(p->ram[0x5e]&15)*8192,2);
      if (pixel) layers[2]=(uint16_t)(((tile&0x2000 ? 3 : 1)<<12) | 0x200 | (((tile>>10)&7)*4+pixel));
    }
  } else if (type==8 || type==10 || type==12) {
    /* Rain, spores and fog retain their cartridge BG3 tilemap, animated
     * graphics and native HDMA scroll phase in the resident machine. */
    int fx=lx-cx+(int16_t)word(p->ram+0xcadc),fy=ly-cy+(int16_t)word(p->ram+0xcade);
    unsigned sc=p->ram[0x5b],tx=((unsigned)fx/8)&63,ty=((unsigned)fy/8)&63;
    unsigned offset=(tx&31)+(ty&31)*32;
    if ((sc&1) && (tx&32)) offset+=1024;
    if ((sc&2) && (ty&32)) offset+=sc&1 ? 2048 : 1024;
    tile=word(p->vram+(((sc&0xfc)*512+offset*2)&65535));
    pixel=image_pixel(p,tile,fx,fy,(p->ram[0x5e]&15)*8192,2);
    if (pixel) layers[2]=(uint16_t)(((tile&0x2000 ? 3 : 1)<<12) | 0x200 | (((tile>>10)&7)*4+pixel));
  }
  return true;
}
bool SmRoomPreviewPixel(int x, int y, uint16_t *color) {
  return SmRoomPreviewPixelAt(x,y,camera_x,camera_y,color);
}
static bool preview_pixel_at(int x,int y,int view_x,int view_y,uint16_t *color,
    unsigned first,unsigned end,const uint16_t *cap,const uint8_t *ram,unsigned *priority) {
  if (!color) return false;
  for (unsigned i=first;i<end && i<count;++i) {
    const Preview *p = residents[i]; int lx=x-p->x, ly=y-p->y;
    if (x<p->left || x>=p->right || y<p->top || y>=p->bottom) continue;
    if (lx<0 || ly<0 || lx>=p->width || ly>=p->height) continue;
    unsigned block = word(p->level+2+2*((ly/16)*(p->width/16)+lx/16));
    if (cap) {
      unsigned dir=read_byte(NULL,0x830003u+p->incoming)&3;
      unsigned cx=read_byte(NULL,0x830004u+p->incoming),cy=read_byte(NULL,0x830005u+p->incoming);
      unsigned bx=(unsigned)lx/16,by=(unsigned)ly/16;
      if (dir<2 ? bx==cx && by>=cy && by<cy+4 : by==cy && bx>=cx && bx<cx+4)
        block=cap[dir<2 ? by-cy : bx-cx]^(dir<2 ? 0x400 : 0x800);
    }
    /* $83FF is unallocated room padding, not visible authored scenery. */
    if (p->padding[(ly/256)*16+lx/256]) continue;
    unsigned tile=block_tile(p,block,lx,ly), pixel=tile_pixel(p,tile,lx,ly);
    int cx=view_x-p->x, cy=view_y-p->y;
    int bx=lx-cx+parallax(cx,p->scroll_x), by=ly-cy+parallax(cy,p->scroll_y);
    unsigned bt=0; bool background_valid=false;
    if (ram && ly<1536 && SmRoomIs(p->room,SM_ROLE_OCEAN_SKY)) {
      bt=ocean_sky_tile(ram,lx-cx,ly,&bx);by=ly;
      background_valid=true;
    } else if (p->level_background) {
      if (bx>=0 && by>=0 && bx<p->width && by<p->height) {
        unsigned at=2+p->level_bytes+p->level_bytes/2+2*((by/16)*(p->width/16)+bx/16);
        bt=block_tile(p,word(p->level+at),bx,by);
        background_valid=true;
      }
    } else {
      /* Library BG2 uses the standard 64x32 map at VRAM word $4800. */
      unsigned tx=((unsigned)bx/8)&63, ty=((unsigned)by/8)&31;
      bt=word(p->tiles+0x9000+2*((tx&31)+ty*32+(tx>=32 ? 1024 : 0)));
      background_valid=true;
    }
    unsigned bp=background_valid ? tile_pixel(p,bt,bx,by) : 0;
    unsigned order=pixel ? (tile&0x2000 ? 12 : 8) : 5;
    if (bp && (!pixel || (!(tile&0x2000) && (bt&0x2000)))) {
      tile=bt;pixel=bp;order=bt&0x2000 ? 11 : 7;
    }
    *color = word(p->palette+2*(pixel ? (((tile>>10)&7)*16+pixel) : 0));
    if (priority) *priority=order;
    return true;
  }
  return false;
}
bool SmRoomPreviewPixelAt(int x,int y,int view_x,int view_y,uint16_t *color) {
  return preview_pixel_at(x,y,view_x,view_y,color,0,count,NULL,NULL,NULL);
}
bool SmRoomPreviewDoorPixelAt(unsigned index,int x,int y,int view_x,int view_y,
    const uint16_t cap[4],const uint8_t ram[0x20000],uint16_t *color,unsigned *priority) {
  return index<count && preview_pixel_at(x,y,view_x,view_y,color,index,index+1,cap,ram,priority);
}
bool SmRoomPreviewWaterPixelAt(unsigned index,int x,int y,const uint8_t ram[0x20000],
    const uint16_t vram[0x8000],uint16_t *color) {
  if (index>=count || !color || word(ram+0x196e)!=6) return false;
  const Preview *p=residents[index];
  if (!p->water || (int16_t)p->water_y<0) return false;
  int lx=x-p->x,ly=y-p->y,surface=p->water_y;
  if (lx<0 || ly<0 || lx>=p->width || ly>=p->height) return false;
  /* The native phase survives the doorway; reading it predicts the arrival
   * tide without running another room's simulation. */
  unsigned scale=p->water_options&0x80 ? 8 : p->water_options&0x40 ? 32 : 0;
  int wave=(int16_t)read_word(0xa0b3c3u+2*ram[0x1975]);
  int offset=wave*(int)scale;
  surface+=offset>=0 ? offset/256 : -((-offset+255)/256);
  if (ly<surface-8) return false;
  if (ly<surface && surface>=p->height) return false;
  unsigned fy=ly<surface ? 248u+(unsigned)(ly-surface+8) : 256u+((unsigned)(ly-surface)&255);
  unsigned tx=((unsigned)lx/8)&31,ty=fy/8;
  unsigned tile=vram[0x5800+tx+(ty&31)*32+(ty>=32 ? 1024 : 0)];
  unsigned px=(lx&7)^((tile&0x4000) ? 7 : 0),py=(fy&7)^((tile&0x8000) ? 7 : 0);
  unsigned bits=vram[(((ram[0x5e]&15)*4096)+(tile&1023)*8+py)&32767];
  unsigned pixel=((bits>>(7-px))&1)|(((bits>>(15-px))&1)<<1);
  if (!pixel) return false;
  unsigned entry=((tile>>10)&7)*4+pixel;
  *color=entry>=25 && entry<=27 ? p->water_colors[entry-25] : word(p->palette+2*entry);
  return true;
}
