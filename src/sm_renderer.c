#include "sm_renderer.h"
#include "sm_room_preview.h"
#include "sm_room_art.h"
#include "sm_room_cover.h"
#include "sm_door.h"
#ifndef SM_NATIVE_RASTER
#define SM_NATIVE_RASTER 0
#endif
#ifndef SM_NATIVE_ROW_PLAN
#define SM_NATIVE_ROW_PLAN 0
#endif
#ifndef SM_NATIVE_CENTER_REUSE
#define SM_NATIVE_CENTER_REUSE 0
#endif
#if SM_NATIVE_RASTER
#include "snes/raster_register_jobs.h"
#include "snes/raster_image.h"
#endif
#include "raster_snapshot.h"
#include "sm_mode7.h"
#include <string.h>
#include <math.h>
#include <stddef.h>
static bool hd_enabled;
static bool sight_mask_enabled;
static int sight_mask_width;
static uint8_t sight_mask[SM_MAX_WIDTH * SM_HEIGHT];
void SmRendererRequireSightMask(bool enabled) {
  sight_mask_enabled = enabled;
  sight_mask_width = 0;
}
bool SmRendererNeedsSightMask(void) { return sight_mask_enabled; }
bool SmRendererSightOccluded(int x, int y) {
  return x >= 0 && x < sight_mask_width && y >= 0 && y < SM_HEIGHT &&
      sight_mask[y * SM_MAX_WIDTH + x] != 0;
}
static SnesHdFrame *hd_frame;
void SmRendererSetHdEnabled(bool enabled) {
  hd_enabled = enabled;
  if (!enabled) { SnesHdFrameDestroy(hd_frame); hd_frame = NULL; }
}
const SnesHdFrame *SmRendererHdFrame(void) { return hd_frame; }

/* Immutable host snapshots. Presenting never invokes guest code or writes PPU,
 * WRAM, VRAM or OAM. Each visible line owns its memory image so raster DMA
 * cannot retroactively change an earlier line. */
typedef struct SmScenePiece SmScenePiece;
typedef struct SmRasterLine {
  uint8_t registers[PPU_SAVESTATE_REGS_SIZE];
  uint16_t palette[256], oam[256];
  uint8_t high_oam[32];
  const uint16_t *vram;
  const SmScenePiece *scene;
} SmRasterLine;
typedef struct SmSourceFrame {
  SmRasterLine lines[224];
  SmRoomScene *rooms;
  uint8_t ram[0x20000];
  uint32_t stock[256 * 224];
  unsigned number, captured;
  bool valid;
  uint8_t object_ram[0x20000];
  bool object_state_valid;
} SmSourceFrame;
/* Diagnostic disk records contain full images, independently of the in-memory
 * representation. Stream them without allocating a 15 MB temporary frame. */
typedef struct SmDiskRasterLine {
  uint8_t registers[PPU_SAVESTATE_REGS_SIZE];
  uint16_t palette[256], oam[256], vram[0x8000];
  uint8_t high_oam[32];
} SmDiskRasterLine;
typedef struct SmDiskFrame {
  SmDiskRasterLine lines[224];
  uint8_t ram[0x20000];
  uint32_t stock[256 * 224];
  unsigned number, captured;
  bool valid;
  uint8_t object_ram[0x20000];
  bool object_state_valid;
} SmDiskFrame;
#define SM_CAPTURE_TAIL_BYTES (sizeof(SmDiskFrame) - offsetof(SmDiskFrame, ram))
_Static_assert(sizeof(SmDiskRasterLine) == PPU_SAVESTATE_REGS_SIZE + 0x10000 + 1056,
    "capture line records have no implicit padding");
_Static_assert(offsetof(SmSourceFrame, object_state_valid) - offsetof(SmSourceFrame, ram) ==
    offsetof(SmDiskFrame, object_state_valid) - offsetof(SmDiskFrame, ram),
    "capture metadata has the disk field layout");
_Static_assert(SM_CAPTURE_TAIL_BYTES <= sizeof(SmSourceFrame) - offsetof(SmSourceFrame, ram),
    "capture metadata fits the source frame");
static SmSourceFrame frames[2];
static SmRoomScene *pending_rooms;
bool SmRendererLatchRooms(const SmRoomScene *scene) {
  size_t bytes=scene ? SmRoomSceneBytes(scene->count) : 0;
  if (scene && (!bytes || !SmRoomSceneValid(scene))) return false;
  SmRoomScene *copy=scene ? malloc(bytes) : NULL;
  if (scene && !copy) return false;
  if (copy) memcpy(copy,scene,bytes);
  free(pending_rooms); pending_rooms=copy; return true;
}
static bool scene_build(SmSourceFrame *f);
static void scene_reset(void);
static bool has_samus_motion(const SmSourceFrame *f, const SmSourceFrame *old);
static bool interpolation_enabled = true;
void SmRendererSetInterpolationEnabled(bool enabled) { interpolation_enabled = enabled; }
/* Current and previous frames have independent allocation lifetimes. The old
 * frame remains readable by interpolation while the next frame is captured. */
static SnesRasterSnapshotStore vram_snapshots[2];
static bool capture_failed[2];
static struct {
  const Ppu *ppu;
  uint32_t writes;
  bool tracking, uncertain;
} hardware_raster;
#ifndef SM_RASTER_FULL_COPY
#define SM_RASTER_FULL_COPY 0
#endif
static unsigned current;
static const SmSourceFrame *foreground_key;
static unsigned foreground_number;
#if SM_NATIVE_RASTER
static SnesRasterImage stock_images[2];
static bool native_capture;
#if SM_NATIVE_CENTER_REUSE
/* Live-provider provenance, excluded from disk captures and guest state.
 * Loading arbitrary captured stock never grants permission to reuse it. */
static const Ppu *native_center_source;
static bool native_centers[2][224];
#endif
static bool read_stock_line(const void *context, unsigned y, SnesRasterImageLine *out) {
  const SmSourceFrame *f = context;
  if (y >= f->captured) return false;
  const SmRasterLine *l = &f->lines[y];
  *out = (SnesRasterImageLine){l->registers, l->high_oam, l->palette, l->oam, l->vram};
  return true;
}
static bool materialize_stock(const SmSourceFrame *f) {
  if (!f->valid) return false;
  unsigned index = f == &frames[0] ? 0 : 1;
  return SnesRasterImageMaterialize(&stock_images[index], frames[index].stock,
      read_stock_line, f);
}
#endif
static SnesRenderRegisters scanout;
static const uint8_t *renderer_rom;
static size_t renderer_rom_size;
static bool captured_mode7;
static bool captured_mosaic;
static bool captured_motion;
static bool captured_edge;
static bool captured_effect;
static bool captured_grapple;
static bool captured_rotation;
static struct { unsigned position, attr, high; int dx, dy; bool valid; } grapple_motion[128];
static unsigned captured_power_bomb_phases;
static unsigned power_bomb_phase_observations[5];
static unsigned captured_rooms[128], captured_room_count, stable_room_key, stable_room_frames;
static bool has_edge_motion(const SmSourceFrame *f, const SmSourceFrame *old);
static int moving_effect_slot(const SmSourceFrame *f, const SmSourceFrame *old);
static SmRendererStats render_stats;
enum { SM_OBJECT_PUBLICATIONS = 3 };
static uint8_t object_publications[SM_OBJECT_PUBLICATIONS][0x20000];
static uint8_t displayed_object_ram[0x20000];
static unsigned object_publication_head, object_publication_count;
static bool displayed_object_valid;
static bool object_state_latched;
void SmRendererLatchObjectState(const uint8_t ram[0x20000]) {
  memcpy(object_publications[object_publication_head], ram, 0x20000);
  object_publication_head = (object_publication_head + 1) % SM_OBJECT_PUBLICATIONS;
  if (object_publication_count < SM_OBJECT_PUBLICATIONS) ++object_publication_count;
  object_state_latched = true;
}
SmRendererStats SmRendererGetStats(void) { return render_stats; }
SmRasterStats SmRendererGetRasterStats(void) {
  const SnesRasterSnapshotStore *s = &vram_snapshots[current];
  return (SmRasterStats){s->copied_bytes,
      vram_snapshots[0].allocated * vram_snapshots[0].image_bytes +
      vram_snapshots[1].allocated * vram_snapshots[1].image_bytes,
      sizeof(frames), s->compared_bytes, s->count};
}
const uint32_t *SmRendererStockFrame(void) {
#if SM_NATIVE_RASTER
  if (!materialize_stock(&frames[current])) return NULL;
#endif
  return frames[current].valid ? frames[current].stock : NULL;
}
void SmRendererSetRom(const uint8_t *rom, size_t size) {
  renderer_rom = rom;
  renderer_rom_size = size;
  SmRoomPreviewSetRom(rom, size);
}
static const uint8_t *rom_bytes(unsigned bank, unsigned address, size_t size) {
  if (!renderer_rom || address < 0x8000 || address > 0xffff ||
      size > 0x10000 - address) return NULL;
  size_t offset = ((bank & 0x7f) << 15) | (address & 0x7fff);
  if (offset > renderer_rom_size || size > renderer_rom_size - offset) return NULL;
  return renderer_rom + offset;
}
static uint8_t scenery_rom_byte(void *context,uint32_t address) {
  if (context) ++*(size_t *)context;
  const uint8_t *p=rom_bytes(address>>16,address&65535,1);
  return p ? *p : 0;
}

/* Public ROM access for host-side overlays. The pause panel's ROM glyphs are
 * referenced in place -- no tile data is copied out of the cartridge. */
const uint8_t *SmRomPtr(unsigned bank, unsigned addr, size_t size) {
  return rom_bytes(bank, addr, size);
}
uint8_t SmRomByte(unsigned bank, unsigned addr) {
  const uint8_t *p = rom_bytes(bank, addr, 1);
  return p ? *p : 0;
}

static bool save_capture(const SmSourceFrame *frame, const char *path) {
  if (!path || !frame->valid) return false;
#if SM_NATIVE_RASTER
  if (!materialize_stock(frame)) return false;
#endif
  FILE *file = fopen(path, "wb");
  if (!file) return false;
  const uint32_t header[3] = {0x534d5243, frame->rooms ? 3 : 2, sizeof(SmDiskFrame)};
  bool ok = fwrite(header, sizeof(header), 1, file) == 1;
  for (unsigned y = 0; ok && y < 224; ++y) {
    const SmRasterLine *line = &frame->lines[y];
    ok = fwrite(line->registers, sizeof(line->registers), 1, file) == 1 &&
         fwrite(line->palette, sizeof(line->palette), 1, file) == 1 &&
         fwrite(line->oam, sizeof(line->oam), 1, file) == 1 &&
         fwrite(line->vram, 0x10000, 1, file) == 1 &&
         fwrite(line->high_oam, sizeof(line->high_oam), 1, file) == 1;
  }
  if (ok) ok = fwrite((const unsigned char *)frame + offsetof(SmSourceFrame, ram),
      SM_CAPTURE_TAIL_BYTES, 1, file) == 1;
  if (ok && frame->rooms) {
    uint32_t bytes=(uint32_t)SmRoomSceneBytes(frame->rooms->count);
    ok=fwrite(&bytes,sizeof(bytes),1,file)==1 && fwrite(frame->rooms,bytes,1,file)==1;
  }
  return fclose(file) == 0 && ok;
}
bool SmRendererSaveCapture(const char *path) {
  return save_capture(&frames[current], path);
}
bool SmRendererLoadCapture(const char *path) {
  foreground_key=NULL;
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  memset(native_centers[current ^ 1], 0, sizeof(native_centers[0]));
#endif
#if SM_NATIVE_RASTER
  SnesRasterImageReset(&stock_images[current ^ 1]);
#endif
  if (!path) return false;
  FILE *file = fopen(path, "rb");
  if (!file) return false;
  uint32_t header[3];
  SmSourceFrame *next = &frames[current ^ 1];
  bool ok = fread(header, sizeof(header), 1, file) == 1 &&
            header[0] == 0x534d5243 && (header[1] == 2 || header[1] == 3) &&
            header[2] == sizeof(SmDiskFrame);
  next->valid = false;
  free(next->rooms); next->rooms=NULL;
  uint16_t *source = ok ? malloc(0x10000) : NULL;
  ok = ok && source && SnesRasterSnapshotBegin(&vram_snapshots[current ^ 1], 0x10000, 224);
  for (unsigned y = 0; ok && y < 224; ++y) {
    SmRasterLine *line = &next->lines[y];
    ok = fread(line->registers, sizeof(line->registers), 1, file) == 1 &&
         fread(line->palette, sizeof(line->palette), 1, file) == 1 &&
         fread(line->oam, sizeof(line->oam), 1, file) == 1 &&
         fread(source, 0x10000, 1, file) == 1 &&
         fread(line->high_oam, sizeof(line->high_oam), 1, file) == 1;
    if (ok) {
      line->vram = SnesRasterSnapshotCapture(&vram_snapshots[current ^ 1], source, !SM_RASTER_FULL_COPY);
      ok = line->vram != NULL;
    }
  }
  free(source);
  if (ok) ok = fread((unsigned char *)next + offsetof(SmSourceFrame, ram),
      SM_CAPTURE_TAIL_BYTES, 1, file) == 1 &&
      *((const unsigned char *)next + offsetof(SmSourceFrame, valid)) == 1 &&
      *((const unsigned char *)next + offsetof(SmSourceFrame, object_state_valid)) <= 1 &&
      next->captured == 224;
  if (ok && header[1]==3) {
    uint32_t bytes;
    ok=fread(&bytes,sizeof(bytes),1,file)==1 && bytes>=sizeof(SmRoomScene) && bytes<=SmRoomSceneBytes(SM_ROOM_RESIDENTS);
    if (ok) { next->rooms=malloc(bytes); ok=next->rooms && fread(next->rooms,bytes,1,file)==1; }
    if (ok) ok=bytes==SmRoomSceneBytes(next->rooms->count) && SmRoomSceneValid(next->rooms);
  }
  if (ok) ok=fgetc(file)==EOF;
  fclose(file);
  capture_failed[current ^ 1] = !ok;
  if (ok) ok = scene_build(next);
  if (ok) current ^= 1;
  else next->valid = false;
  return ok;
}

static unsigned read16(const uint8_t *ram, unsigned address) {
  return ram[address] | (ram[address + 1] << 8);
}
static bool object_publication_matches(const uint8_t *ram, const Ppu *p) {
  /* The actual $0370/$0570 DMA upload is the publication signature. A CPU
   * update or an NMI call alone does not prove that new OAM reached the PPU. */
  for (unsigned i = 0; i < 256; ++i)
    if (read16(ram, 0x370 + i * 2) != p->oam[i]) return false;
  return !memcmp(ram + 0x570, p->highOam, 32);
}
static const uint8_t *find_object_publication(const Ppu *p) {
  const uint8_t *owner = NULL;
  for (unsigned age = 0; age < object_publication_count; ++age) {
    unsigned index = (object_publication_head + SM_OBJECT_PUBLICATIONS - 1 - age) % SM_OBJECT_PUBLICATIONS;
    if (object_publication_matches(object_publications[index], p)) {
      owner = object_publications[index]; break;
    }
  }
  if (!owner && displayed_object_valid && object_publication_matches(displayed_object_ram, p))
    owner = displayed_object_ram;
  return owner;
}
static void select_object_publication(SmSourceFrame *f, const Ppu *p) {
  const uint8_t *owner = find_object_publication(p);
  f->object_state_valid = owner != NULL;
  if (!owner) return;
  memcpy(f->object_ram, owner, sizeof(f->object_ram));
  if (owner != displayed_object_ram) memcpy(displayed_object_ram, owner, sizeof(displayed_object_ram));
  displayed_object_valid = true;
}
static bool room_state(unsigned state) {
  /* Unpausing begins with a menu fade (16), then restores room graphics
   * under forced blank (17). The room is ready for scanout in state 18. */
  return (state >= 7 && state <= 13) || (state >= 18 && state <= 25) ||
         state == 27 || (state >= 32 && state <= 38) || state == 42;
}
/* Cinematics reuse gameplay actor RAM for their own objects and scripts.
 * Their captured OAM is valid; interpreting those words as gameplay maps
 * invents sprites in the wider margins. */
static bool gameplay_actor_state(unsigned state) {
  return room_state(state) && state != 34 && state != 37;
}
static bool foreground_room_visible(const uint8_t *ram) {
  unsigned state=read16(ram,0x998),phase=read16(ram,0x99c);
  return state==7 || state==8 || state==12 || state==18 || state==9 || state==10 ||
      (state==11 && (phase<=0xe2db || phase>=0xe6a2));
}
bool SmRendererPowerBombWidths(const uint8_t profile[160], unsigned radius,
                              int16_t widths[192]) {
  if (!profile || !widths || radius > 255) return false;
  int16_t result[192];
  for (unsigned row = 0; row < 192; ++row) result[row] = -1;
  int row = (int)(radius * profile[128] >> 8);
  if (row >= 192) return false;
  int width = 0;
  for (unsigned point = 96; point < 128; ++point) {
    int end = (int)(radius * profile[point + 32] >> 8);
    if (end > row) return false;
    width = (int)(radius * profile[point] >> 8);
    /* Retail includes both endpoints; the next segment overwrites their
     * shared row. Preserve this detail and the final centerward fill. */
    for (int y = row; y >= end; --y) result[y] = (int16_t)width;
    row = end;
  }
  for (; row >= 0; --row) result[row] = (int16_t)width;
  memcpy(widths, result, sizeof(result));
  return true;
}
static int lerp_pixel(int old, int now, double alpha) {
  return (int)lround(old + (now - old) * alpha);
}
static bool continuous_frames(const SmSourceFrame *old, const SmSourceFrame *now) {
  return old->valid && old->number + 1 == now->number &&
      read16(old->ram, 0x79b) == read16(now->ram, 0x79b) &&
      read16(old->ram, 0x998) == read16(now->ram, 0x998) &&
      abs((int)read16(old->ram, 0x911) - (int)read16(now->ram, 0x911)) <= 32 &&
      abs((int)read16(old->ram, 0x915) - (int)read16(now->ram, 0x915)) <= 32;
}

/* Match an actual Samus ROM map entry, not a screen proximity or OAM-slot
 * heuristic. Echoes, projectiles and reused reservations stay discrete unless
 * their coordinates and tile identity genuinely match the player map. */
static bool samus_cannon_piece(const SmSourceFrame *f, unsigned position,
                               unsigned attr, unsigned high) {
  const uint8_t *ram = f->object_ram;
  unsigned pose = read16(ram, 0xa1c), frame = read16(ram, 0xa96);
  unsigned arm = read16(ram, 0xaa8), mode = read16(ram, 0xaac) & 15;
  if ((attr & 0x3fff) != 0x281f || (high & 3) || !f->object_state_valid ||
      pose >= 253 || frame >= 64 || !arm || arm > 4 || (mode != 1 && mode != 2)) return false;
  /* $90:C663 emits this separate 8x8 piece; it is not in either $92 Samus
   * body map. Verify its pose/animation offset and exact character flags. */
  const uint8_t *table = rom_bytes(0x90, 0xc7df + pose * 2, 2);
  const uint8_t *params = rom_bytes(0x91, 0xb629 + pose * 8, 8);
  if (!table || !params) return false;
  unsigned address = read16(table, 0);
  const uint8_t *data = rom_bytes(0x90, address, 3);
  if (!data) return false;
  unsigned direction = (data[0] & 128) && frame ? data[2] & 127 : data[0] & 127;
  const uint8_t *character = rom_bytes(0x90, 0xc791 + direction * 2, 2);
  const uint8_t *offset = rom_bytes(0x90, address + (data[0] & 128 ? 4 : 2) + frame * 2, 2);
  if (direction >= 10 || !character || !offset || read16(character, 0) != attr) return false;
  int x = (int16_t)(uint16_t)(read16(ram, 0xaf6) - read16(ram, 0x911) + (int8_t)offset[0]);
  int y = (int16_t)(uint16_t)(read16(ram, 0xafa) - read16(ram, 0x915) - params[4] + (int8_t)offset[1]);
  return x >= 0 && x < 256 && y >= 0 && y < 256 && position == (unsigned)(x | (y << 8));
}
/* A moving elevator can carry Samus outside the 8-bit OBJ Y range
 * before the room fade. Keep the OAM publisher's full position even
 * when interpolation and neighboring rooms are disabled. */
static bool elevator_ride(const SmSourceFrame *f) {
  return f->object_state_valid && read16(f->object_ram,0xa5c)==0xec14 &&
      read16(f->object_ram,0xe18)!=0 &&
      gameplay_actor_state(read16(f->object_ram,0x998));
}

static bool samus_piece(const SmSourceFrame *f, unsigned position,
                        unsigned attr, unsigned high) {
  if (samus_cannon_piece(f, position, attr, high)) return true;
  const uint8_t *ram=f->object_ram;
  bool elevator=elevator_ride(f);
  unsigned pose=read16(ram,0xa1c),frame=read16(ram,0xa96);
  if (elevator) {
    if (pose>=253 || frame>=64) return false;
    /* $90:868D emits the front-facing visor separately from both maps. */
    if (!pose && attr==0x3821 && !(high&3) &&
        (position&255)==((read16(ram,0xaf6)-read16(ram,0x911)-7)&255) &&
        (position>>8)==((read16(ram,0xafa)-read16(ram,0x915)-17)&255)) return true;
  }
  for (unsigned half = 0; half < 2; ++half) {
    unsigned index = read16(ram, 0xac8 + half * 2);
    if (elevator) {
      /* $90:8A00 reads pose maps directly. The ordinary animation's
       * cached $0AC8/$0ACA indices still describe the previous pose. */
      const uint8_t *entry=rom_bytes(0x92,(half ? 0x945d : 0x9263)+pose*2,2);
      if (!entry) continue;
      index=read16(entry,0)+frame;
    }
    if (index > 0x7fff || (half && !index)) continue;
    const uint8_t *table = rom_bytes(0x92, 0x808d + index * 2, 2);
    if (!table) continue;
    unsigned map = read16(table, 0);
    const uint8_t *data = rom_bytes(0x92, map, 2);
    if (!data) continue;
    unsigned count = read16(data, 0);
    if (!count || count > 128) continue;
    data = rom_bytes(0x92, map + 2, count * 5);
    if (!data) continue;
    for (unsigned i = 0; i < count; ++i) {
      const uint8_t *entry = data + i * 5;
      unsigned offset = read16(entry, 0);
      unsigned x = (read16(f->object_ram, 0xb04) + offset) & 511;
      unsigned y = (read16(f->object_ram, 0xb06) + entry[2]) & 255;
      if (attr == read16(entry, 3) &&
          x == ((position & 255) | ((high & 1) << 8)) &&
          y == (position >> 8) && (offset >> 15) == ((high >> 1) & 1))
        return true;
    }
  }
  return false;
}
static bool map_piece(unsigned bank, unsigned map, int x, int y,
                      unsigned palette, unsigned base, unsigned position,
                      unsigned attr, unsigned high, int *actual_x) {
  const uint8_t *data = rom_bytes(bank, map, 2);
  if (!data) return false;
  unsigned count = read16(data, 0);
  if (!count || count > 128) return false;
  data = rom_bytes(bank, map + 2, count * 5);
  if (!data) return false;
  for (unsigned i = 0; i < count; ++i) {
    const uint8_t *entry = data + i * 5;
    unsigned offset = read16(entry, 0);
    if (((x + offset) & 511) == ((position & 255) | ((high & 1) << 8)) &&
        ((y + entry[2]) & 255) == (position >> 8) &&
        (offset >> 15) == ((high >> 1) & 1) &&
        (uint16_t)(palette | (base + read16(entry, 3))) == attr) {
      int dx = (int)(offset & 511);
      if (dx & 256) dx -= 512;
      *actual_x = x + dx;
      return true;
    }
  }
  return false;
}
static bool enemy_piece(const SmSourceFrame *f, unsigned slot,
                        unsigned position, unsigned attr, unsigned high, int *actual_x) {
  const uint8_t *ram = f->object_ram, *e = ram + 0xf78 + slot * 64;
  if (!read16(e, 0) || read16(e, 0) == 0xdaff || (read16(e, 14) & 0x300))
    return false;
  /* Shaking is intentionally discrete: its timer is changed during OAM
   * construction, so the owner snapshot alone cannot prove its phase. */
  if (read16(e, 42)) return false;
  int x = (int)read16(e, 2) - (int)read16(ram, 0x911) +
          (int16_t)read16(ram, 0x7010 + slot * 64);
  int y = (int)read16(e, 6) - (int)read16(ram, 0x915) +
          (int16_t)read16(ram, 0x7012 + slot * 64);
  unsigned palette = read16(e, 30), frozen = read16(e, 38);
  if (read16(e, 36) && (read16(ram, 0xe44) & 2)) palette = 0;
  else if (frozen && (frozen >= 0x5a || (frozen & 2))) palette = 3072;
  unsigned bank = e[46], map = read16(e, 22), base = read16(e, 32);
  if (!(read16(e, 16) & 4))
    return map_piece(bank, map, x, y, palette, base, position, attr, high, actual_x);
  const uint8_t *ext = rom_bytes(bank, map, 2);
  if (!ext) return false;
  unsigned count = ext[0]; /* A0:944A reads the byte count; header high byte is independent */
  if (!count || count > 64) return false;
  ext = rom_bytes(bank, map + 2, count * 8);
  if (!ext) return false;
  for (unsigned i = 0; i < count; ++i) {
    const uint8_t *child = ext + i * 8;
    if (map_piece(bank, read16(child, 4), x + (int16_t)read16(child, 0),
                  y + (int16_t)read16(child, 2), palette, base, position, attr, high, actual_x))
      return true;
  }
  return false;
}
static bool bg2_owner_motion(const SmSourceFrame *f, const SmSourceFrame *old,
                         unsigned slot, int *dx, int *dy) {
  if (!old || !f->object_state_valid || !old->object_state_valid) return false;
  const uint8_t *e = f->object_ram + 0xf78 + slot * 64;
  const uint8_t *before = old->object_ram + 0xf78 + slot * 64;
  if (!read16(e, 0) || read16(e, 0) != read16(before, 0) || e[46] != before[46] ||
      read16(e, 22) < 0x8000 || read16(before, 22) < 0x8000 ||
      ((read16(e, 16) ^ read16(before, 16)) & 4) ||
      ((read16(e, 14) | read16(before, 14)) & 0x300) ||
      read16(e, 42) || read16(before, 42)) return false;
  int world_dx = (int)read16(before, 2) - (int)read16(e, 2);
  int world_dy = (int)read16(before, 6) - (int)read16(e, 6);
  *dx = world_dx + (int)read16(f->object_ram, 0x911) - (int)read16(old->object_ram, 0x911) +
      (int16_t)read16(old->object_ram, 0x7010 + slot * 64) -
      (int16_t)read16(f->object_ram, 0x7010 + slot * 64);
  *dy = world_dy + (int)read16(f->object_ram, 0x915) - (int)read16(old->object_ram, 0x915) +
      (int16_t)read16(old->object_ram, 0x7012 + slot * 64) -
      (int16_t)read16(f->object_ram, 0x7012 + slot * 64);
  return abs(world_dx) <= 32 && abs(world_dy) <= 32 && abs(*dx) <= 32 && abs(*dy) <= 32;
}
#include "sm_door_visual.inc"

void SmRendererReset(void) {
  sight_mask_width = 0;
  door_visual.active = false;
  foreground_key=NULL;
  free(pending_rooms); pending_rooms=NULL;
  free(frames[0].rooms); free(frames[1].rooms);
  scene_reset();
  SnesHdFrameDestroy(hd_frame); hd_frame = NULL;
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  native_center_source = NULL;
  memset(native_centers, 0, sizeof(native_centers));
#endif
#if SM_NATIVE_RASTER
  SnesRasterImageReset(&stock_images[0]);
  SnesRasterImageReset(&stock_images[1]);
  native_capture = false;
#endif
  memset(frames, 0, sizeof(frames));
  hardware_raster.tracking=false;
  capture_failed[0] = capture_failed[1] = false;
  current = 0;
  captured_mode7 = false;
  captured_mosaic = false;
  captured_motion = false;
  captured_edge = false;
  captured_effect = false;
  captured_grapple = false;
  captured_rotation = false;
  captured_power_bomb_phases = 0;
  memset(power_bomb_phase_observations, 0, sizeof(power_bomb_phase_observations));
  captured_room_count = stable_room_key = stable_room_frames = 0;
  object_state_latched = false;
  object_publication_head = object_publication_count = 0;
  displayed_object_valid = false;
}
void SmRendererBeginFrame(const uint8_t ram[0x20000], unsigned number) {
  hardware_raster.tracking=false;
  current ^= 1;
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  native_center_source = NULL;
  memset(native_centers[current], 0, sizeof(native_centers[0]));
#endif
#if SM_NATIVE_RASTER
  SnesRasterImageReset(&stock_images[current]);
#endif
  SmSourceFrame *f = &frames[current];
  free(f->rooms); f->rooms=pending_rooms; pending_rooms=NULL;
  f->valid = false;
  f->captured = 0;
  capture_failed[current] = !SnesRasterSnapshotBegin(&vram_snapshots[current], 0x10000, 224);
  f->number = number;
  memcpy(f->ram, ram, sizeof(f->ram));
  if (foreground_room_visible(ram)) {
    int px=(int16_t)read16(ram,0xaf6),py=(int16_t)read16(ram,0xafa);
    SmDoorMirrorView(scenery_rom_byte,NULL,f->ram,px,py);
    for (unsigned i=0;f->rooms && f->rooms->root==read16(ram,0x79b) && i<f->rooms->count;++i) {
      SmRoomImage *image=&f->rooms->rooms[i];
      SmDoorMirrorView(scenery_rom_byte,NULL,image->ram,px-image->placement.x,py-image->placement.y);
    }
  }
  unsigned latest = (object_publication_head + SM_OBJECT_PUBLICATIONS - 1) % SM_OBJECT_PUBLICATIONS;
  memcpy(f->object_ram, object_state_latched ? object_publications[latest] : ram, sizeof(f->object_ram));
  /* Resolve against actual uploaded OAM when raster capture begins. Pending
   * game state cannot stand in for a held or deferred display publication. */
  f->object_state_valid = false;
  object_state_latched = false;
}
void SmRendererBeginHardwareRaster(const Ppu *p) {
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  native_center_source = p;
#endif
#if SM_NATIVE_RASTER
  native_capture = p && !frames[current].valid && !frames[current].captured;
  if (native_capture) SnesRasterImageBegin(&stock_images[current], p);
#endif
  hardware_raster.tracking=false;
#if SM_RASTER_TRACK_WRITES && !SNESRECOMP_TRACE
  if(p) {
    hardware_raster.ppu=p;hardware_raster.writes=p->vramWriteCount;
    hardware_raster.uncertain=true;
    hardware_raster.tracking=!p->widescreenLineEnhancer;
  }
#else
  (void)p;
#endif
}
void SmRendererEndHardwareRaster(void) {
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  native_center_source = NULL;
#endif
  hardware_raster.tracking=false;
#if SM_NATIVE_RASTER
  native_capture = false;
#endif
}
unsigned SmRendererNativeLines(void) {
#if SM_NATIVE_RASTER
  return stock_images[current].count;
#else
  return 0;
#endif
}
bool SmRendererClaimNativeLine(const Ppu *p, unsigned line) {
#if SM_NATIVE_RASTER
  const SmSourceFrame *f = &frames[current];
#if SM_NATIVE_CENTER_REUSE
  if (line >= 1 && line <= 224 && native_centers[current][line - 1]) return false;
#endif
  if (!native_capture || capture_failed[current] || line < 1 || line > 224 ||
      f->captured != line || !SnesRasterImageCanDefer(p) ||
      !room_state(read16(f->ram, 0x998)) || (p->bgmode & 7) != 1 || (p->mosaic >> 4)) return false;
  /* The HUD copies original OBJ/BG pixels as an opaque screen-space band. */
  if (line <= 32 && p->screenEnabled[0] == 4 && !p->cgadsub && !p->cgwsel) return false;
  return SnesRasterImageClaim(&stock_images[current], line);
#else
  (void)p; (void)line; return false;
#endif
}
void SmRendererHardwareVramChanged(void) { hardware_raster.uncertain=true; }
void SmRendererCaptureLine(const Ppu *p, unsigned line) {
  if (!p || capture_failed[current] || line < 1 || line > 224) return;
  SmSourceFrame *f = &frames[current];
  if (line != f->captured + 1) return;
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
  /* The current compositor draws all OAM entries. A hardware-limited source
   * is therefore not a compatible provider. Do not change guest/status flags
   * to obtain one; retain the existing deferred/full-custom path instead. */
  native_centers[current][line - 1] = native_capture && native_center_source == p &&
      SnesRasterImageCanDefer(p) && room_state(read16(f->ram, 0x998)) &&
      (p->renderFlags & (kPpuRenderFlags_NewRenderer | kPpuRenderFlags_NoSpriteLimits)) ==
          (kPpuRenderFlags_NewRenderer | kPpuRenderFlags_NoSpriteLimits) &&
      (g_snes_ppu_dbg_layer_mask & 31) == 31 && !(p->oamaddh & 0x80) &&
      (p->bgmode & 7) == 1 && !(p->mosaic >> 4);
#endif
  SmRasterLine *l = &f->lines[line - 1];
  if (line == 1) select_object_publication(f, p);
  memcpy(l->registers, p, sizeof(l->registers));
  memcpy(l->palette, p->cgram, sizeof(l->palette));
  memcpy(l->oam, p->oam, sizeof(l->oam));
  memcpy(l->high_oam, p->highOam, sizeof(l->high_oam));
#if SM_RASTER_TRACK_WRITES
  if(p!=hardware_raster.ppu || p->widescreenLineEnhancer)hardware_raster.tracking=false;
  if(!SM_RASTER_FULL_COPY && hardware_raster.tracking && !hardware_raster.uncertain &&
      f->captured && hardware_raster.writes==p->vramWriteCount)
    l->vram=vram_snapshots[current].images[vram_snapshots[current].count-1];
  else
#endif
    l->vram = SnesRasterSnapshotCapture(&vram_snapshots[current], p->vram, !SM_RASTER_FULL_COPY);
#if SM_RASTER_TRACK_WRITES
  hardware_raster.writes=p->vramWriteCount;hardware_raster.uncertain=false;
#endif
  if (!l->vram) {
#if SM_NATIVE_RASTER
    if (stock_images[current].count && !SnesRasterImageRecoverPrefix(
        &stock_images[current], f->stock, p, read_stock_line, f, f->captured)) abort();
#endif
    capture_failed[current] = true; return;
  }
  ++f->captured;
}
bool SmRendererEndFrame(const uint32_t stock[256 * 224]) {
  SmSourceFrame *f = &frames[current];
  if (!stock || capture_failed[current] || f->captured != 224) return false;
  memcpy(f->stock, stock, sizeof(f->stock));
  f->valid = true;
  if (!scene_build(f)) { f->valid = false; return false; }
  const char *motion_prefix = getenv("SM_CAPTURE_MOTION_PREFIX");
  const char *motion_after = getenv("SM_CAPTURE_MOTION_AFTER");
  const char *motion_pose_change = getenv("SM_CAPTURE_MOTION_POSE_CHANGE");
  const SmSourceFrame *previous = &frames[current ^ 1];
  update_door_visual(previous, f);
  const char *rotation_prefix = getenv("SM_CAPTURE_ROTATION_PREFIX");
  if (rotation_prefix && !captured_rotation && continuous_frames(previous, f) &&
      room_state(read16(f->ram, 0x998)) && (read16(f->ram, 0x93f) & 0x8000)) {
    SnesRenderRegisters now, before;
    memcpy(&now, f->lines[100].registers, PPU_SAVESTATE_REGS_SIZE);
    memcpy(&before, previous->lines[100].registers, PPU_SAVESTATE_REGS_SIZE);
    if ((now.bgmode & 7) == 7 && (before.bgmode & 7) == 7 && now.inidisp == 15 && before.inidisp == 15 &&
        abs((int16_t)now.m7matrix[1]) >= 16 &&
        memcmp(now.m7matrix, before.m7matrix, 4 * sizeof(now.m7matrix[0]))) {
      char path[1024];
      int n = snprintf(path, sizeof(path), "%s.previous.capture", rotation_prefix);
      bool saved = n > 0 && n < (int)sizeof(path) && save_capture(previous, path);
      n = snprintf(path, sizeof(path), "%s.current.capture", rotation_prefix);
      if (saved && n > 0 && n < (int)sizeof(path) && save_capture(f, path)) {
        captured_rotation = true;
        fprintf(stderr, "SM rotation capture: frame=%u room=%04x A=%d B=%d\n", f->number,
                read16(f->ram, 0x79b), (int16_t)now.m7matrix[0], (int16_t)now.m7matrix[1]);
      }
    }
  }
  const char *grapple_prefix = getenv("SM_CAPTURE_GRAPPLE_PREFIX");
  const char *grapple_min_env = getenv("SM_CAPTURE_GRAPPLE_MIN_LENGTH");
  unsigned grapple_min = grapple_min_env ? (unsigned)atoi(grapple_min_env) : 32;
  if (!grapple_min || grapple_min > 127) grapple_min = 32;
  if (grapple_prefix && !captured_grapple && continuous_frames(previous, f) &&
      room_state(read16(f->ram, 0x998)) &&
      read16(f->object_ram, 0xd32) != 0xc4f0 &&
      read16(f->object_ram, 0xcfe) >= grapple_min && read16(f->object_ram, 0xcfe) < 128) {
    SnesRenderRegisters raster;
    memcpy(&raster, f->lines[64].registers, PPU_SAVESTATE_REGS_SIZE);
    if (raster.inidisp == 15 && (raster.screenEnabled[0] & 16)) {
      char path[1024];
      int n = snprintf(path, sizeof(path), "%s.previous.capture", grapple_prefix);
      bool saved = n > 0 && n < (int)sizeof(path) && save_capture(previous, path);
      n = snprintf(path, sizeof(path), "%s.current.capture", grapple_prefix);
      if (saved && n > 0 && n < (int)sizeof(path) && save_capture(f, path)) {
        captured_grapple = true;
        fprintf(stderr, "SM grapple capture: frame=%u length=%u function=%04x\n", f->number,
                read16(f->object_ram, 0xcfe), read16(f->object_ram, 0xd32));
      }
    }
  }
  const char *rooms_prefix = getenv("SM_CAPTURE_ROOMS_PREFIX");
  if (rooms_prefix && captured_room_count < 128) {
    SnesRenderRegisters raster;
    memcpy(&raster, f->lines[64].registers, PPU_SAVESTATE_REGS_SIZE);
    unsigned mode = raster.bgmode & 7;
    unsigned key = read16(f->ram, 0x79b) | (mode << 16);
    bool ready = room_state(read16(f->ram, 0x998)) && (mode == 1 || mode == 7);
    for (unsigned y = 32; ready && y < 224; ++y) {
      memcpy(&raster, f->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      ready = raster.inidisp == 15 && (raster.bgmode & 7) == mode;
    }
    if (!ready || key != stable_room_key) stable_room_frames = 0;
    stable_room_key = key;
    if (ready && ++stable_room_frames == 5) {
      bool seen = false;
      for (unsigned i = 0; i < captured_room_count; ++i) seen |= captured_rooms[i] == key;
      if (!seen) {
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s.%04x.m%u.capture", rooms_prefix, key & 0xffff, mode);
        if (n > 0 && n < (int)sizeof(path) && save_capture(f, path)) {
          captured_rooms[captured_room_count++] = key;
          fprintf(stderr, "SM room capture: frame=%u room=%04x mode=%u\n", f->number, key & 0xffff, mode);
        }
      }
    }
  }
  const char *power_bomb_prefix = getenv("SM_CAPTURE_POWERBOMB_PREFIX");
  if (power_bomb_prefix && (read16(f->ram, 0x592) & 0x8000)) {
    static const unsigned phases[] = {0x90df, 0x91a8, 0x8de9, 0x8eb2, 0x8b98};
    for (unsigned slot = 0; slot < 6; ++slot) {
      unsigned instruction = read16(f->ram, 0x18f0 + slot * 2);
      for (unsigned phase = 0; phase < 5; ++phase) {
        if (instruction != phases[phase] || (captured_power_bomb_phases & (1u << phase))) continue;
        /* Setup and the first generated table can precede the next NMI's
         * pointer latch. Retain a later observation for raster comparison. */
        if (++power_bomb_phase_observations[phase] < 3) continue;
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s.%04x.capture", power_bomb_prefix, instruction);
        if (n > 0 && n < (int)sizeof(path) && save_capture(f, path)) {
          captured_power_bomb_phases |= 1u << phase;
          fprintf(stderr, "SM power-bomb capture: frame=%u phase=%04x slot=%u\n", f->number, instruction, slot);
        }
      }
    }
  }
  const char *effect_prefix = getenv("SM_CAPTURE_EFFECT_PREFIX");
  if (effect_prefix && !captured_effect && continuous_frames(previous, f) &&
      room_state(read16(f->ram, 0x998))) {
    int slot = moving_effect_slot(f, previous);
    if (slot >= 0) {
      char path[1024];
      int n = snprintf(path, sizeof(path), "%s.previous.capture", effect_prefix);
      bool saved = n > 0 && n < (int)sizeof(path) && save_capture(previous, path);
      n = snprintf(path, sizeof(path), "%s.current.capture", effect_prefix);
      captured_effect = saved && n > 0 && n < (int)sizeof(path) && save_capture(f, path);
      if (captured_effect)
        fprintf(stderr, "SM effect capture: frames=%u/%u B4_slot=%d\n", previous->number, f->number, slot);
    }
  }
  const char *edge_prefix = getenv("SM_CAPTURE_EDGE_PREFIX");
  if (edge_prefix && !captured_edge && continuous_frames(previous, f) &&
      room_state(read16(f->ram, 0x998)) && has_edge_motion(f, previous)) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s.previous.capture", edge_prefix);
    bool saved = n > 0 && n < (int)sizeof(path) && save_capture(previous, path);
    n = snprintf(path, sizeof(path), "%s.current.capture", edge_prefix);
    captured_edge = saved && n > 0 && n < (int)sizeof(path) && save_capture(f, path);
  }
  if (motion_prefix && !captured_motion &&
      (!motion_after || f->number >= strtoul(motion_after, NULL, 10)) &&
      continuous_frames(previous, f) &&
      room_state(read16(f->ram, 0x998)) &&
      (!motion_pose_change || !atoi(motion_pose_change) ||
       read16(f->object_ram, 0xa1c) != read16(previous->object_ram, 0xa1c)) &&
      has_samus_motion(f, previous) &&
      (read16(f->object_ram, 0xb04) != read16(previous->object_ram, 0xb04) ||
       read16(f->object_ram, 0xb06) != read16(previous->object_ram, 0xb06))) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s.previous.capture", motion_prefix);
    bool saved = n > 0 && n < (int)sizeof(path) && save_capture(previous, path);
    n = snprintf(path, sizeof(path), "%s.current.capture", motion_prefix);
    captured_motion = saved && n > 0 && n < (int)sizeof(path) && save_capture(f, path);
  }
  const char *mode7_path = getenv("SM_CAPTURE_MODE7");
  if (mode7_path && !captured_mode7 && room_state(read16(f->ram, 0x998))) {
    for (unsigned y = 32; y < 224; ++y) {
      const uint8_t *regs = f->lines[y].registers;
      if ((regs[4] & 7) == 7 && regs[0] == 15) {
        captured_mode7 = SmRendererSaveCapture(mode7_path);
        break;
      }
    }
  }
  const char *mosaic_path = getenv("SM_CAPTURE_MOSAIC");
  if (mosaic_path && !captured_mosaic && room_state(read16(f->ram, 0x998))) {
    for (unsigned y = 32; y < 224; ++y) {
      SnesRenderRegisters raster;
      memcpy(&raster, f->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      if ((raster.bgmode & 7) == 1 && !(raster.inidisp & 128) &&
          (raster.inidisp & 15) && raster.mosaic > 15 &&
          (raster.mosaic & (raster.screenEnabled[0] | raster.screenEnabled[1]) & 7)) {
        captured_mosaic = SmRendererSaveCapture(mosaic_path);
        break;
      }
    }
  }
  return true;
}

/* $7F:0002 block map and $7E:A000 block definitions, matching the
 * decomp's row/column streamer. Invalid coordinates are transparent, never
 * wrapped to unrelated room data. No scroll permissions/AI are modified. */
bool SmRendererRoomTile(const uint8_t ram[0x20000], int x, int y,
                        uint16_t *entry) {
  return SmRendererRoomLayerTile(ram, 0, x, y, entry);
}
static uint16_t room_block_tile(const uint8_t *ram, unsigned block, int x, int y) {
  unsigned qx = ((unsigned)x / 8 & 1) ^ ((block >> 10) & 1);
  unsigned qy = ((unsigned)y / 8 & 1) ^ ((block >> 11) & 1);
  unsigned table = 0xa000 + (block & 1023) * 8 + (qy * 2 + qx) * 2;
  return (uint16_t)(read16(ram, table) ^ ((block & 0xc00) << 4));
}
bool SmRendererRoomLayerTile(const uint8_t ram[0x20000], unsigned layer,
                            int x, int y, uint16_t *entry) {
  if (!ram || !entry || layer > 1 || x < 0 || y < 0) return false;
  unsigned w = read16(ram, 0x7a5), h = read16(ram, 0x7a7);
  unsigned bx = (unsigned)x / 16, by = (unsigned)y / 16;
  /* LoadLevelDataAndOtherThings reserves 0x6400 bytes per layer. */
  if (!w || !h || (uint64_t)w * h > 0x3200 || bx >= w || by >= h) return false;
  unsigned address = (layer ? 0x19602 : 0x10002) + 2 * (by * w + bx);
  if (address >= 0x20000 - 1) return false;
  unsigned block = read16(ram, address);
  *entry = room_block_tile(ram, block, x, y);
  return true;
}
static unsigned tile_pixel(const uint16_t *vram, unsigned address, int x, int y, int bpp) {
  unsigned a = (address + y) & 0x7fff;
  unsigned shift = 7 - x;
  unsigned bits = vram[a] >> shift;
  unsigned pixel = (bits & 1) | ((bits >> 7) & 2);
  if (bpp == 4) {
    bits = vram[(a + 8) & 0x7fff] >> shift;
    pixel |= ((bits & 1) << 2) | ((bits >> 5) & 8);
  }
  return pixel;
}

/* Nonrectangular rooms retain whole unused screens in their rectangular
 * level allocation. The ROM fills those screens with solid block $83FF,
 * whose diagnostic cross tile is never meant to enter the camera. Treat
 * only a completely filled screen as padding: a real wall, hidden passage
 * or PLM change in an otherwise filled screen must remain visible. */
static void room_padding_screens(const uint8_t *ram, uint8_t padding[256], uint16_t fill[256]) {
  memset(padding, 0, 256);
  memset(fill, 0, 256 * sizeof(*fill));
  uint16_t walls[256] = {0};
  unsigned w = read16(ram, 0x7a5), h = read16(ram, 0x7a7);
  if (!w || !h || (w & 15) || (h & 15) || w > 256 || h > 256 ||
      (uint64_t)w * h > 0x3200) return;
  for (unsigned sy = 0; sy < h / 16; ++sy)
    for (unsigned sx = 0; sx < w / 16; ++sx) {
      unsigned block = read16(ram, 0x10002 + 2 * (sy * 16 * w + sx * 16));
      bool uniform = true;
      for (unsigned by = sy * 16; uniform && by < sy * 16 + 16; ++by)
        for (unsigned bx = sx * 16; bx < sx * 16 + 16; ++bx)
          if (read16(ram, 0x10002 + 2 * (by * w + bx)) != block) {
            uniform = false; break;
          }
      padding[sy * 16 + sx] = uniform && block == 0x83ff;
      if (uniform && block != 0x83ff && (block & 0xf000) == 0x8000)
        walls[sy * 16 + sx] = (uint16_t)block;
    }
  /* Continue a complete authored wall vertically into adjacent filler.
   * Never propagate through filler or infer a wall from a mixed screen. */
  for (unsigned sy = 0; sy < h / 16; ++sy)
    for (unsigned sx = 0; sx < w / 16; ++sx) {
      unsigned i = sy * 16 + sx;
      if (!padding[i]) continue;
      unsigned above = sy ? walls[i - 16] : 0;
      unsigned below = sy + 1 < h / 16 ? walls[i + 16] : 0;
      if (!above || !below || above == below) fill[i] = (uint16_t)(above ? above : below);
    }
}

/* Host-only reconstruction of $91:CB8E's revealed block map. The high bit
 * marks replacement blocks, whose quadrant swaps do not flip tile pixels. */
static uint16_t xray_blocks[0x3200];
static const uint8_t *xray_rule(const uint8_t *ram, unsigned position) {
  unsigned type = read16(ram, 0x10002 + 2 * position) & 0xf000;
  unsigned bts = ram[0x16402 + position];
  for (unsigned i = 0; i < 17; ++i) {
    const uint8_t *entry = rom_bytes(0x91, 0xd2d6 + 4 * i, 4);
    if (!entry || read16(entry, 0) == 0xffff) return NULL;
    if (read16(entry, 0) != type) continue;
    unsigned list = read16(entry, 2);
    for (unsigned j = 0; j < 257; ++j) {
      const uint8_t *match = rom_bytes(0x91, list + 4 * j, 4);
      if (!match || read16(match, 0) == 0xffff) return NULL;
      if (read16(match, 0) == 0xff00 || read16(match, 0) == bts)
        return rom_bytes(0x91, read16(match, 2), 10);
    }
    return NULL;
  }
  return NULL;
}
static uint16_t xray_entry(const uint8_t *ram, unsigned block, unsigned quadrant) {
  unsigned q = quadrant ^ ((block >> 10) & 3);
  unsigned value = read16(ram, 0xa000 + (block & 1023) * 8 + q * 2);
  return (uint16_t)(value ^ ((block & 0x1000) ? 0 : (block & 0xc00) << 4));
}
bool SmRendererXrayBlocks(const uint8_t ram[0x20000], uint16_t blocks[0x3200]) {
  if (!ram || !blocks) return false;
  unsigned w = read16(ram, 0x7a5), h = read16(ram, 0x7a7);
  if (!w || !h || (uint64_t)w * h > 0x3200) return false;
  unsigned count = w * h;
  for (unsigned i = 0; i < count; ++i) blocks[i] = (uint16_t)(read16(ram, 0x10002 + 2 * i) & 0xfff);
  for (unsigned i = 0; i < count; ++i) {
    const uint8_t *rule = xray_rule(ram, i);
    if (!rule) continue;
    unsigned function = read16(rule, 0);
    if (function == 0xce79 || function == 0xcebb) {
      int x = (int)(i % w), y = (int)(i / w);
      bool vertical = function == 0xce79;
      int step = (int8_t)ram[0x16402 + i];
      unsigned target = i;
      bool resolved = !step;
      for (unsigned n = 0; step && n < count; ++n) {
        if (vertical) y += step; else x += step;
        if (x < 0 || y < 0 || x >= (int)w || y >= (int)h) {
          blocks[i] = 0x10ff; break;
        }
        target = (unsigned)y * w + (unsigned)x;
        step = (int8_t)ram[0x16402 + target];
        unsigned type = read16(ram, 0x10002 + 2 * target) & 0xf000;
        if (type == 0xd000) vertical = true;
        else if (type == 0x5000) { if (step < 0) vertical = false; }
        else { resolved = true; break; }
      }
      if (resolved && (read16(ram, 0x10002 + 2 * target) & 0xf000) == 0x3000) {
        const uint8_t *target_rule = xray_rule(ram, target);
        if (target_rule) blocks[i] = (uint16_t)(0x1000 | (read16(target_rule, 2) & 1023));
      }
      continue;
    }
    if (function == 0xcf3e && read16(ram, 0x79f) != 1) continue;
    if (function != 0xcf36 && function != 0xcf3e && function != 0xcf4e && function != 0xcf62 && function != 0xcf6f) return false;
    blocks[i] = (uint16_t)(0x1000 | (read16(rule, 2) & 1023));
    if ((function == 0xcf4e || function == 0xcf6f) && i % w + 1 < w)
      blocks[i + 1] = (uint16_t)(0x1000 | (read16(rule, 4) & 1023));
    if ((function == 0xcf62 || function == 0xcf6f) && i + w < count)
      blocks[i + w] = (uint16_t)(0x1000 | (read16(rule, function == 0xcf62 ? 2 : 6) & 1023));
    if (function == 0xcf6f && i % w + 1 < w && i + w + 1 < count)
      blocks[i + w + 1] = (uint16_t)(0x1000 | (read16(rule, 8) & 1023));
  }
  /* Uncollected item PLMs override generic block reveals, in guest order. */
  for (int slot = 39; slot >= 0; --slot) {
    if (read16(ram, 0x1c37 + 2 * slot) < 0xdf89) continue;
    unsigned item = read16(ram, 0x1dc7 + 2 * slot);
    if (item >= 512 || (ram[0xd870 + item / 8] & (1u << (item & 7)))) continue;
    unsigned variable = read16(ram, 0xdf0c + 2 * slot);
    const uint8_t *pointer = rom_bytes(0x84, 0x839d + (variable & ~1u), 2);
    const uint8_t *drawing = pointer ? rom_bytes(0x84, read16(pointer, 0), 4) : NULL;
    unsigned block = read16(ram, 0x1c87 + 2 * slot) / 2;
    if (drawing && block < count) blocks[block] = (uint16_t)(0x1000 | (read16(drawing, 2) & 0xbff));
  }
  const uint8_t *state = rom_bytes(0x8f, read16(ram, 0x7bb), 26);
  unsigned specials = state ? read16(state, 16) : 0;
  for (unsigned i = 0; specials && i < count; ++i) {
    const uint8_t *entry = rom_bytes(0x8f, specials + 4 * i, 4);
    if (!entry) return false;
    if (!entry[0] && !entry[1]) break;
    if (entry[0] < w && entry[1] < h)
      blocks[entry[1] * w + entry[0]] = (uint16_t)(0x1000 | (read16(entry, 2) & 0xbff));
  }
  return true;
}

typedef struct SmBg2Object { bool valid; int x, y; bool crocomire, parked; } SmBg2Object;
static bool escape_text_canvas(const uint8_t *ram) {
  if (read16(ram, 0xf78) != 0xec7f || ram[0xfa6] != 0xa9) return false;
  switch (read16(ram, 0xfa8)) {
  case 0xb2d1: case 0xb2e3: case 0xb2f9: case 0xb32a: case 0xb33c: return true;
  default: return false;
  }
}
/* Extended spritemaps explicitly tag BG2 tilemap children with $FFFE
 * ($A0:944A/$96CA). Their tilemap is one moving object, not repeating room
 * scenery. Use the extended spritemap when present. */
static SmBg2Object bg2_object(const SmSourceFrame *f, const SmSourceFrame *old, double alpha) {
  SmBg2Object result = {0};
  /* Draygon's tilemap persists between extended sprite lists, even
   * during the opening pass when the body waits above the room. */
  if (read16(f->ram,0xf78)==0xde3f && SmRoomIs(read16(f->ram,0x79b),SM_ROLE_DRAYGON)) {
    const uint8_t *owner=f->object_state_valid && read16(f->object_ram,0xf78)==0xde3f ?
        f->object_ram : f->ram;
    int x=(int16_t)(read16(owner,0xf7a)-read16(owner,0x911));
    int y=(int16_t)(read16(owner,0xf7e)-read16(owner,0x915));
    int dx,dy;
    if (alpha<1 && bg2_owner_motion(f,old,0,&dx,&dy)) {
      x=lerp_pixel(x+dx,x,alpha); y=lerp_pixel(y+dy,y,alpha);
    }
    return (SmBg2Object){true,x,y,false,false};
  }
  if (!f->object_state_valid) return result;
  for (unsigned slot = 0; slot < 32; ++slot) {
    const uint8_t *e = f->object_ram + 0xf78 + slot * 64;
    if (!read16(e, 0) || (read16(e, 14) & 0x300) || !(read16(e, 16) & 4)) continue;
    unsigned bank = e[46], map = read16(e, 22);
    const uint8_t *data = rom_bytes(bank, map, 2);
    if (!data) continue;
    unsigned n = data[0];
    if (!n || n > 64 || !(data = rom_bytes(bank, map + 2, n * 8))) continue;
    bool tilemap = false;
    for (unsigned i = 0; i < n; ++i) {
      const uint8_t *child = rom_bytes(bank, read16(data + i * 8, 4), 2);
      tilemap |= child && read16(child, 0) == 0xfffe;
    }
    if (!tilemap) continue;
    /* Actors crossing the top or left of the room use signed deltas. */
    int x = (int16_t)(read16(e, 2) - read16(f->object_ram, 0x911));
    int y = (int16_t)(read16(e, 6) - read16(f->object_ram, 0x915));
    int dx, dy;
    if (alpha < 1 && bg2_owner_motion(f, old, slot, &dx, &dy)) {
      x = lerp_pixel(x + dx, x, alpha); y = lerp_pixel(y + dy, y, alpha);
    }
    if (result.valid && (result.x != x || result.y != y)) return (SmBg2Object){0};
    const uint8_t *definition = rom_bytes(0xa0, read16(e, 0), 26);
    bool crocomire = bank == 0xa4 && definition && definition[12] == 0xa4 &&
        read16(definition, 18) == 0x8a5a && read16(definition, 24) == 0x8c04;
    result = (SmBg2Object){true, x, y, crocomire, false};
  }
  return result;
}

typedef struct SmBackgroundLine {
  int shift, size, scroll_x, scroll_y, world_x, world_y, bpp;
  int hud_extra;
  int room_width, room_height, camera_x, camera_y;
  unsigned layer, sc, base, low, high;
  const uint8_t *room, *fx_room;
  const uint8_t *padding_screens;
  const uint16_t *revealed;
  const uint16_t *padding_fill;
  int liquid_surface;                 /* with fx_room: its row in the room, negative for none */
  bool screen_space;
  bool alarm_text;
  bool fx_surface;
  bool object_canvas, draygon;
  bool one_screen;                    /* the room's one screen of this layer repeats beside it */
  int canvas_x, canvas_y, canvas_width, canvas_height, canvas_scroll_x;
} SmBackgroundLine;
/* Bit 11 is unused by the priority/layer/palette pixel encoding. A cleared
 * HUD plane is opaque black, unlike a transparent subscreen backdrop which
 * asks color math to use COLDATA. Keep that distinction without inventing a
 * palette index or exposing repeated HUD texels in the wider view. */
enum { SM_PIXEL_OPAQUE_BLACK = 0x0800, SM_BLANK_CELL = 0x184e };

/* Scroll registers are ten bits, but a 32-tile axis wraps sooner. HDMA can
 * leave an equivalent register alias (e.g. BG2 VOFS256 vs768). Recovering a
 * world offset modulo1024 turns that alias into a false half-room jump. */
static int background_scroll_delta(int difference, unsigned sc, unsigned size, bool vertical) {
  int period = (int)size * (sc & (vertical ? 2u : 1u) ? 64 : 32);
  return ((difference + period / 2) & (period - 1)) - period / 2;
}

static SmBackgroundLine background_line(const SnesRenderRegisters *p, const uint8_t *room, unsigned layer,
                                        SmBg2Object object) {
  static const unsigned low[] = {8, 7, 1}, high[] = {12, 11, 3};
  SmBackgroundLine b = {0};
  b.layer = layer;
  b.shift = PPU_bigTiles(p, layer) ? 4 : 3;
  b.size = 1 << b.shift;
  b.scroll_x = p->hScroll[layer]; b.scroll_y = p->vScroll[layer];
  b.sc = p->bgXsc[layer];
  /* $58/$5A include the HUD/message map at VRAM $5800..$5BFF. The taller
   * $5A map also includes liquid FX at $5C00..$5FFF: classify the addressed
   * page below, not the entire BG3 map as screen-space. */
  b.screen_space = layer == 2 && (b.sc & 0xfc) == 0x58;
  /* Room loading uploads 0x840 bytes of FX map starting at word $5BE0.
   * Its first row (surface bubbles) still belongs to the first $5A page. */
  b.fx_surface = b.screen_space && (b.sc & 2) && read16(room, 0x1964) != 0;
  unsigned fx_type=read16(room,0x196e);
  /* Power Bombs reuse the FX row as a black subscreen canvas outside their
   * window. Cutting holes in that canvas exposes the bright fixed color. */
  if (b.fx_surface && !(read16(room,0x592)&0x8000) &&
      (fx_type==2 || fx_type==4 || fx_type==6)) {
    b.fx_room=room;
    b.liquid_surface=(int16_t)read16(room,fx_type==6 ? 0x195e : 0x1962);
  }
  if (layer==1 && SmRoomIs(read16(room,0x79b),SM_ROLE_DRAYGON) &&
      (room[0xd82c]&1) && !read16(room,0xf78)) {
    /* Retrieval ends by deleting the body, leaving the last BG2 map in
     * VRAM. An empty canvas prevents a scroll wrap from resurrecting it. */
    b.draygon=b.object_canvas=true;
    b.canvas_width=b.canvas_height=0;
  } else if (layer == 1 && escape_text_canvas(room)) {
    /* $A6:C23F gives the escape typewriter a single screen-space canvas. */
    b.object_canvas = true;
    b.canvas_width = b.canvas_height = 256;
    b.canvas_scroll_x = b.scroll_x;
  } else if (layer == 1 && object.valid && (room[0x91b] & 1)) {
    b.object_canvas = true;
    b.canvas_width = b.size * (b.sc & 1 ? 64 : 32);
    b.canvas_height = b.size * (b.sc & 2 ? 64 : 32);
    b.canvas_scroll_x = b.scroll_x;
    /* $A4:8BA4 parks Crocomire's BG2 at HOFS256 when outside the native
     * viewport. Sampling that parking position past X255 wraps his face
     * back onto the edge. Recover its unclamped owner-relative placement
     * for margins only; native pixels retain the original raster register. */
    if (object.crocomire && (object.parked || b.scroll_x == 256))
      b.canvas_scroll_x = 51 - object.x;
    b.canvas_x = object.x - ((object.x + b.canvas_scroll_x) & (b.canvas_width - 1));
    b.canvas_y = object.y - ((object.y + b.scroll_y) & (b.canvas_height - 1));
    if (read16(room,0xf78)==0xde3f && SmRoomIs(read16(room,0x79b),SM_ROLE_DRAYGON)) {
      /* Keep the copy nearest the body, even when the upper or lower
       * wrap of BG2 falls inside the original 256-pixel view. */
      b.draygon=true;
      b.canvas_x=object.x-b.canvas_width/2;
      b.canvas_y=object.y-b.canvas_height/2;
    }
  }
  b.bpp = layer == 2 ? 2 : 4;
  b.base = ((p->bgTileAdr >> (layer * 4)) & 15) * 4096;
  b.low = low[layer];
  b.high = layer == 2 && (p->bgmode & 8) ? 15 : high[layer];
  unsigned width = read16(room, 0x7a5), height = read16(room, 0x7a7);
  if (layer < 2 && width && height && (uint64_t)width * height <= 0x3200) {
    b.room_width = (int)width * 16; b.room_height = (int)height * 16;
    b.camera_x = (int16_t)read16(room, 0x911); b.camera_y = (int16_t)read16(room, 0x915);
    b.world_x = b.camera_x; b.world_y = b.camera_y;
    b.one_screen = layer == 1 && width == 16 && SmRoomIs(read16(room, 0x79b), SM_ROLE_REPEAT_BACKDROP);
  }
  /* $82:E36E installs the destination level before $82:E38E initializes
   * its camera and ring-buffer offsets. That one frame still scans out the
   * departing door. Combining the new level with the old camera invents a
   * second door in the opposite margin; retain hardware tilemap addressing
   * until the destination scroll setup has run. */
  bool layout_ready = read16(room, 0x998) != 11 || read16(room, 0x99c) != 0xe38e;
  /* Scrolling skies stream their own BG2 rows and publish a different
   * horizontal origin on each HDMA band. The decompressed layer map is not
   * that canvas. Extend the captured tilemap/registers across the same row
   * so the clouds cannot split at the original view's edges. */
  unsigned room_code=read16(room,0x7df);
  bool sky=room_code==0xc116 || room_code==0xc11b || room_code==0xc120;
  if (layout_ready && b.size == 8 && (layer == 0 || (layer == 1 && !sky && !(room[0x91b] & 1)))) {
    /* Native scroll includes ring-buffer offsets. Recover the raster delta
     * relative to the live camera, then sample decompressed world data. */
    int camera_x = (int16_t)read16(room, layer ? 0x917 : 0x911);
    int camera_y = (int16_t)read16(room, layer ? 0x919 : 0x915);
    int dx = background_scroll_delta((int)p->hScroll[layer] - camera_x -
              (int)read16(room, layer ? 0x921 : 0x91d), b.sc, b.size, false);
    int dy = background_scroll_delta((int)p->vScroll[layer] - camera_y -
              (int)read16(room, layer ? 0x923 : 0x91f), b.sc, b.size, true);
    b.world_x = camera_x + dx;
    b.world_y = camera_y + dy;
    b.room = room;
  }
  return b;
}

/* Beyond the room there is no liquid: no surface, no body and none of the
 * colour it lends the picture. Inside it everything is drawn as the original
 * draws it, the surface over whatever the level has there. */
static bool liquid_outside(const SmBackgroundLine *b,int x,int y) {
  return b->fx_room && y>32 && !SmRoomLiquidInside(b->fx_room,b->camera_x+x);
}
static bool scenery_hatch_frame(const uint8_t *ram,int x,int y);
static bool scenery_hatch_line(const uint8_t *ram,int y);
static uint16_t background_pixel(const SmBackgroundLine *b, const uint16_t *vram,
                                 int x, int y, bool margin) {
  if (b->hud_extra) {
    int sx = x + b->hud_extra;
    if (sx < 80) x = sx;
    else if (sx >= 80 + b->hud_extra && sx < 208 + b->hud_extra) x = sx - b->hud_extra;
    else if (sx >= 208 + 2 * b->hud_extra) x = sx - 2 * b->hud_extra;
    else return (uint16_t)((b->low << 12) | (2 << 8) | SM_PIXEL_OPAQUE_BLACK);
    margin = false;
  }
  if ((margin || b->draygon) && b->object_canvas &&
      (x < b->canvas_x || x >= b->canvas_x + b->canvas_width ||
       y < b->canvas_y || y >= b->canvas_y + b->canvas_height)) return 0;
  const uint16_t black=(uint16_t)((b->low << 12) | (2 << 8) | SM_PIXEL_OPAQUE_BLACK);
  if (margin && liquid_outside(b,x,y)) return black;
  /* During a vertical handoff the HDMA map still wraps at the native screen
   * edge. In the rebased room only the liquid's surface and the rows below it
   * are valid; above them the original shows the effect's blank cell. */
  bool dry=margin && b->fx_room && y>32 && b->liquid_surface>=0 && b->camera_y+y<b->liquid_surface-8;
  int size = b->size;
  int px, py;
  unsigned tile;
  bool hatch=b->room && b->layer==0 &&
      scenery_hatch_frame(b->room,b->world_x+x,b->world_y+y);
  /* The evacuation notice is written to fixed BG1 cells. A crossing
   * can leave a nonzero ring-buffer offset under it. Read only its live
   * glyphs at their screen positions and the terrain at world positions. */
  unsigned glyph=b->alarm_text && (unsigned)x<256 && (unsigned)y<256 ?
      vram[0x5000+(y>>3)*32+(x>>3)] : 0;
  if ((glyph&0x3ff)>=0x182 && (glyph&0x3ff)<=0x19b) {
    tile=glyph;px=x;py=y;
  } else if ((margin || hatch || b->alarm_text) && b->room) {
    int wx = b->world_x + x, wy = b->world_y + y;
    /* The pipe gallery has transparent openings between its rails.
     * Continue the one-screen brick layer behind them at its own scroll. */
    if (margin && b->one_screen) wx=(unsigned)wx&255;
    uint16_t entry;
    if (b->revealed) {
      unsigned w = read16(b->room, 0x7a5), h = read16(b->room, 0x7a7);
      if (wx < 0 || wy < 0 || (unsigned)wx / 16 >= w || (unsigned)wy / 16 >= h) return 0;
      entry = xray_entry(b->room, b->revealed[(unsigned)wy / 16 * w + (unsigned)wx / 16],
                         ((unsigned)wx / 8 & 1) + ((unsigned)wy / 8 & 1) * 2);
    } else {
      unsigned sx = (unsigned)wx / 256, sy = (unsigned)wy / 256;
      unsigned fill = b->padding_fill && sx < 16 && sy < 16 ? b->padding_fill[sy * 16 + sx] : 0;
      if (fill) entry = room_block_tile(b->room, fill, wx, wy);
      else if (!SmRendererRoomLayerTile(b->room, b->layer, wx, wy, &entry)) return 0;
    }
    tile = entry;
    px = wx & 1023;
    py = wy & 1023;
  } else {
    int scroll_x = margin && b->object_canvas ? b->canvas_scroll_x : b->scroll_x;
    px = (x + scroll_x) & 1023; py = (y + b->scroll_y) & 1023;
    int tx = px >> b->shift, ty = py >> b->shift;
    unsigned sc = b->sc;
    unsigned address = (sc & 0xfc) * 256 + (tx & 31) + (ty & 31) * 32;
    if ((sc & 1) && (tx & 32)) address += 1024;
    if ((sc & 2) && (ty & 32)) address += (sc & 1) ? 2048 : 1024;
    /* Message HDMA and boss scrolling can expose any UI row. Preserve its
     * opaque-black subscreen without suppressing the adjacent liquid page
     * selected by the same $5A register on lower gameplay scanlines. */
    if (dry) tile = SM_BLANK_CELL;
    else if (margin && b->screen_space && (address & 0x7c00) == 0x5800 &&
        !(b->fx_surface && address >= 0x5be0)) {
      if (!(b->sc & 2)) return 0;
      /* A row the game left blank ($82:E569 fills them with $184E) is one
       * solid texel of the room effect's third blend colour. That is black for
       * every liquid of the original; where a title tints its rooms with it,
       * the tint belongs to the margins too. */
      if (vram[(address & 0x7fe0) | (x < 0 ? 0 : 31)] != SM_BLANK_CELL) return black;
      tile = SM_BLANK_CELL;
    } else tile = vram[address & 0x7fff];
  }
  int cx = px & (size - 1), cy = py & (size - 1);
  if (tile & 0x4000) cx = size - 1 - cx;
  if (tile & 0x8000) cy = size - 1 - cy;
  unsigned number = ((tile & 1023) + cx / 8 + (cy / 8) * 16) & 1023;
  unsigned pixel = tile_pixel(vram, b->base + number * (b->bpp * 4), cx & 7, cy & 7, b->bpp);
  if (!pixel) return 0;
  unsigned priority = tile & 0x2000 ? b->high : b->low;
  unsigned palette = ((tile >> 10) & 7) * (1u << b->bpp);
  return (priority << 12) | (b->layer << 8) | palette | pixel;
}

typedef struct SmWideWindow {
  bool valid;
  int left, right;
  /* light: inside it COLDATA replaces the black BG3 canvas on every world
   * pixel (suit pickups, Power Bombs), also beyond the room's edge. blast: a
   * Power Bomb's, whose raster registers rule a neighbour's pixels too. */
  bool first, project_center, light, blast;
} SmWideWindow;

static int q8_floor(int value) {
  return value >= 0 ? value / 256 : -((-value + 255) / 256);
}

bool SmRendererXrayBounds(const uint16_t tangent[129], int x, int y,
                          unsigned angle, unsigned half_width,
                          int32_t left[230], int32_t right[230]) {
  if (!tangent || !left || !right || x < -256 || x > 511 || y < 1 || y > 230 ||
      angle > 256 || half_width > 10) return false;
  int a = (int)angle - (int)half_width, b = (int)angle + (int)half_width;
  if (a < 0) a += 256;
  if (b > 256) b -= 256;
  int sa = tangent[a < 128 ? a : a - 128];
  int sb = tangent[b < 128 ? b : b - 128];
  int kind = a < 128 ? (a >= 64 ? 2 : b >= 64 ? 0 : 1) :
                      (a >= 192 ? 1 : b >= 192 ? 3 : 2);
  bool horizontal = !half_width && (angle == 64 || angle == 192);
  bool offscreen = x < 0 || x >= 256;
  for (int row = 0; row < 230; ++row) {
    int delta = row - (y - 1), distance = abs(delta);
    int l = 1, r = 0;
    if (offscreen) {
      /* $91:BE11 selects distinct offscreen routines. There is no apex
       * row: both ramps advance before their first write. Retain the
       * original 16-bit source and each routine's signed bank correction. */
      int base = (x * 256) & 0xffff;
      distance = delta <= 0 ? 1 - delta : delta;
      if (horizontal) {
        if (!delta) { l = -32768; r = 32768; }
      } else if (kind == 0) {
        l = q8_floor(base - 65536 + distance * (delta <= 0 ? sa : sb)); r = 32768;
      } else if (kind == 3) {
        l = -32768; r = q8_floor(base + 65536 - distance * (delta <= 0 ? sb : sa));
      } else if ((kind == 1 && delta <= 0) || (kind == 2 && delta > 0)) {
        int ls, rs, lb, rb;
        if (kind == 1) {
          ls = a < 192 ? sa : -sa; lb = a < 192 ? -65536 : 65536;
          rs = b < 192 ? sb : -sb; rb = b < 192 ? -65536 : 65536;
        } else {
          ls = b < 128 ? sb : -sb; lb = b < 128 ? -65536 : 65536;
          rs = a < 128 ? sa : -sa; rb = a < 128 ? -65536 : 65536;
        }
        l = q8_floor(base + lb + distance * ls);
        r = q8_floor(base + rb + distance * rs);
      }
      left[row] = l; right[row] = r;
      continue;
    }
    if (horizontal) {
      if (!delta) { l = angle == 64 ? x : -32768; r = angle == 64 ? 32768 : x; }
    } else if (kind == 0) {
      l = q8_floor(x * 256 + distance * (delta < 0 ? sa : sb)); r = 32768;
    } else if (kind == 3) {
      l = -32768; r = q8_floor(x * 256 - distance * (delta < 0 ? sb : sa));
    } else if ((kind == 1 && delta <= 0) || (kind == 2 && delta >= 0)) {
      int ls, rs;
      if (kind == 1) {
        ls = a < 192 ? sa : -sa;
        rs = b < 192 ? sb : -sb;
      } else {
        ls = b < 128 ? sb : -sb;
        rs = a < 128 ? sa : -sa;
      }
      l = q8_floor(x * 256 + distance * ls);
      r = q8_floor(x * 256 + distance * rs);
    }
    left[row] = l; right[row] = r;
  }
  return true;
}

static bool xray_windows(const SmSourceFrame *f, SmWideWindow rows[224]) {
  if (!read16(f->ram, 0xa78) || read16(f->ram, 0xa7a) > 2 ||
      read16(f->ram, 0x9d2) != 5) return false;
  const uint8_t *table = rom_bytes(0x91, 0xc9d4, 258);
  if (!table) return false;
  uint16_t tangent[129];
  for (unsigned i = 0; i < 129; ++i) tangent[i] = (uint16_t)read16(table, 2 * i);
  int x = (int16_t)(uint16_t)(read16(f->ram, 0xaf6) - read16(f->ram, 0x911)) +
          (f->ram[0xa1e] == 4 ? -3 : 3);
  int y = (int16_t)(uint16_t)(read16(f->ram, 0xafa) - read16(f->ram, 0x915)) -
          (f->ram[0xa1f] == 5 ? 12 : 16);
  int32_t left[230], right[230];
  if (!SmRendererXrayBounds(tangent, x, y, read16(f->ram, 0xa82),
                            read16(f->ram, 0xa84), left, right)) return false;
  /* Match the generated native table before trusting its extrapolation.
   * Do not infer an angle from clipped/empty rows. */
  for (unsigned row = 0; row < 230; ++row) {
    int l = left[row], r = right[row];
    unsigned native = read16(f->ram, 0x9800 + row * 2);
    bool empty = l > r || l > 255 || r < 0;
    if (empty ? (native & 255) <= (native >> 8) :
        (native & 255) != (unsigned)(l < 0 ? 0 : l) ||
        (native >> 8) != (unsigned)(r > 255 ? 255 : r)) return false;
  }
  for (unsigned row = 0; row < 224; ++row) {
    SnesRenderRegisters raster;
    memcpy(&raster, f->lines[row].registers, PPU_SAVESTATE_REGS_SIZE);
    unsigned native = read16(f->ram, 0x9800 + (row + 1) * 2);
    if (raster.window2left != (native & 255) || raster.window2right != (native >> 8)) continue;
    rows[row] = (SmWideWindow){true, left[row + 1], right[row + 1]};
  }
  return true;
}

/* $AD:DE00..E395: the rainbow beam uses saturating Q8 walkers, with two
 * fixed HUD spans followed by the table at $7E:9D04. Keep unclipped edges
 * for margins, but require every referenced native word before trusting them. */
static bool mother_brain_windows(const SmSourceFrame *f, SmWideWindow rows[224]) {
  const uint8_t *ram = f->ram;
  if (!SmRoomIs(read16(ram, 0x79b), SM_ROLE_MOTHER_BRAIN)) return false;
  bool active = false;
  for (unsigned slot = 0; slot < 6; ++slot)
    if ((read16(ram, 0x18c0 + slot * 2) & 0xff00) == 0x8800 &&
        read16(ram, 0x18f0 + slot * 2) == 0xe7bc) active = true;
  const uint8_t *table = rom_bytes(0x91, 0xc9d4, 512);
  if (!active || !table) return false;
  unsigned a = read16(ram, 0x8034), b = read16(ram, 0x8036);
  unsigned kind = ((a & 0xc0) >> 4) | ((b & 0xc0) >> 6);
  int origin = read16(ram, 0x8038), apex = read16(ram, 0x803a);
  if (a > 255 || b > 255 || apex <= 32 || apex >= 232 ||
      (kind != 0 && kind != 1 && kind != 5 && kind != 6 &&
       kind != 10 && kind != 12 && kind != 15)) return false;
  int sa, sb;
  bool up = kind == 5 || kind == 6 || kind == 10;
  if (kind == 1) {
    sa = read16(table, b * 2); sb = read16(table, a * 2);
  } else if (up) {
    sa = (b & 128) ? -(int)read16(table, ((-b) & 255) * 2) : (int)read16(table, b * 2);
    sb = (a & 128) ? -(int)read16(table, ((-a) & 255) * 2) : (int)read16(table, a * 2);
  } else {
    sa = (a & 128) ? -(int)read16(table, ((-a) & 255) * 2) : (int)read16(table, a * 2);
    sb = (b & 128) ? -(int)read16(table, ((-b) & 255) * 2) : (int)read16(table, b * 2);
  }
  SmWideWindow verified[200];
  unsigned expected[200];
  for (unsigned i = 0; i < 200; ++i) {
    int y = (int)i + 32, l = 1, r = 0;
    unsigned native = 255;
    if (kind == 1 || (up ? y < apex : y >= apex)) {
      int distance = y < apex ? apex - y : y - apex + 1;
      int left_q8 = origin + distance * (kind == 1 && y >= apex ? sb : sa);
      int right_q8 = origin + distance * sb;
      l = q8_floor(left_q8);
      r = kind == 1 ? 32768 : q8_floor(right_q8);
      unsigned nl = left_q8 < 0 ? 0 : left_q8 > 65535 ? 255 : (unsigned)left_q8 >> 8;
      unsigned nr = right_q8 < 0 ? 0 : right_q8 > 65535 ? 255 : (unsigned)right_q8 >> 8;
      native = kind == 1 ? (left_q8 > 65535 ? 255 : nl | 0xff00) : nl | (nr << 8);
      if (kind != 1 && (kind == 15 ? native == 0 : native == 0xffff)) native = 255;
    }
    expected[i] = native;
    verified[i] = (SmWideWindow){true, l, r, true, false};
  }
  SmWideWindow projected[224] = {{0}};
  bool extended = false;
  /* The ROM's split streams skip table entries at their second pointer:
   * downward beams resume at $9DE6, rightward beams at $9DEC. Follow the
   * actual indirect HDMA program instead of assuming one table row per
   * screen row. Upward beams repeat their final empty word; unused stale
   * table rows must not reject that legitimate stream. */
  unsigned scanline = 0, program = 0x9c00;
  for (unsigned record = 0; record < 16 && scanline <= 224; ++record) {
    unsigned count = ram[program++];
    if (!count) break;
    unsigned pointer = read16(ram, program); program += 2;
    unsigned length = count & 127;
    if (!length) length = 128;
    for (unsigned n = 0; n < length && scanline <= 224; ++n, ++scanline) {
      unsigned address = pointer + (count & 128 ? 2 * n : 0);
      if (!scanline || address < 0x9d04 || address >= 0x9d04 + 400 || (address & 1)) continue;
      unsigned i = (address - 0x9d04) / 2, native = read16(ram, address);
      if (native != expected[i]) return false;
      unsigned row = scanline - 1;
      SnesRenderRegisters raster;
      memcpy(&raster, f->lines[row].registers, PPU_SAVESTATE_REGS_SIZE);
      if (raster.window1left != (native & 255) || raster.window1right != (native >> 8)) continue;
      projected[row] = verified[i]; extended = true;
    }
  }
  if (extended) memcpy(rows, projected, sizeof(projected));
  return extended;
}

static bool eye_beam_windows(const SmSourceFrame *f, SmWideWindow rows[224]) {
  /* $88:E987 builds the Morph Ball Eye cone with the same tangent walker
   * as X-ray, but uses enemy slot 1 and the eye HDMA object's half-width.
   * A clipped 0/255 edge is not a horizontal continuation of that cone. */
  if (!f->object_state_valid) return false;
  const uint8_t *ram = f->ram;
  /* HdmaObjectHandler precedes camera/enemy updates. The owner latch has
   * its input angle and position; current RAM has the updated HDMA width
   * and generated table. Using the new enemy angle would flicker in motion. */
  const uint8_t *owner = f->object_ram;
  const uint8_t *enemy = owner + 0xfb8;
  const uint8_t *definition = rom_bytes(0xa0, read16(enemy, 0), 26);
  const uint8_t *table = rom_bytes(0x91, 0xc9d4, 258);
  if (!definition || definition[12] != 0xa8 || read16(definition, 18) != 0x9058 ||
      (read16(enemy, 14) & 0x300) || read16(ram, 0xfb8) != read16(enemy, 0) ||
      !table) return false;
  unsigned half_width = 5;
  for (unsigned slot = 0; slot < 6; ++slot) {
    unsigned phase = read16(ram, 0x18f0 + slot * 2);
    if ((read16(ram, 0x18c0 + slot * 2) & 0xff00) == 0x8800 &&
        (phase == 0xe9e6 || phase == 0xea3c || phase == 0xeacb)) {
      half_width = read16(ram, 0x192c + slot * 2);
      break;
    }
  }
  if (half_width > 4) return false;
  uint16_t tangent[129];
  for (unsigned i = 0; i < 129; ++i) tangent[i] = (uint16_t)read16(table, i * 2);
  int x = (int)read16(enemy, 2) - (int)read16(owner, 0x911);
  int y = (int)read16(enemy, 6) - (int)read16(owner, 0x915);
  int32_t left[230], right[230];
  if (!SmRendererXrayBounds(tangent, x, y, read16(enemy, 54), half_width,
                            left, right)) return false;
  /* Require the guest's native table, including saturated one-pixel edge
   * runs from the offscreen walkers. Geometry only supplies extra columns;
   * native rows otherwise retain their captured hardware windows. */
  for (unsigned row = 0; row < 230; ++row) {
    unsigned native = read16(ram, 0x9100 + row * 2);
    int l = left[row], r = right[row];
    bool empty = l > r || l > 255 || r < 0;
    if (!empty) {
      if (native != (unsigned)(l < 0 ? 0 : l) + ((unsigned)(r > 255 ? 255 : r) << 8))
        return false;
    } else if ((native & 255) <= (native >> 8)) {
      if (!((native == 0xffff && l > 255) || (native == 0 && r < 0))) return false;
    }
  }
  bool extended = false;
  for (unsigned row = 0; row < 224; ++row) {
    SnesRenderRegisters raster;
    memcpy(&raster, f->lines[row].registers, PPU_SAVESTATE_REGS_SIZE);
    unsigned native = read16(ram, 0x9100 + (row + 1) * 2);
    if (raster.window1left != (native & 255) || raster.window1right != (native >> 8)) continue;
    /* An entirely offscreen cone can leave $0000/$FFFF in the hardware
     * table: a false one-pixel stripe at the old viewport edge. In a wider
     * view use the verified geometry at that edge too; native aspect keeps
     * the exact hardware result. */
    bool clamped = (native == 0xffff && left[row + 1] > 255) ||
                   (native == 0 && right[row + 1] < 0);
    rows[row] = (SmWideWindow){true, left[row + 1], right[row + 1], true, clamped};
    extended = true;
  }
  return extended;
}

/* NMI latches the indirect pointers before the game builds this frame's
 * row bytes. Use that same ordering, and verify both the generated table
 * and each raster register before extrapolating beyond native clipping. */
static void power_bomb_windows(const SmSourceFrame *f, SmWideWindow rows[224]) {
  memset(rows, 0, 224 * sizeof(*rows));
  if (!f->object_state_valid || !(read16(f->ram, 0x592) & 0x8000)) return;
  const uint8_t *old = f->object_ram;
  int center = (int)read16(f->ram, 0xce6) - 256;
  if (center < -256 || center > 511) return;
  /* At phase changes the profile may already name the following frame.
   * A single clipped edge can still be reconstructed from the opposite
   * edge of the displayed symmetric blast. Prefer validated HDMA below. */
  for (unsigned y=31;y<224;++y) {
    SnesRenderRegisters p;
    memcpy(&p,f->lines[y].registers,PPU_SAVESTATE_REGS_SIZE);
    int l=p.window2left,r=p.window2right;
    if (l>=r || (!(p.windowsel&0x888888))) continue;
    if (l==0 && r<255 && r>center && 2*center-r<0) l=2*center-r;
    else if (r==255 && l>0 && l<center && 2*center-l>255) r=2*center-l;
    else if (!l && r==255) { l=-SM_MAX_WIDTH; r=SM_MAX_WIDTH; }
    else continue;
    rows[y]=(SmWideWindow){.valid=true,.left=l,.right=r,.light=true,.blast=true};
  }
  for (unsigned slot = 0; slot < 5; ++slot) {
    unsigned phase = read16(f->ram, 0x18f0 + slot * 2);
    int16_t widths[192];
    if (phase == 0x90df || phase == 0x8de9) {
      const uint8_t *profile = rom_bytes(0x88, 0xa206, 160);
      if (!SmRendererPowerBombWidths(profile,
          read16(old, phase == 0x90df ? 0xcec : 0xcea) >> 8, widths)) continue;
    } else if (phase == 0x91a8 || phase == 0x8eb2 || phase == 0x8b98) {
      unsigned address = read16(old, 0xcf2);
      if (phase == 0x8b98) address -= 192;
      if (address < 0x9246 || address > 0xa146 || (address - 0x9246) % 192) continue;
      const uint8_t *profile = rom_bytes(0x88, address, 192);
      if (!profile) continue;
      bool ended = false;
      for (unsigned i = 0; i < 192; ++i) {
        ended |= profile[i] == 0;
        widths[i] = ended ? -1 : profile[i];
      }
    } else continue;
    /* A profile change can overwrite only part of the HDMA table.
     * Validate individual scanlines against both buffers: one stale
     * row must not discard a good margin on the rest of the blast. */
    bool valid[192];
    for (unsigned i = 0; i < 192; ++i) {
      int left = center - widths[i], right = center + widths[i];
      bool empty = widths[i] < 0 || right < 0 || left > 255;
      unsigned actual_left = f->ram[0xc406 + i], actual_right = f->ram[0xc506 + i];
      valid[i]=empty ? actual_left>actual_right :
          actual_left==(unsigned)(left<0 ? 0 : left) &&
          actual_right==(unsigned)(right>255 ? 255 : right);
    }
    unsigned pointer = read16(old, 0x18d8 + slot * 2);
    if (pointer < 0x9800 || pointer > 0xa100 || (pointer - 0x9800) % 3 ||
        read16(old, 0x18da + slot * 2) != pointer + 0x901) continue;
    for (unsigned y = 0; y < 224; ++y) {
      unsigned address = pointer + 3 * (y + 1);
      if (address > 0xa0fd) continue;
      const uint8_t *left = rom_bytes(0x89, address, 3);
      const uint8_t *right = rom_bytes(0x89, address + 0x901, 3);
      if (!left || !right || left[0] != 0x81 || right[0] != 0x81) continue;
      unsigned target = read16(left, 1), target_right = read16(right, 1);
      int width;
      if (target == 0xc606 && target_right == 0xc607) width = -1;
      else if (target >= 0xc406 && target < 0xc4c6 && target_right == target + 256 &&
               valid[target - 0xc406])
        width = widths[target - 0xc406];
      else continue;
      SnesRenderRegisters raster;
      memcpy(&raster, f->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      if (raster.window2left != f->ram[target] || raster.window2right != f->ram[target_right]) continue;
      rows[y] = (SmWideWindow){true, width < 0 ? 1 : center - width,
                                    width < 0 ? 0 : center + width, .light=width >= 0, .blast=width >= 0};
    }
    return;
  }
}

static int suit_window_edge(int edge, int center, int extra) {
  int distance = edge - center;
  int span = distance < 0 ? center : 255 - center;
  int extension = (abs(distance) * extra + span - 1) / span;
  return edge + (distance < 0 ? -extension : extension);
}

static bool suit_windows(const SmSourceFrame *f, SmWideWindow rows[224], int extra) {
  /* Varia and Gravity use the same native window animation around $7878.
   * Project its captured edges across the viewport, keeping the beam's
   * origin over Samus. Scaling only the margins leaves a seam at x=0/255. */
  if (!extra || !(read16(f->ram, 0x18b0) & 0x8000) ||
      read16(f->ram, 0xdec) > 6) return false;
  bool active = false;
  for (unsigned slot = 0; slot < 6; ++slot) {
    unsigned callback = read16(f->ram, 0x18f0 + slot * 2);
    active |= read16(f->ram, 0x18b4 + slot * 2) != 0 &&
        (read16(f->ram, 0x18fc + slot * 2) & 255) == 0x88 &&
        (callback == 0xe026 || callback == 0xe05c);
  }
  const uint8_t *origin = rom_bytes(0x88, 0xe0d5, 2);
  if (!active || !origin || origin[0] != origin[1] ||
      !origin[0] || origin[0] == 255) return false;
  for (unsigned y = 0; y < 224; ++y) {
    SnesRenderRegisters raster;
    memcpy(&raster, f->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
    int left = raster.window1left, right = raster.window1right;
    if (left <= right) {
      left = suit_window_edge(left, origin[0], extra);
      right = suit_window_edge(right, origin[0], extra);
    }
    rows[y] = (SmWideWindow){true, left, right, true, true, true};
  }
  return true;
}

static bool in_window(const SnesRenderRegisters *p, int layer, int x, int extra, const SmWideWindow *wide) {
  unsigned flags = (p->windowsel >> (layer * 4)) & 15;
  bool enabled1 = (flags & 2) != 0, enabled2 = (flags & 8) != 0;
  int l1 = p->window1left == 0 ? -extra : p->window1left;
  int r1 = p->window1right == 255 ? 255 + extra : p->window1right;
  int l2 = p->window2left == 0 ? -extra : p->window2left;
  int r2 = p->window2right == 255 ? 255 + extra : p->window2right;
  if (wide->valid && (x < 0 || x >= 256 || (extra && wide->project_center))) {
    if (wide->first) { l1 = wide->left; r1 = wide->right; }
    else { l2 = wide->left; r2 = wide->right; }
  }
  bool a = (x >= l1 && x <= r1) != ((flags & 1) != 0);
  bool b = (x >= l2 && x <= r2) != ((flags & 4) != 0);
  if (!enabled1) return enabled2 && b;
  if (!enabled2) return a;
  switch ((p->wbgobjlog >> (layer * 2)) & 3) {
  case 0: return a || b;
  case 1: return a && b;
  case 2: return a != b;
  default: return a == b;
  }
}

static bool player_projectile_visible(const uint8_t *ram, unsigned slot) {
  unsigned offset = slot * 2, type = read16(ram, 0xc18 + offset);
  if (!read16(ram, 0xc40 + offset)) return false;
  unsigned category = type & 0xf00;
  if (category >= 0x300)
    return category != 0x300 || read16(ram, 0xc7c + offset) != 0;
  if (slot >= 5) return false;
  unsigned nmi = read16(ram, 0x5b6);
  if (type & 0xf10) return true;
  if (type & 12) return ((slot & 1) != 0) == ((nmi & 2) != 0);
  return ((slot & 1) != 0) != ((nmi & 1) != 0);
}
typedef struct SmProjectilePose {
  unsigned bank, map, palette, base, identity;
  int x, y, world_x, world_y;
} SmProjectilePose;
static void project_player_position(const uint8_t *ram, unsigned type,
                                    int world_x, int world_y, int *x, int *y) {
  unsigned category = type & 0xf00;
  if ((read16(ram, 0x93f) & 0x8000) && category != 0x300 && category != 0x500)
    SmMode7ObjectPosition((uint16_t)read16(ram, 0x78), (uint16_t)read16(ram, 0x7a),
        (uint16_t)read16(ram, 0x7c), (uint16_t)read16(ram, 0x80),
        (uint16_t)read16(ram, 0x82), (uint16_t)world_x, (uint16_t)world_y,
        (uint16_t)read16(ram, 0x911), (uint16_t)read16(ram, 0x915), x, y);
}
static bool projectile_pose(const SmSourceFrame *f, bool enemy, unsigned slot,
                            SmProjectilePose *pose) {
  const uint8_t *ram = f->object_ram;
  unsigned offset = slot * 2;
  if (enemy) {
    pose->identity = read16(ram, 0x1997 + offset);
    if (!pose->identity || read16(ram, 0x1840)) return false;
    unsigned gfx = read16(ram, 0x19bb + offset);
    pose->bank = 0x8d; pose->map = read16(ram, 0x1b6b + offset);
    pose->palette = gfx & 0xff00; pose->base = gfx & 255;
    pose->world_x = (int16_t)read16(ram, 0x1a4b + offset);
    pose->world_y = (int16_t)read16(ram, 0x1a93 + offset);
  } else {
    if (!player_projectile_visible(ram, slot)) return false;
    pose->identity = read16(ram, 0xc18 + offset);
    pose->bank = 0x93; pose->map = read16(ram, 0xcb8 + offset);
    pose->palette = pose->base = 0;
    pose->world_x = (int16_t)read16(ram, 0xb64 + offset);
    pose->world_y = (int16_t)read16(ram, 0xb78 + offset);
  }
  pose->x = pose->world_x - (int16_t)read16(ram, 0x911);
  pose->y = pose->world_y - (int16_t)read16(ram, 0x915);
  if (!enemy)
    project_player_position(ram, pose->identity, pose->world_x, pose->world_y, &pose->x, &pose->y);
  return pose->map >= 0x8000;
}
static bool sprite_object_state(const uint8_t *ram, unsigned slot, SmProjectilePose *pose) {
  unsigned offset = slot * 2;
  pose->identity = read16(ram, 0xef78 + offset);
  const uint8_t *data = rom_bytes(0xb4, pose->identity, 4);
  if (!data) return false;
  pose->bank = 0xb4; pose->map = read16(data, 2);
  unsigned gfx = read16(ram, 0xf078 + offset);
  pose->palette = gfx & 0xe00; pose->base = gfx & 0x1ff;
  pose->world_x = (int16_t)read16(ram, 0xf0f8 + offset);
  pose->world_y = (int16_t)read16(ram, 0xf1f8 + offset);
  return pose->map >= 0x8000;
}
static bool sprite_object_pose(const SmSourceFrame *f, unsigned slot, SmProjectilePose *pose) {
  const uint8_t *ram = f->object_ram;
  if (!sprite_object_state(ram, slot, pose)) return false;
  pose->x = pose->world_x - (int16_t)read16(ram, 0x911);
  pose->y = pose->world_y - (int16_t)read16(ram, 0x915);
  return pose->y >= 0 && pose->y < 272;
}
static bool sprite_object_continuous(const uint8_t *before_ram, unsigned slot,
                                     const SmProjectilePose *now, const SmProjectilePose *before) {
  bool continuous = now->identity == before->identity ||
      (now->identity == before->identity + 4 && read16(before_ram, 0xeff8 + slot * 2) == 1);
  return continuous && now->palette == before->palette && now->base == before->base &&
      abs(now->world_x - before->world_x) <= 32 && abs(now->world_y - before->world_y) <= 32;
}
static bool sprite_object_motion(const SmSourceFrame *f, const SmSourceFrame *old,
                                 unsigned slot, SmProjectilePose *now, SmProjectilePose *before) {
  if (!old || !f->object_state_valid || !old->object_state_valid ||
      !sprite_object_pose(f, slot, now) || !sprite_object_pose(old, slot, before)) return false;
  /* There is no separate owner ID. Admit unchanged instructions and the
   * ordinary four-byte animation advance at timer expiry, not arbitrary
   * jumps/reused instruction lists. Never execute an instruction or timer. */
  return sprite_object_continuous(old->object_ram, slot, now, before) &&
      abs(now->x - before->x) <= 32 && abs(now->y - before->y) <= 32;
}
static int moving_effect_slot(const SmSourceFrame *f, const SmSourceFrame *old) {
  for (unsigned slot = 0; slot < 32; ++slot) {
    SmProjectilePose now, before;
    if (!sprite_object_motion(f, old, slot, &now, &before) ||
        (now.x == before.x && now.y == before.y) || now.y < 32 || now.y >= 216) continue;
    const SmRasterLine *line = &f->lines[now.y];
    SnesRenderRegisters p;
    memcpy(&p, line->registers, PPU_SAVESTATE_REGS_SIZE);
    if ((p.inidisp & 0x8f) != 15 || !(p.screenEnabled[0] & 16)) continue;
    for (unsigned obj = 0; obj < 128; ++obj) {
      unsigned high = (line->high_oam[obj / 4] >> ((obj & 3) * 2)) & 3;
      int actual_x;
      if (map_piece(now.bank, now.map, now.x, now.y, now.palette, now.base,
                    line->oam[obj * 2], line->oam[obj * 2 + 1], high, &actual_x))
        return (int)slot;
    }
  }
  return -1;
}
static bool grapple_flare_pose(const SmSourceFrame *f, SmProjectilePose *pose) {
  const uint8_t *ram = f->object_ram;
  unsigned frame = read16(ram, 0xcd6), function = read16(ram, 0xd32);
  if (!f->object_state_valid || read16(ram, 0xa5c) != 0xeb86 ||
      !read16(ram, 0xcd0) || function >= 0xc856 || frame > 63) return false;
  const uint8_t *base = rom_bytes(0x93, ram[0xa1e] == 4 ? 0xa22b : 0xa225, 2);
  if (!base) return false;
  unsigned index = read16(base, 0) + frame;
  if (index > 0x7fff) return false;
  const uint8_t *map = rom_bytes(0x93, 0xa1a1 + 2 * index, 2);
  if (!map) return false;
  *pose = (SmProjectilePose){0};
  pose->bank = 0x93; pose->map = read16(map, 0);
  pose->identity = function | ((unsigned)ram[0xa1e] << 16);
  pose->world_x = (int16_t)read16(ram, 0xd1a); pose->world_y = (int16_t)read16(ram, 0xd1c);
  pose->x = pose->world_x - (int16_t)read16(ram, 0x911);
  pose->y = pose->world_y - (int16_t)read16(ram, 0x915);
  return pose->map >= 0x8000 && pose->y >= 0 && pose->y < 256;
}
#include "sm_scene.inc"

/* The sprite raster and its sight must use the same doorway camera,
 * including the decay after a room changes ownership. */
static void room_camera_offset(const SmRoomScene *rooms, const SmRoomScene *old,
                               double alpha, int *x, int *y) {
  *x = rooms && rooms->seamless ? rooms->camera_dx : 0;
  *y = rooms && rooms->seamless ? rooms->camera_dy : 0;
  if (old && rooms && old->root == rooms->root && alpha < 1) {
    *x = lerp_pixel(old->camera_dx, *x, alpha);
    *y = lerp_pixel(old->camera_dy, *y, alpha);
  }
}

static void player_from_ram(const uint8_t *ram, SmPlayerView *player) {
  int x = (int16_t)(uint16_t)(read16(ram, 0xaf6) - read16(ram, 0x911));
  int y = (int16_t)(uint16_t)(read16(ram, 0xafa) - read16(ram, 0x915));
  project_player_position(ram, 0, read16(ram, 0xaf6), read16(ram, 0xafa), &x, &y);
  *player = (SmPlayerView){ram, read16(ram, 0xa1c), ram[0xa1f], x, y,
                         (int16_t)read16(ram, 0x911), (int16_t)read16(ram, 0x915)};
}
bool SmRendererGetNativePlayer(const Ppu *ppu, SmPlayerView *player) {
  const uint8_t *ram = ppu ? find_object_publication(ppu) : NULL;
  if (!ram || !player || read16(ram, 0x998) != 8) return false;
  player_from_ram(ram, player);
  return true;
}
bool SmRendererGetPlayer(double alpha, SmPlayerView *player) {
  const SmSourceFrame *f = &frames[current], *previous = &frames[current ^ 1];
  if (!player || !f->valid || !f->object_state_valid || read16(f->ram, 0x998) != 8) return false;
  if (!isfinite(alpha)) alpha = 1;
  if (alpha < 0) alpha = 0;
  if (alpha > 1) alpha = 1;
  if (!continuous_frames(previous, f)) previous = NULL;
  const uint8_t *ram = f->object_ram;
  player_from_ram(ram, player);
  int dx, dy;
  if (alpha < 1 && scene_motion(f, previous, SM_SCENE_SAMUS, &dx, &dy)) {
    player->x = lerp_pixel(player->x + dx, player->x, alpha);
    player->y = lerp_pixel(player->y + dy, player->y, alpha);
    player->camera_x = lerp_pixel((int16_t)read16(previous->object_ram, 0x911), player->camera_x, alpha);
    player->camera_y = lerp_pixel((int16_t)read16(previous->object_ram, 0x915), player->camera_y, alpha);
  }
  const SmRoomScene *rooms = f->rooms && (f->rooms->native ||
      f->rooms->root == read16(f->ram, 0x79b)) ? f->rooms : NULL;
  room_camera_offset(rooms, previous ? previous->rooms : NULL, alpha, &dx, &dy);
  player->x -= dx;
  player->y -= dy;
  player->camera_x += dx;
  player->camera_y += dy;
  return true;
}

typedef struct SmObjectClip { const SmRoomScene *rooms;unsigned room;int camera_x,camera_y; } SmObjectClip;
/* A neighboring allocation can overlap multiple screens of another
 * route (notably the Wrecked Ship). A live block in the current room,
 * including air, takes precedence over the other route's wall. */
static SmRoomRock room_rock[SM_ROOM_RESIDENTS+1];   /* of the drawn scene; the current room's last */
static SmRoomCover neighbor_cover(const SmRoomScene *rooms,unsigned index,int x,int y) {
  const SmRoomImage *image=&rooms->rooms[index];const SmRoomPlacement *p=&image->placement;
  if (x<p->left || y<p->top || x>=p->right || y>=p->bottom) return SM_COVER_NONE;
  return SmRoomCoverAt(image->ram,&room_rock[index],x-p->x,y-p->y);
}
static bool neighbor_shown(const SmRoomScene *rooms,int x,int y,SmRoomCover cover) {
  return SmRoomYields(rooms->native ? rooms->native_root.ram : frames[current].ram,
      &room_rock[SM_ROOM_RESIDENTS],x,y,cover);
}
static bool object_room_pixel(const SmRoomScene *rooms,unsigned index,int x,int y) {
  if (index) return neighbor_shown(rooms,x,y,neighbor_cover(rooms,index-1,x,y)); /* same authored footprint as scenery */
  if (x<0 || y<0 || x>=(int)rooms->root_width || y>=(int)rooms->root_height) return false;
  for (unsigned i=1; i<=rooms->count; ++i) if (object_room_pixel(rooms,i,x,y)) return false;
  return true;
}
static bool object_pixel(const SmObjectClip *clip,int x,int y) {
  if (!clip || !clip->rooms || !clip->rooms->ownership) return true;
  const SmRoomScene *rooms=clip->rooms;unsigned source=0;
  if (!clip->room) return false;
  if (clip->room!=rooms->root) {
    for (source=1; source<=rooms->count; ++source) if (rooms->rooms[source-1].placement.room==clip->room) break;
    if (source>rooms->count) return false;
  }
  x+=clip->camera_x;y+=clip->camera_y;
  if (object_room_pixel(rooms,source,x,y)) return true;
  uint32_t open=source ? rooms->rooms[source-1].open_rooms : rooms->open_rooms;
  if (!open) return false;
  int ox=source ? rooms->rooms[source-1].placement.x : 0,oy=source ? rooms->rooms[source-1].placement.y : 0;
  unsigned n=0;const SmWorldDoor *doors=SmRoomPreviewDoors((uint16_t)clip->room,&n);
  for (unsigned i=0; i<n; ++i) {
    const SmWorldDoor *d=&doors[i];unsigned dir=d->direction&3;
    int plane=dir<2 ? ox+(d->block_x+(dir==0))*16 : oy+(d->block_y+(dir==2))*16;
    int point=dir<2 ? x : y,along=dir<2 ? y : x,start=dir<2 ? oy+d->block_y*16 : ox+d->block_x*16;
    if (along<start || along>=start+64 || ((dir==0 || dir==2) ? point<plane : point>=plane)) continue;
    for (unsigned target=0; target<=rooms->count; ++target)
      if ((open&(1u<<target)) && d->destination==(target ? rooms->rooms[target-1].placement.room : rooms->root) &&
          object_room_pixel(rooms,target,x,y)) return true;
  }
  return false;
}
static bool landing_ship(const SmSourceFrame *f,unsigned slot) {
  const uint8_t *r=f->object_ram;
  if (slot>=3 || read16(r,0xf78)!=0xd07f || !SmRoomIs(read16(r,0x79b),SM_ROLE_LANDING_SHIP)) return false;
  unsigned phase=read16(r,0xfb2);
  return (phase==0xa80c || phase==0xa8d0) && (!slot || read16(r,0xf78+64*slot)==0xd0bf);
}
static SmObjectClip active_object_clip(const SmSourceFrame *f,unsigned slot) {
  /* The scripted descent starts above the room. All three parts travel
   * with the camera, independently of the walkable room boundary. */
  if (landing_ship(f,slot)) return (SmObjectClip){0};
  return (SmObjectClip){f->rooms,f->rooms && slot<60 ? f->rooms->object_rooms[slot] : 0,
      (int16_t)read16(f->object_ram,0x911),(int16_t)read16(f->object_ram,0x915)};
}
/* The Ceres timer is one OAM group: five frame tiles, then six pairs
 * of digit halves. Use the emitted group as its own anchor. The native
 * timer can still be moving, and the camera can be between rooms. */
static bool ceres_timer(const SmRasterLine *line) {
  for (unsigned i=0;i<5;++i)
    if (line->oam[2*i+1]!=0x3bf8-i) return false;
  for (unsigned i=5;i<17;i+=2) {
    unsigned top=line->oam[2*i+3];
    if (top<0x3be0 || top>0x3be9 || line->oam[2*i+1]!=top+10) return false;
  }
  return true;
}
static void sprites(const SnesRenderRegisters *p, const SmRasterLine *line, int y,
                    SmViewport viewport, uint16_t *pixels,
                    const SmSourceFrame *f, const SmSourceFrame *previous, double alpha,
                    bool reuse_center, bool skip_timer) {
  static const int sizes[8][2] = {{8,16},{8,32},{8,64},{16,32},
                                  {16,64},{32,64},{16,32},{16,32}};
  memset(pixels, 0, (size_t)viewport.width * sizeof(*pixels));
  bool interpolate_objects = previous && f->object_state_valid && previous->object_state_valid && alpha < 1;
  for (int slot = 127; slot >= 0; --slot) {
    unsigned owner=line->scene ? line->scene[slot].owner : 0;
    SmObjectClip clip=active_object_clip(f,owner>=SM_SCENE_ENEMIES && owner<SM_SCENE_EFFECTS ? owner-SM_SCENE_ENEMIES : 60);
    if (owner<SM_SCENE_ENEMIES || owner>=SM_SCENE_EFFECTS) clip.rooms=NULL;
    unsigned position = line->oam[slot * 2], attr = line->oam[slot * 2 + 1];
    unsigned high = line->high_oam[slot / 4] >> ((slot % 4) * 2);
    int size = sizes[p->obsel >> 5][(high >> 1) & 1];
    int sprite_y = position >> 8;
    bool riding=owner==SM_SCENE_SAMUS && elevator_ride(f);
    if (riding) {
      /* Recover the signed offset of this verified body piece *before*
       * interpolation. Only hardware OAM wraps every 256 rows. */
      int center=(int16_t)read16(f->object_ram,0xafa)-(int16_t)read16(f->object_ram,0x915);
      sprite_y=center+(int8_t)(sprite_y-center);
    }
    int x = (position & 255) | ((high & 1) << 8);
    if (x >= 256) x -= 512;
    /* Offscreen OAM is ambiguous until a live ROM-map owner supplies its
     * signed screen position. Only verified motion may recover such entries
     * into the native area; unrecognized hidden reservations stay hidden. */
    bool native_footprint = x + size > 0 && x < 256;
    bool recovered = false;
    if (skip_timer && slot<17) continue;
    if (interpolate_objects && grapple_motion[slot].valid &&
        grapple_motion[slot].position == position && grapple_motion[slot].attr == attr &&
        grapple_motion[slot].high == (high & 3)) {
      x = lerp_pixel(x + grapple_motion[slot].dx, x, alpha);
      sprite_y = lerp_pixel(sprite_y + grapple_motion[slot].dy, sprite_y, alpha);
      ++render_stats.matched_object_samples;
    } else if (interpolate_objects && line->scene) {
      const SmScenePiece *piece = &line->scene[slot];
      int dx, dy;
      if (scene_motion(f, previous, piece->owner, &dx, &dy)) {
        x = lerp_pixel(piece->x + dx, piece->x, alpha);
        sprite_y = lerp_pixel(sprite_y + dy, sprite_y, alpha);
        recovered = true;
        if (dx || dy) {
          ++render_stats.matched_object_samples;
          if (piece->owner == SM_SCENE_SAMUS) ++render_stats.matched_samus_samples;
          if (piece->owner >= SM_SCENE_EFFECTS && piece->owner < SM_SCENE_FLARE)
            ++render_stats.matched_effect_samples;
        }
      }
    }
    if (!native_footprint && !recovered) continue;
    /* OBJ evaluation is one hardware line behind BG sampling. */
    int row = y - sprite_y;
    if (!riding) row &= 255;
    if (row < 0 || row >= size) continue;
    x += viewport.extra;
    if (attr & 0x8000) row = size - 1 - row;
    unsigned base = (p->obsel & 7) * 8192;
    if (attr & 256) base += (((p->obsel >> 3) & 3) + 1) * 4096;
    unsigned palette = 128 + ((attr >> 9) & 7) * 16;
    unsigned priority = ((attr >> 12) & 3) * 4 + 2;
    unsigned layer = attr & 0x800 ? 4 : 6;
    for (int col = 0; col < size; ++col) {
      int dest = x + col;
      if (dest < 0 || dest >= viewport.width) continue;
      if (!object_pixel(&clip,dest-viewport.extra,y)) continue;
      if (reuse_center && dest >= viewport.extra && dest < viewport.extra + 256) continue;
      int cx = attr & 0x4000 ? size - 1 - col : col;
      unsigned tile = (((((attr & 255) >> 4) + row / 8) & 15) << 4) |
                      (((attr & 15) + cx / 8) & 15);
      unsigned pixel = tile_pixel(line->vram, base + tile * 16, cx & 7, row & 7, 4);
      if (pixel) {
        pixels[dest] = (priority << 12) | (layer << 8) | palette | pixel;
        if (!native_footprint && recovered && dest >= viewport.extra && dest < viewport.extra + 256)
          ++render_stats.recovered_edge_pixels;
      }
    }
  }
}
static bool window_condition(unsigned mode, bool inside) {
  return mode == 3 || (mode == 1 && !inside) || (mode == 2 && inside);
}

/* $A0:944A and $81:8AB8, interpreted only as rendering data. Do not call the
 * guest routines: WriteEnemyOams decrements shake timers and extended tilemap
 * handlers write guest RAM. Invisible/deleted enemies remain invisible. */
static void enemy_map_tile_range_pixels(const SmRasterLine *line, const SnesRenderRegisters *p,
                      unsigned bank, unsigned map, int origin_x, int origin_y,
                      unsigned palette, unsigned base_tile, int y,
                      SmViewport viewport, uint16_t *pixels, bool include_center,const SmObjectClip *clip,
                      unsigned first_tile,unsigned last_tile) {
  const uint8_t *data = rom_bytes(bank, map, 2);
  if (!data) return;
  unsigned count = read16(data, 0);
  if (!count || count > 128) return;
  data = rom_bytes(bank, map + 2, count * 5);
  if (!data) return;
  static const int sizes[8][2] = {{8,16},{8,32},{8,64},{16,32},
                                  {16,64},{32,64},{16,32},{16,32}};
  for (unsigned i = count; i-- > 0;) {
    const uint8_t *entry = data + i * 5;
    unsigned tile_number=read16(entry,3)&511;
    if (tile_number<first_tile || tile_number>last_tile) continue;
    unsigned offset = read16(entry, 0);
    int dx = (int)(offset & 0x1ff);
    if (dx & 0x100) dx -= 512;
    int x = origin_x + dx;
    int sprite_y = origin_y + (int8_t)entry[2];
    int size = sizes[p->obsel >> 5][offset >> 15];
    int row = y - sprite_y;
    if (row < 0 || row >= size) continue;
    unsigned attr = (uint16_t)(palette | (base_tile + read16(entry, 3)));
    if (attr & 0x8000) row = size - 1 - row;
    unsigned base = (p->obsel & 7) * 8192;
    if (attr & 256) base += (((p->obsel >> 3) & 3) + 1) * 4096;
    for (int col = 0; col < size; ++col) {
      int native_x = x + col, dest = native_x + viewport.extra;
      if (!object_pixel(clip,native_x,y)) continue;
      if ((!include_center && native_x >= 0 && native_x < 256) || dest < 0 || dest >= viewport.width)
        continue;
      int cx = attr & 0x4000 ? size - 1 - col : col;
      unsigned tile = (((((attr & 255) >> 4) + row / 8) & 15) << 4) |
                      (((attr & 15) + cx / 8) & 15);
      unsigned pixel = tile_pixel(line->vram, base + tile * 16, cx & 7, row & 7, 4);
      if (pixel)
        pixels[dest] = ((((attr >> 12) & 3) * 4 + 2) << 12) |
                       ((attr & 0x800 ? 4 : 6) << 8) |
                       128 | (((attr >> 9) & 7) * 16) | pixel;
    }
  }
}
static void enemy_map_pixels(const SmRasterLine *line, const SnesRenderRegisters *p,
                      unsigned bank, unsigned map, int origin_x, int origin_y,
                      unsigned palette, unsigned base_tile, int y,
                      SmViewport viewport, uint16_t *pixels, bool include_center,const SmObjectClip *clip) {
  enemy_map_tile_range_pixels(line,p,bank,map,origin_x,origin_y,palette,base_tile,y,
      viewport,pixels,include_center,clip,0,511);
}
static void enemy_map(const SmRasterLine *line, const SnesRenderRegisters *p,
                      unsigned bank, unsigned map, int origin_x, int origin_y,
                      unsigned palette, unsigned base_tile, int y,
                      SmViewport viewport, uint16_t *pixels,const SmObjectClip *clip) {
  bool include_center=clip && clip->rooms && clip->rooms->ownership && clip->room!=clip->rooms->root;
  enemy_map_pixels(line,p,bank,map,origin_x,origin_y,palette,base_tile,y,viewport,pixels,include_center,clip);
}
#include "sm_cinematic_scenery.inc"

/* The tank head uses $A9:9357's private draw hook, even though the ordinary
 * enemy has its invisible bit set. Its animation script is separate from
 * Enemy.spritemap. Recover that authored map only in the extra columns. */
static void mother_brain_tank_head(const SmSourceFrame *f,const SmRasterLine *line,
    const SnesRenderRegisters *p,int y,SmViewport viewport,uint16_t *pixels,
    const SmSourceFrame *previous,double alpha) {
  const uint8_t *ram=f->object_ram;
  if (!f->object_state_valid || !viewport.extra || read16(ram,0xf78)!=0xec7f ||
      read16(ram,0xfb8)!=0xec3f || ram[0xfa6]!=0xa9 || read16(ram,0xfa8)!=0x87e1) return;
  unsigned script=read16(ram,0x8002);
  const uint8_t *entry=script>=0x8000 ? rom_bytes(0xa9,script,4) : NULL;
  if (!entry || (read16(entry,0)&0x8000)) return;
  unsigned map=read16(entry,2),flash=read16(ram,0xfdc),shake=read16(ram,0x7840);
  if (shake) ++shake;
  else shake=flash ? flash : read16(ram,0xfe2);
  const uint8_t *dx=rom_bytes(0xa9,0x93bb+(shake&6),2);
  const uint8_t *dy=rom_bytes(0xa9,0x93c3+(shake&6),2);
  if (!dx || !dy) return;
  int camera_x=(int16_t)read16(ram,0x911),camera_y=(int16_t)read16(ram,0x915);
  if (previous && alpha<1 && previous->object_state_valid &&
      read16(previous->object_ram,0xfa8)==0x87e1) {
    int old_x=(int16_t)read16(previous->object_ram,0x911);
    int old_y=(int16_t)read16(previous->object_ram,0x915);
    if (abs(old_x-camera_x)<=32 && abs(old_y-camera_y)<=32) {
      camera_x=lerp_pixel(old_x,camera_x,alpha);camera_y=lerp_pixel(old_y,camera_y,alpha);
    }
  }
  enemy_map(line,p,0xa9,map,(int16_t)read16(ram,0xfba)+(int16_t)read16(dx,0)-camera_x,
      (int16_t)read16(ram,0xfbe)+(int16_t)read16(dy,0)-camera_y,
      flash&1 ? 0 : read16(ram,0x781a),0,y,viewport,pixels,NULL);
}

static void enemies(const SmSourceFrame *f, const SmRasterLine *line,
                    const SnesRenderRegisters *p, int y, SmViewport viewport, uint16_t *pixels,
                    unsigned phase, const SmSourceFrame *previous, double alpha) {
  if ((!viewport.extra && !(f->rooms && f->rooms->ownership)) || !renderer_rom) return;
  for (int slot = 31; slot >= 0; --slot) {
    SmObjectClip clip=active_object_clip(f,(unsigned)slot);
    const uint8_t *e = f->object_ram + 0xf78 + slot * 64;
    unsigned id = read16(e, 0), properties = read16(e, 14);
    if (!id || id == 0xdaff || (properties & 0x300)) continue;
    if (read16(e, 34) != phase) continue;
    unsigned map = read16(e, 22), bank = e[46];
    int x = (int16_t)read16(e, 2) - (int)read16(f->object_ram, 0x911) +
            (int16_t)read16(f->object_ram, 0x7010 + slot * 64);
    int sy = (int16_t)read16(e, 6) - (int)read16(f->object_ram, 0x915) +
             (int16_t)read16(f->object_ram, 0x7012 + slot * 64);
    unsigned palette = read16(e, 30), frozen = read16(e, 38);
    if (read16(e, 36) && (read16(f->object_ram, 0xe44) & 2)) palette = 0;
    else if (frozen && (frozen >= 0x5a || (frozen & 2))) palette = 3072;
    if (read16(e, 42)) x += read16(e, 44) & 2 ? -1 : 1;
    int dx, dy;
    if (alpha < 1 && scene_motion(f, previous, SM_SCENE_ENEMIES + (unsigned)slot, &dx, &dy)) {
      x = lerp_pixel(x + dx, x, alpha);
      sy = lerp_pixel(sy + dy, sy, alpha);
    }
    unsigned base_tile = read16(e, 32);
    if (read16(e, 16) & 4) {
      const uint8_t *ext = rom_bytes(bank, map, 2);
      if (!ext) continue;
      unsigned n = ext[0];
      if (!n || n > 64) continue;
      ext = rom_bytes(bank, map + 2, n * 8);
      if (!ext) continue;
      for (unsigned i = n; i-- > 0;) {
        const uint8_t *child = ext + i * 8;
        enemy_map(line, p, bank, read16(child, 4),
                  x + (int16_t)read16(child, 0), sy + (int16_t)read16(child, 2),
                  palette, base_tile, y, viewport, pixels,&clip);
      }
    } else {
      if (f->rooms && f->rooms->ownership && landing_ship(f,(unsigned)slot))
        enemy_map_pixels(line,p,bank,map,x,sy,palette,base_tile,y,viewport,pixels,true,NULL);
      else
        enemy_map(line,p,bank,map,x,sy,palette,base_tile,y,viewport,pixels,&clip);
    }
  }
}

static void enemy_projectiles(const SmSourceFrame *f, const SmRasterLine *line,
                              const SnesRenderRegisters *p, int y, SmViewport viewport,
                              uint16_t *pixels, bool low_priority,
                              const SmSourceFrame *previous, double alpha) {
  int shake_x = 0, shake_y = 0;
  unsigned earthquake = read16(f->object_ram, 0x183e), timer = read16(f->object_ram, 0x1840);
  if (timer && !read16(f->object_ram, 0xa78) && earthquake < 36) {
    const uint8_t *offset = rom_bytes(0x86, 0x846b + 4 * earthquake, 4);
    if (offset) {
      int sign = timer & 2 ? -1 : 1;
      shake_x = sign * (int16_t)read16(offset, 0);
      shake_y = sign * (int16_t)read16(offset, 2);
    }
  }
  /* $86:8390 / $86:83B2 emit slots in descending order. This compositor
   * overwrites pixels, so reverse that order to retain native OBJ ownership. */
  for (unsigned slot = 0; slot < 18; ++slot) {
    SmObjectClip clip=active_object_clip(f,32+slot);
    unsigned offset = slot * 2;
    if (!read16(f->object_ram, 0x1997 + offset) ||
        ((read16(f->object_ram, 0x1bd7 + offset) & 0x1000) != 0) != low_priority)
      continue;
    int x = (int16_t)read16(f->object_ram, 0x1a4b + offset) - (int)read16(f->object_ram, 0x911) + shake_x;
    int sy = (int16_t)read16(f->object_ram, 0x1a93 + offset) - (int)read16(f->object_ram, 0x915) + shake_y;
    int dx, dy;
    if (alpha < 1 && scene_motion(f, previous, SM_SCENE_EPROJ + slot, &dx, &dy)) {
      x = lerp_pixel(x + dx, x, alpha);
      sy = lerp_pixel(sy + dy, sy, alpha);
    }
    if (sy < -128 || sy >= 384) continue;
    /* The ring is part of the arena effect. It can extend over the side
     * walls visually, without assigning its contacts to the room beyond. */
    unsigned pre=read16(f->object_ram,0x1a03+offset);
    if ((pre==0x9a45 || pre==0x9ada) &&
        SmRoomIs(read16(f->ram,0x79b),SM_ROLE_PHANTOON)) clip=(SmObjectClip){0};
    unsigned gfx = read16(f->object_ram, 0x19bb + offset);
    enemy_map(line, p, 0x8d, read16(f->object_ram, 0x1b6b + offset), x, sy,
              gfx & 0xff00, gfx & 255, y, viewport, pixels,&clip);
  }
}

static void player_projectiles(const SmSourceFrame *f, const SmRasterLine *line,
                               const SnesRenderRegisters *p, int y, SmViewport viewport,
                               uint16_t *pixels, bool explosions,
                               const SmSourceFrame *previous, double alpha) {
  for (unsigned slot = 0; slot < (explosions ? 10u : 5u); ++slot) {
    SmObjectClip clip=active_object_clip(f,50+slot);
    unsigned offset = slot * 2;
    if (!player_projectile_visible(f->object_ram, slot)) continue;
    unsigned type = read16(f->object_ram, 0xc18 + offset);
    unsigned category = type & 0xf00;
    if ((category >= 0x300) != explosions) continue;
    int x = (int16_t)read16(f->object_ram, 0xb64 + offset) - (int)read16(f->object_ram, 0x911);
    int sy = (int16_t)read16(f->object_ram, 0xb78 + offset) - (int)read16(f->object_ram, 0x915);
    project_player_position(f->object_ram, type,
        (int16_t)read16(f->object_ram, 0xb64 + offset), (int16_t)read16(f->object_ram, 0xb78 + offset), &x, &sy);
    int dx, dy;
    if (alpha < 1 && scene_motion(f, previous, SM_SCENE_PPROJ + slot, &dx, &dy)) {
      x = lerp_pixel(x + dx, x, alpha);
      sy = lerp_pixel(sy + dy, sy, alpha);
    }
    if (sy < 0 || sy >= 256) continue;
    enemy_map(line, p, 0x93, read16(f->object_ram, 0xcb8 + offset),
              x, sy, 0, 0, y, viewport, pixels,&clip);
  }
}

static void sprite_objects(const SmSourceFrame *f, const SmRasterLine *line,
                           const SnesRenderRegisters *p, int y, SmViewport viewport, uint16_t *pixels,
                           const SmSourceFrame *previous, double alpha) {
  /* $B4:BD32: pickup/effect spritemaps. Read the current instruction's map
   * operand only; never advance instruction timers from presentation. */
  for (unsigned slot = 0; slot < 32; ++slot) {
    SmProjectilePose now;
    if (!sprite_object_pose(f, slot, &now)) continue;
    int x = now.x, sy = now.y;
    int dx, dy;
    if (alpha < 1 && scene_motion(f, previous, SM_SCENE_EFFECTS + slot, &dx, &dy)) {
      x = lerp_pixel(x + dx, x, alpha);
      sy = lerp_pixel(sy + dy, sy, alpha);
    }
    enemy_map(line, p, now.bank, now.map, x, sy,
               now.palette, now.base, y, viewport, pixels,NULL);
  }
}

unsigned SmRendererGrapplePieces(const uint8_t ram[0x20000], SmGrapplePiece pieces[17]) {
  if (!ram || !pieces || read16(ram, 0xa5c) != 0xeb86) return 0;
  unsigned length = read16(ram, 0xcfe), function = read16(ram, 0xd32);
  if (!length || (length & 0x8000) || function == 0xc4f0 || function >= 0xc856) return 0;
  int dx = (int16_t)(uint16_t)(read16(ram, 0xd08) - read16(ram, 0xd1a));
  int dy = (int16_t)(uint16_t)(read16(ram, 0xd0c) - read16(ram, 0xd1c));
  if (abs(dx) > 255 || abs(dy) > 255) return 0;
  unsigned x = (unsigned)abs(dx), y = (unsigned)abs(dy), quadrant = (dx < 0 ? 2u : 0u) | (dy < 0 ? 1u : 0u);
  unsigned angle, ratio = (y < x ? (y * 256 / x) : y ? (x * 256 / y) : 65535) >> 3;
  static const int x_offsets[] = {64,64,-64,-64}, x_signs[] = {1,-1,-1,1};
  static const int y_offsets[] = {128,0,128,0}, y_signs[] = {-1,1,1,-1};
  angle = (unsigned)((y < x ? x_offsets[quadrant] : y_offsets[quadrant]) +
                    (int)ratio * (y < x ? x_signs[quadrant] : y_signs[quadrant])) & 255;
  const uint8_t *sine = rom_bytes(0xa0, 0xb3c3 + 2 * angle, 2);
  const uint8_t *cosine = rom_bytes(0xa0, 0xb443 + 2 * angle, 2);
  if (!sine || !cosine) return 0;
  int step_x = (int16_t)read16(cosine, 0) * 2048, step_y = (int16_t)read16(sine, 0) * 2048;
  int sx = (int)read16(ram, 0xd1a) - (int)read16(ram, 0x911) - 4;
  int sy = (int)read16(ram, 0xd1c) - (int)read16(ram, 0x915) - 4;
  unsigned flip = (ram[0xcfb] & 0x80) >> 1;
  flip = (flip | (2 * (((ram[0xcfb] ^ flip) & 0x40) ^ 0x40))) << 8;
  unsigned count = (length / 8) & 15;
  if (!count) count = 1;
  bool stopped = false;
  for (unsigned i = 0; i < count; ++i) {
    unsigned slot = 15 - i, pointer = read16(ram, 0xd62 + slot * 2);
    /* Visible slots have already advanced their instruction in the guest.
     * Slots after its native clipping break have not: peek their next art
     * without changing a timer or executing guest code. */
    if (stopped && read16(ram, 0xd42 + slot * 2) == 1) {
      bool found = false;
      for (unsigned hop = 0; hop < 16; ++hop) {
        const uint8_t *instruction = rom_bytes(0x94, pointer, 4);
        if (!instruction) return 0;
        unsigned value = read16(instruction, 0);
        if (!(value & 0x8000)) { pointer += 4; found = true; break; }
        if (value != 0xb0f4) return 0;
        pointer = read16(instruction, 2);
      }
      if (!found) return 0;
    }
    const uint8_t *art = rom_bytes(0x94, pointer - 2, 2);
    if (!art) return 0;
    int64_t fx = (int64_t)sx * 65536 + (int64_t)step_x * i;
    int64_t fy = (int64_t)sy * 65536 + (int64_t)step_y * i;
    int px = (int)(fx >= 0 ? fx / 65536 : -((-fx + 65535) / 65536));
    int py = (int)(fy >= 0 ? fy / 65536 : -((-fy + 65535) / 65536));
    pieces[i] = (SmGrapplePiece){px, py, (uint16_t)(flip | read16(art, 0)), false};
    stopped |= px < 0 || px > 255 || py < 0 || py > 255;
  }
  unsigned pose = read16(ram, 0xa1c);
  int end_y = (int)read16(ram, 0xd0c) - (int)read16(ram, 0x915);
  if ((end_y >= 0 && end_y < 256) || pose == 0xb2 || pose == 0xb3)
    pieces[count++] = (SmGrapplePiece){(int)read16(ram, 0xd08) - (int)read16(ram, 0x911) - 4, end_y - 4, 0x3a20, true};
  return count;
}

static void grapple_pixels(const SmRasterLine *line, const SnesRenderRegisters *p, int y,
                            SmViewport viewport, uint16_t *pixels,
                            const SmGrapplePiece *pieces, const bool *recover_native, unsigned count) {
  for (unsigned i = count; i-- > 0;) {
    int row = y - pieces[i].y;
    if (row < 0 || row >= 8) continue;
    unsigned attr = pieces[i].attr;
    if (attr & 0x8000) row = 7 - row;
    unsigned base = (p->obsel & 7) * 8192;
    if (attr & 256) base += (((p->obsel >> 3) & 3) + 1) * 4096;
    for (int col = 0; col < 8; ++col) {
      int x = pieces[i].x + col, dest = x + viewport.extra;
      bool native = x >= 0 && x < 256;
      if ((native && !recover_native[i]) || dest < 0 || dest >= viewport.width) continue;
      unsigned pixel = tile_pixel(line->vram, base + (attr & 255) * 16, attr & 0x4000 ? 7 - col : col, row, 4);
      if (pixel) {
        pixels[dest] = (uint16_t)(((((attr >> 12) & 3) * 4 + 2) << 12) |
                      ((attr & 0x800 ? 4 : 6) << 8) | 128 | (((attr >> 9) & 7) * 16) | pixel);
        if (native) ++render_stats.recovered_edge_pixels;
        else ++render_stats.grapple_margin_pixels;
      }
    }
  }
}

static uint32_t colour_palettes(const SnesRenderRegisters *p, const uint16_t *palette, const uint16_t *sub_palette,
                       const uint8_t *brightness, uint16_t main,
                       uint16_t sub, bool inside) {
  unsigned rgb = main & SM_PIXEL_OPAQUE_BLACK ? 0 : palette[main & 255];
  unsigned layer = (main >> 8) & 7;
  bool clipped = window_condition(p->cgwsel >> 6, inside);
  bool math = !window_condition((p->cgwsel >> 4) & 3, inside) &&
              ((p->cgadsub & 63) & (1u << layer));
  unsigned other = p->fixedColor;
  bool half = math && (p->cgadsub & 64) && !clipped;
  if (math && (p->cgwsel & 2)) {
    if (sub & SM_PIXEL_OPAQUE_BLACK) other = 0;
    else if ((sub & 255) != 0) other = sub_palette[sub & 255];
    else half = false;
  }
  uint32_t result = 0;
  for (int component = 0; component < 3; ++component) {
    int c = clipped ? 0 : (rgb >> (component * 5)) & 31;
    if (math) {
      int second = (other >> (component * 5)) & 31;
      c += p->cgadsub & 128 ? -second : second;
      if (c < 0) c = 0;
      if (half) c /= 2;
      if (c > 31) c = 31;
    }
    c = brightness[c];
    result |= (uint32_t)c << (16 - component * 8);
  }
  return result;
}
static uint32_t colour(const SnesRenderRegisters *p, const uint16_t *palette, const uint8_t *brightness, uint16_t main,
                       uint16_t sub, bool inside) {
  return colour_palettes(p,palette,palette,brightness,main,sub,inside);
}

/* The lab close-ups and title zoom share one Mode 7 scene. Sample its
 * actual offscreen tiles with the captured matrix. Leave OBJ (including
 * the title, text and specimen) and the native center to the stock PPU. */
static void lab_sides(uint32_t *row, SmViewport view, const SmRasterLine *line,
                      const SnesRenderRegisters *p, const uint8_t brightness[32], int y) {
  if (!view.extra || (p->bgmode&7)!=7 || !(p->screenEnabled[0]&1) ||
      (p->inidisp&128) || !(p->inidisp&15)) return;
  SmMode7Line map=SmMode7Transform(p->m7matrix,p->m7sel,y+1);
  for (int side=0;side<2;++side) {
    for (int i=0;i<view.extra;++i) {
      int x=side ? 256+i : -1-i;
      /* Only the central 256 columns of the Mode 7 map are populated.
       * Beyond them continue the outside structural bay in map space.
       * Its width excludes the monitors and the figures on the floor.
       * Edges meet at the same source texel even during the zoom. */
      SmMode7Line sample=map;
      double u=map.origin_x+map.step_x*x;
      if (u<0 || u>=256*256) {
        int depth=u<0 ? -(int)floor(u/256)-1 : (int)floor(u/256)-256;
        /* The floor is clear only in the outermost tile. */
        int span=map.origin_y+map.step_y*x>=176*256 ? 8 : 32;
        int col=depth%(span*2);
        if (col>=span) col=2*span-1-col;
        sample.origin_x=(u<0 ? col : 255-col)*256;
        sample.step_x=0;
      }
      unsigned pixel=SmMode7Sample(&sample,line->vram,x);
      row[view.extra+x]=colour(p,line->palette,brightness,pixel ? pixel : 0x500,0x500,false);
    }
  }
}

static void light_colour_math(SnesRenderRegisters *p, const SnesRenderRegisters *effect) {
  p->cgadsub=effect->cgadsub;
  /* The window removes the black BG3 subscreen inside the light,
   * selecting COLDATA. Foreign rooms and the matte have no such BG3. */
  p->cgwsel=effect->cgwsel & ~2u;
  p->fixedColor=effect->fixedColor;
}

static void light_backdrop_margin(SmViewport view, const SmWideWindow *wide,
    const SnesRenderRegisters *effect, const uint8_t brightness[32], uint32_t *row) {
  if (!wide->light) return;
  SnesRenderRegisters p=*effect; light_colour_math(&p,effect);
  const uint16_t black[256]={0};
  uint32_t glow=colour(&p,black,brightness,0x500,0x500,true);
  for (int sx=0;sx<view.width;++sx) {
    int x=sx-view.extra;
    if ((x<0 || x>=256) && x>=wide->left && x<=wide->right && !row[sx]) row[sx]=glow;
  }
}

/* Ceres haze is a scanline backdrop. Apply the live palette and color
 * math to empty space beyond the room while leaving geometry and OBJ clipped. */
static void ceres_haze_margin(SmViewport view, int y, int cx, int cy,
    const SmBackgroundLine *world, const SnesRenderRegisters *p,
    const uint16_t *palette, const uint8_t brightness[32], uint32_t *row) {
  if (!view.extra || y<30 || !world->room_width || !(p->cgadsub&32) || !p->fixedColor) return;
  uint32_t backdrop=colour(p,palette,brightness,0x500,0x500,false);
  bool outside_y=cy+y+1<0 || cy+y+1>=world->room_height;
  for (int sx=0; sx<view.width; ++sx) {
    int x=sx-view.extra;
    if ((x<0 || x>=256) && (outside_y || cx+x<0 || cx+x>=world->room_width) &&
        !(row[sx]&0xffffff)) row[sx]=backdrop;
  }
}

/* During Phantoon's dissolution the additive BG2 wave is displaced by
 * HDMA independently on every scanline. It spans the wall and the next
 * room, so apply it after their terrain has been composed. Sample the
 * actual 512-pixel tilemap once, without wrapping into a second copy. */
static void phantoon_wave(SmViewport view,int y,const SmBackgroundLine *wave,
    const SnesRenderRegisters *p,const SmRasterLine *line,const uint8_t brightness[32],
    uint32_t *row) {
  if (y<32 || !(p->screenEnabled[1]&2) || !(p->cgwsel&2) ||
      (p->cgadsub&0xc1)!=1 || !(wave->sc&1)) return;
  for (int sx=0;sx<view.width;++sx) {
    int x=sx-view.extra;
    if ((unsigned)x<256 || x < -128 || x>=384) continue;
    uint16_t pixel=background_pixel(wave,line->vram,x,y+1,false);
    if (!pixel) continue;
    unsigned c=line->palette[pixel&255];
    uint32_t result=0;
    for (int channel=0;channel<3;++channel) {
      int shift=16-channel*8;
      unsigned sum=((row[sx]>>shift)&255)+brightness[(c>>(5*channel))&31];
      result|=(sum>brightness[31] ? brightness[31] : sum)<<shift;
    }
    row[sx]=result;
  }
}

static void room_colour_math(SnesRenderRegisters *p, const uint8_t *ram,
    const SnesRenderRegisters *ceres_haze) {
  if (ceres_haze && read16(ram,0x79f)==6) {
    // The prologue and alarm use the active raster's HDMA color on both
    // sides of a doorway. Resident WRAM contains only the base setup.
    p->cgwsel=ceres_haze->cgwsel;
    p->cgadsub=ceres_haze->cgadsub;
    p->fixedColor=ceres_haze->fixedColor;
  } else {
    p->cgwsel=ram[0x6e];
    p->cgadsub=ram[0x71];
    p->fixedColor=(ram[0x74]&31) | (ram[0x75]&31)<<5 | (ram[0x76]&31)<<10;
    /* The doorway preview has no gameplay IRQ to clear the outgoing
     * fixed colour. These dry interiors start with neutral layer math. */
    unsigned room=read16(ram,0x79b);
    if (SmRoomIs(room,SM_ROLE_NEUTRAL_LIGHT) || (SmRoomIs(room,SM_ROLE_PHANTOON) && !(ram[0xd82b]&1))) {
      p->cgwsel=2; p->cgadsub=0x33; p->fixedColor=0;
    }
  }
}

/* EndHud can install gameplay HOFS while the final minimap texel row still
 * addresses the HUD's fourth tile row. Identify it from the preceding opaque
 * HUD and vertical/map ownership; horizontal motion alone does not turn those
 * UI texels into world content. A changed VOFS/map belongs to liquid/message FX. */
static bool hud_tail_line(const SmSourceFrame *f, unsigned y, const SnesRenderRegisters *p) {
  if (y != 30 || (p->bgmode & 7) != 1 || (p->bgmode & 0x40) ||
      ((p->mosaic & 4) && (p->mosaic >> 4)) ||
      !((p->screenEnabled[0] | p->screenEnabled[1]) & 4) ||
      (p->bgXsc[2] & 0xfc) != 0x58 || p->vScroll[2]) return false;
  SnesRenderRegisters hud;
  memcpy(&hud, f->lines[y - 1].registers, PPU_SAVESTATE_REGS_SIZE);
  return hud.screenEnabled[0] == 4 && !hud.cgadsub && !hud.cgwsel &&
      !((hud.mosaic & 4) && (hud.mosaic >> 4)) &&
      hud.bgmode == p->bgmode && (hud.bgXsc[2] & 0xfc) == (p->bgXsc[2] & 0xfc) &&
      (hud.bgTileAdr & 0xf00) == (p->bgTileAdr & 0xf00) &&
      hud.hScroll[2] == 0 && hud.vScroll[2] == p->vScroll[2];
}

/* UI remains visible over the room's black side matte. Admit only its texels;
 * world objects, backgrounds and fixed-color effects remain clipped there. */
static void hud_tail_matte(const SnesRenderRegisters *p, const SmRasterLine *line,
    const SmBackgroundLine backgrounds[3], int y, SmViewport view, int matte_x, int matte_y,
    const uint8_t brightness[32], const SmWideWindow *wide, uint32_t *row) {
  const SmBackgroundLine *ui = &backgrounds[2], *world = &backgrounds[0];
  if (!ui->hud_extra || !world->room_width) return;
  for (int sx = 0; sx < view.width; ++sx) {
    int x = sx - view.extra;
    if ((x >= 0 && x < 256) || (matte_x + x >= 0 && matte_x + x < world->room_width &&
        matte_y + y + 1 >= 0 && matte_y + y + 1 < world->room_height)) continue;
    uint16_t pixel = background_pixel(ui, line->vram, x, y + 1, true);
    if (!(pixel & 255)) continue;
    uint16_t black = 0x500 | SM_PIXEL_OPAQUE_BLACK;
    bool window = in_window(p, 2, x, view.extra, wide);
    bool main_ui = (p->screenEnabled[0] & 4) && (!(p->screenWindowed[0] & 4) || !window);
    bool sub_ui = (p->screenEnabled[1] & 4) && (!(p->screenWindowed[1] & 4) || !window);
    if (!main_ui && (!sub_ui || !(p->cgwsel & 2))) continue;
    row[sx] = colour(p, line->palette, brightness,
        main_ui ? pixel : black, sub_ui ? pixel : black,
        in_window(p, 5, x, view.extra, wide));
  }
}

static void native_preview_fade(const uint8_t *ram,const SmRoomScene *rooms,uint8_t colors[32]) {
  for (unsigned c=0;c<32;++c) colors[c]=(uint8_t)c;
  unsigned state=read16(ram,0x998),phase=read16(ram,0x99c);
  if ((rooms && rooms->native) || state<9 || state>11) return;
  /* Neighboring rooms and ROM scenery have their own unfaded palettes. Match the cartridge's native
   * palette transition while its ordinary center fades/loads, rather than
   * leaving a bright strip outside the 256-pixel hardware view. Resident
   * native canvases deliberately retain their separate presentation. */
  if (phase>0xe2db && phase<0xe737) { memset(colors,0,32);return; }
  if (phase!=0xe2db && phase!=0xe737) return;
  unsigned denominator=read16(ram,0xc402),steps=read16(ram,0xc400);
  if (denominator>255) return;
  /* The cartridge increments the counter after producing this palette. */
  if (steps) --steps;
  if (steps>denominator+1) steps=denominator+1;
  for (unsigned c=0;c<32;++c) {
    int value=phase==0xe2db ? (int)c : 0,target=phase==0xe2db ? 0 : (int)c;
    /* $82:DAA6 advances each 5-bit component using 8-bit fixed fractions.
     * Reproduce its rounding, including short Faster Doors denominators. */
    for (unsigned n=1;n<=steps;++n) {
      if (n==denominator+1) { value=target;break; }
      int delta=abs(target-value)*256/(int)(denominator-n+1);
      value=(value*256+(target<value ? -delta : delta))/256;
    }
    colors[c]=(uint8_t)value;
  }
}
/* Neighbor scenery replaces the old finished-pixel room matte. Only widened
 * pixels outside the active rectangle are eligible; the captured native
 * picture and active room's effects retain their existing ownership. */
static void neighboring_scenery(SmViewport view, int y, int camera_x, int camera_y,
                                int room_width, int room_height,
                                const uint8_t padding[256], const uint8_t preview_brightness[32],uint32_t *row,
                                const uint16_t *active_objects, const uint16_t *active_palette,
                                const uint8_t *object_owners,
                                const SmRoomScene *rooms, const SmRoomScene *old_rooms, double alpha,
                                const SnesRenderRegisters *scanout, const SnesRenderRegisters *live_haze,
                                const SmWideWindow *wide,
                                const SmBackgroundLine *fog,const uint16_t *vram);

static uint16_t private_vram[SM_ROOM_RESIDENTS+1][0x8000], private_palettes[SM_ROOM_RESIDENTS+1][256];
static uint16_t foreground_fill[SM_ROOM_RESIDENTS+1][0x3200],foreground_distance[SM_ROOM_RESIDENTS+1][0x3200];
static uint8_t foreground_horizontal[SM_ROOM_RESIDENTS+1][0x3200];
static uint16_t foreground_patterns[SM_ROOM_RESIDENTS+1];
static uint8_t foreground_mattes[SM_ROOM_RESIDENTS+1];   /* palette entry */
static bool foreground_bare_left[SM_ROOM_RESIDENTS+1];
static uint32_t foreground_roles[SM_ROOM_RESIDENTS+1];   /* SmRoomRole bits */
static uint16_t foreground_pattern_tops[SM_ROOM_RESIDENTS+1];   /* row */
#include "sm_scenery.h"
/* Unspecified natural walls meet the room's dark backdrop. Ship interiors
 * continue their horizontal structural bands, but never grow a floor,
 * stair, door trim or ceiling fragment vertically across unused space. */
typedef enum SmForegroundStyle { SM_FOREGROUND_MATTE, SM_FOREGROUND_SHIP,
    SM_FOREGROUND_SAVE, SM_FOREGROUND_TECH } SmForegroundStyle;
static SmForegroundStyle foreground_styles[SM_ROOM_RESIDENTS+1];
static SmForegroundStyle foreground_style(const uint8_t *ram) {
  const uint8_t *state=rom_bytes(0x8f,read16(ram,0x7bb)+3,1);
  unsigned tileset=state ? *state : 0;
  /* Climb's solid side padding continues the metal shaft wall, including
   * its alternating structural bands, rather than meeting a dark matte. */
  if (SmRoomIs(read16(ram,0x79b),SM_ROLE_METAL_SIDES)) return SM_FOREGROUND_TECH;
  /* Save, map, energy and missile stations share these stone courses.
   * Powered and dark Wrecked Ship stations can use different sets. */
  if (tileset==25 || tileset==21 || tileset==23 || tileset==24)
    return SM_FOREGROUND_SAVE;
  if (read16(ram,0x79f)==3 || tileset==4 || tileset==5) return SM_FOREGROUND_SHIP;
  if (read16(ram,0x79f)==6 || tileset>=20) return SM_FOREGROUND_TECH;
  return SM_FOREGROUND_MATTE;
}
static bool foreground_padding(const uint8_t *ram,unsigned block) {
  /* Stock rooms also use other solid IDs for the very same padding art:
   * 9AD9's $8081 and $83FF both contain four $2323 tiles. Derive those aliases
   * from this room's definitions instead of guessing from its palette. */
  return (block>>12)==8 && !memcmp(ram+0xa000+(block&1023)*8,ram+0xa000+1023*8,8);
}
/* The palette entry a tile set's rock recedes into, the backdrop's by default. */
static uint8_t foreground_set_matte(const uint8_t *ram) {
  const SmRoomArt *art=g_sm_room_art;
  const uint8_t *set=art->matte_count ? rom_bytes(0x8f,read16(ram,0x7bb)+3,1) : NULL;
  for (unsigned i=0;set && i<art->matte_count;++i) if (art->mattes[i].tileset==*set) return art->mattes[i].colour;
  return 0;
}
static void foreground_map(const uint8_t *ram,unsigned owner) {
  unsigned w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  memset(foreground_fill[owner],0,sizeof(foreground_fill[owner]));
  memset(foreground_distance[owner],255,sizeof(foreground_distance[owner]));
  memset(foreground_horizontal[owner],0,sizeof(foreground_horizontal[owner]));
  foreground_styles[owner]=foreground_style(ram);
  foreground_roles[owner]=SmRoomRolesOf(read16(ram,0x79b));
  foreground_patterns[owner]=(uint16_t)scenery_rock_pattern(ram,&foreground_pattern_tops[owner]);
  scenery_prepare_layout(ram,owner);
  /* Pink Brinstar's cave background uses palette 2, shade 11 for
   * the blue-black recess. Follow that shade through palette fades. */
  foreground_mattes[owner]=(foreground_roles[owner]&SM_ROLE_CAVE_RECESS) ? 43 : foreground_set_matte(ram);
  foreground_bare_left[owner]=(foreground_roles[owner]&SM_ROLE_BARE_LEFT)!=0;
  if (!w || !h || (uint64_t)w*h>0x3200) return;
  /* Four bounded sweeps extend only the cartridge's solid filler art.
   * Actual air, secrets, items and changed blocks retain their native art. */
  for (unsigned dir=0;dir<4;++dir) for (unsigned row=0;row<(dir<2 ? h : w);++row) {
    unsigned block=0,distance=0,length=dir<2 ? w : h;
    for (unsigned at=0;at<length;++at) {
      unsigned col=(dir&1) ? length-1-at : at,x=dir<2 ? col : row,y=dir<2 ? row : col,index=y*w+x;
      unsigned tile=read16(ram,0x10002+2*index);
      if (!foreground_padding(ram,tile)) { block=(tile>>12)==8 ? tile : 0;distance=0;continue; }
      ++distance;
      if (block && distance<foreground_distance[owner][index]) {
        foreground_fill[owner][index]=(uint16_t)block;foreground_distance[owner][index]=(uint16_t)distance;
        foreground_horizontal[owner][index]=dir<2;
      }
    }
  }
}
static void prepare_foreground(const SmSourceFrame *f,const SmRoomScene *rooms) {
  if (foreground_key==f && foreground_number==f->number) return;
  foreground_key=f;foreground_number=f->number;
  const uint8_t *root=rooms && rooms->native ? rooms->native_root.ram : f->ram;
  foreground_map(root,SM_ROOM_RESIDENTS);
  if (!rooms) return;
  SmRoomRockFind(root,&room_rock[SM_ROOM_RESIDENTS]);
  for (unsigned i=0;i<rooms->count;++i) {
    foreground_map(rooms->rooms[i].ram,i);
    SmRoomRockFind(rooms->rooms[i].ram,&room_rock[i]);
  }
}
static bool foreground_block(const uint8_t *ram,unsigned owner,int x,int y,unsigned *block,unsigned *distance,bool *texture) {
  int w=(int)read16(ram,0x7a5),h=(int)read16(ram,0x7a7);
  if (!w || !h || (uint64_t)w*h>0x3200) return false;
  unsigned fill=scenery_rock_fill(ram,owner,x,y);
  if (fill) { *block=fill;*distance=0;*texture=true;return true; }
  int bx=x<0 ? -((-x+15)/16) : x/16,by=y<0 ? -((-y+15)/16) : y/16;
  int cx=bx<0 ? 0 : bx>=w ? w-1 : bx,cy=by<0 ? 0 : by>=h ? h-1 : by;
  unsigned index=(unsigned)(cy*w+cx),tile=read16(ram,0x10002+2*index),extra=(unsigned)(abs(bx-cx)+abs(by-cy));
  if (!extra && !foreground_padding(ram,tile)) return false;
  if (foreground_padding(ram,tile)) {
    *block=foreground_fill[owner][index];*distance=foreground_distance[owner][index]+extra;
    *texture=foreground_horizontal[owner][index]!=0;
  } else { *block=(tile>>12)==8 ? tile : 0;*distance=extra;*texture=true; }
  *texture=*texture && foreground_styles[owner]!=SM_FOREGROUND_MATTE && by>=0 && by<h;
  uint32_t roles=foreground_roles[owner];
  /* An entire padding column can have no solid nearest neighbour.
   * A verified source still owns that empty course. Never replace air
   * at a door or overdraw a level cell outside the padding mask. */
  if (foreground_patterns[owner] && by>=0 && by<h &&
      (*block || foreground_padding(ram,tile)) && by>=foreground_pattern_tops[owner]) {
    *block=foreground_patterns[owner];*texture=true;
  }
  /* The Plasma Spark pipe has a single door-trigger cell drawn as
   * sandstone. Continue its art but leave its BTS and collision intact. */
  if ((roles&SM_ROLE_PIPE_TRIGGER) && bx<0 && by==41 && tile==0x9210 && foreground_patterns[owner]) {
    *block=foreground_patterns[owner];*texture=true;
  }
  if (extra && by>=0 && by<h && (roles&SM_ROLE_WALL_COURSES) &&
      (tile>>12)==8 && !foreground_padding(ram,tile)) {
    /* The pipe traverses sand, a mechanical gallery, then sand again.
     * Follow each course of the real wall rather than tiling one course. */
    *texture=true;
    if ((bx<0 ? -bx : bx-w+1)&1) *block^=0x400;
  }
  if (foreground_styles[owner]==SM_FOREGROUND_SHIP && extra && by>=0 && by<h && w>=2 && *texture) {
    /* Continue a two-column seam, only from actual wall panels. A
     * hatch, open corridor or padding cannot supply a plate. */
    int depth=bx<0 ? -bx-1 : bx-w;
    int inset=(depth&2) ? 1-(depth&1) : depth&1;
    /* The second column here contains the Chozo's body. Continue
     * only the support column beside it through the statue rows. */
    if ((roles&SM_ROLE_STATUE_SIDE) && bx<0 && by>=6 && by<=10) inset=0;
    unsigned panel=read16(ram,0x10002+2*(by*w+(bx<0 ? inset : w-1-inset)));
    if ((*block>>12)==8 && (panel>>12)==8 && !foreground_padding(ram,panel))
      *block=panel^((depth&2) ? 0 : 0x400);
  }
  if (bx<0 && foreground_bare_left[owner]) return false;
  /* A wall beside the camera wins over the underside of a connected
   * room. Its ceiling/floor matte otherwise cuts steps through the wall. */
  if ((by<0 || by>=h) && *block) *distance+=0x1000;
  if (foreground_styles[owner]==SM_FOREGROUND_SAVE && w==16 && h==16 &&
      (bx<0 || bx>=w) && by>=0 && by<h) {
    /* Never source a course from the doorway. Its live cap, passage and
     * lip can occupy either side, even while the station is operating.
     * Neighbouring authored pixels have already taken precedence. */
    /* Mirror adjacent pairs as a unit. The two external columns opposite
     * the door are uninterrupted through the station and its pedestal. */
    int depth=bx<0 ? -bx-1 : bx-w;
    bool entrance_left=(read16(ram,0x10002+2*16*8)>>12)==9;
    bool reverse=(depth&2)==0;
    int inset=reverse ? depth&1 : 1-(depth&1);
    int col=entrance_left ? 15-inset : inset;
    unsigned stone=read16(ram,0x10002+2*(16*by+col));
    if ((stone>>12)==8 && !foreground_padding(ram,stone)) {
      *block=stone^((reverse ^ ((bx<0)==entrance_left)) ? 0x400 : 0);
      *texture=true;
    }
  }
  return *block!=0;
}
static uint32_t object_colour(const SnesRenderRegisters *p,const uint16_t *background_palette,
    const uint16_t *active_palette,const uint8_t *brightness,uint16_t main,uint16_t sub,
    bool inside,uint16_t object,unsigned owner) {
  const uint16_t *palette=owner<=SM_ROOM_RESIDENTS ? private_palettes[owner] : active_palette;
  return colour_palettes(p,main==object ? palette : background_palette,
      sub==object ? palette : background_palette,brightness,main,sub,inside);
}
static void resident_objects(const SmRoomScene *rooms,const SmRoomImage *image, const SmRoomImage *old, unsigned index,
    int camera_x, int camera_y, int y, SmViewport view, double alpha, bool actors, bool intact_ceres,
    uint16_t pixels[SM_MAX_WIDTH]) {
  const uint8_t *r=image->ram;
  SmRasterLine line={0}; line.vram=private_vram[index];
  SnesRenderRegisters p={0}; p.obsel=r[0x52];
  if (actors) for (int phase=7; phase>=0; --phase) for (int slot=31; slot>=0; --slot) {
    SmObjectClip clip={rooms,image->object_rooms[slot],camera_x,camera_y};
    const uint8_t *e=r+0xf78+slot*64;
    unsigned id=read16(e,0),map=read16(e,22),bank=e[46];
    if (!id || id==0xdaff || (read16(e,14)&0x300) || read16(e,34)!=(unsigned)phase) continue;
    int wx=(int16_t)read16(e,2),wy=(int16_t)read16(e,6);
    if (old && alpha<1) {
      const uint8_t *before=old->ram+0xf78+slot*64;
      if (read16(before,0)==id && before[46]==bank && abs((int16_t)read16(before,2)-wx)<=32 && abs((int16_t)read16(before,6)-wy)<=32) {
        wx=lerp_pixel((int16_t)read16(before,2),wx,alpha);
        int old_y = (int16_t)read16(before,6) + enemy_motion_offset_y(before) - enemy_motion_offset_y(e);
        wy=lerp_pixel(old_y,wy,alpha);
      }
    }
    int x=wx+image->placement.x-camera_x+(int16_t)read16(r,0x7010+slot*64);
    int sy=wy+image->placement.y-camera_y+(int16_t)read16(r,0x7012+slot*64);
    unsigned palette=read16(e,30),frozen=read16(e,38),base=read16(e,32);
    if (read16(e,36) && (read16(r,0xe44)&2)) palette=0;
    else if (frozen && (frozen>=0x5a || (frozen&2))) palette=3072;
    if (read16(e,42)) x+=read16(e,44)&2 ? -1 : 1;
    if (read16(e,16)&4) {
      const uint8_t *ext=rom_bytes(bank,map,2); unsigned n=ext ? ext[0] : 0;
      ext=n && n<=64 ? rom_bytes(bank,map+2,n*8) : NULL;
      if (!ext) continue;
      for (unsigned i=n; i-- >0;) {
        const uint8_t *child=ext+i*8;
        enemy_map_pixels(&line,&p,bank,read16(child,4),x+(int16_t)read16(child,0),sy+(int16_t)read16(child,2),palette,base,y,view,pixels,true,&clip);
      }
    } else enemy_map_pixels(&line,&p,bank,map,x,sy,palette,base,y,view,pixels,true,&clip);
  }
  if (intact_ceres && SmRoomIs(image->placement.room,SM_ROLE_CERES_SHAFT)) {
    /* Escape phase 2 precedes the shaft event. Only the later tilt flag
     * means the cover has been destroyed. The shaft's parameter-2 helper covers the burned Mode7 doorway with
     * an intact structural sprite. Its escape/progression AI is deliberately
     * entry-only, so a fresh resident lacks that helper. Recover only its
     * authored initial picture, never its script or destruction effects. */
    bool present=false;
    for (unsigned slot=0;slot<32;++slot) {
      const uint8_t *e=r+0xf78+slot*64;
      if (read16(e,0)==0xe23f && read16(e,60)==2) { present=true;break; }
    }
    const uint8_t *script=rom_bytes(0xa6,0xf610,6);
    unsigned population=read16(r,0x7cf);
    if (!present && script && read16(script,0)==0xf68b && read16(script,2)==1)
      for (unsigned slot=0;slot<32;++slot) {
        const uint8_t *e=rom_bytes(0xa1,population+slot*16,16);
        if (!e || read16(e,0)==65535) break;
        if (read16(e,0)!=0xe23f || read16(e,12)!=2) continue;
        SmObjectClip clip={rooms,image->placement.room,camera_x,camera_y};
        enemy_map_pixels(&line,&p,0xa6,read16(script,4),
            (int16_t)read16(e,2)+image->placement.x-camera_x,
            (int16_t)read16(e,4)+image->placement.y-camera_y,0xe00,0,y,view,pixels,true,&clip);
        break;
      }
  }
  for (unsigned slot=0; slot<18; ++slot) {
    SmObjectClip clip={rooms,image->object_rooms[32+slot],camera_x,camera_y};
    unsigned off=slot*2;
    if (!read16(r,0x1997+off)) continue;
    int x=(int16_t)read16(r,0x1a4b+off)+image->placement.x-camera_x;
    int sy=(int16_t)read16(r,0x1a93+off)+image->placement.y-camera_y;
    unsigned gfx=read16(r,0x19bb+off);
    enemy_map_pixels(&line,&p,0x8d,read16(r,0x1b6b+off),x,sy,gfx&0xff00,gfx&255,y,view,pixels,true,&clip);
  }
  /* Native $A0:884D emits B4 effects first, ahead of actors/projectiles in
   * OAM order. Reverse that emission because these pixel writes overwrite.
   * Animation already ran in the resident VM; presentation reads it only. */
  SmObjectClip effect_clip={rooms,image->placement.room,camera_x,camera_y};
  for (unsigned slot=0; slot<32; ++slot) {
    SmProjectilePose now,before;
    if (!sprite_object_state(r,slot,&now)) continue;
    int wx=now.world_x,wy=now.world_y;
    if (old && alpha<1 && sprite_object_state(old->ram,slot,&before) &&
        sprite_object_continuous(old->ram,slot,&now,&before)) {
      wx=lerp_pixel(before.world_x,wx,alpha);wy=lerp_pixel(before.world_y,wy,alpha);
    }
    enemy_map_pixels(&line,&p,now.bank,now.map,wx+image->placement.x-camera_x,
        wy+image->placement.y-camera_y,now.palette,now.base,y,view,pixels,true,&effect_clip);
  }
}
static bool object_wins(uint16_t candidate,unsigned room,uint16_t current,unsigned current_room) {
  return candidate && ((candidate&0xf000)>(current&0xf000) ||
      ((candidate&0xf000)==(current&0xf000) && room<current_room));
}
static void world_objects(SmViewport view,int y,int camera_x,int camera_y,const SmRoomScene *rooms,
    const SmRoomScene *old_rooms,double alpha,bool intact_ceres,uint16_t *pixels,uint8_t *owners) {
  memset(pixels,0,(size_t)view.width*sizeof(*pixels));memset(owners,255,(size_t)view.width);
  if (!rooms || y<30) return;
  for (unsigned i=0; i<rooms->count; ++i) {
    const SmRoomImage *image=&rooms->rooms[i],*old=NULL;
    if (old_rooms) for (unsigned j=0; j<old_rooms->count; ++j)
      if (old_rooms->rooms[j].placement.room==image->placement.room && old_rooms->rooms[j].placement.state==image->placement.state)
        { old=&old_rooms->rooms[j];break; }
    uint16_t objects[SM_MAX_WIDTH]={0};
    resident_objects(rooms,image,old,i,camera_x,camera_y,y,view,alpha,rooms->ownership || rooms->logic!=0,intact_ceres,objects);
    for (int x=0; x<view.width; ++x) {
      unsigned previous=owners[x]<rooms->count ? rooms->rooms[owners[x]].placement.room : 65536;
      if (object_wins(objects[x],image->placement.room,pixels[x],previous)) { pixels[x]=objects[x];owners[x]=(uint8_t)i; }
    }
  }
}
static void neighboring_scenery(SmViewport view, int y, int camera_x, int camera_y,
                                int room_width, int room_height,
                                const uint8_t padding[256], const uint8_t preview_brightness[32],uint32_t *row,
                                const uint16_t *active_objects, const uint16_t *active_palette,
                                const uint8_t *object_owners,
                                const SmRoomScene *rooms, const SmRoomScene *old_rooms, double alpha,
                                const SnesRenderRegisters *scanout, const SnesRenderRegisters *live_haze,
                                const SmWideWindow *wide,
                                const SmBackgroundLine *fog,const uint16_t *vram) {
  (void)old_rooms;(void)alpha;
  /* Only a published room scene authorizes foreign scenery. Widescreen
   * alone must not fall back to rendering immutable neighboring ROM rooms. */
  if (!rooms || y<30) return;
  uint8_t best[SM_MAX_WIDTH];   /* what the neighbors drawn so far have here */
  memset(best,SM_COVER_NONE,sizeof(best));
  for (unsigned i=rooms->count; i-- >0;) {
    const SmRoomImage *image=&rooms->rooms[i];
    const uint8_t *r=image->ram;
    SnesRenderRegisters p={0};
    /* LayerBlendingHandler publishes the gameplay registers for the next
     * raster IRQ. The hardware mirrors can still contain the HUD's disabled
     * color math while this private room is being simulated. */
    room_colour_math(&p,r,live_haze);
    unsigned tm=r[0x69] ? r[0x69] : 19,ts=r[0x6b];
    /* Climb and Pit share the same continuous screen-space mist. A fresh
     * resident has no raster IRQ to install that layer's HDMA scroll or
     * color math. Sample the live effect on both sides of the opening. */
    bool mist=fog && live_haze && read16(r,0x196e)==12 &&
        SmRoomIs(rooms->root,SM_ROLE_CLIMB_MIST) && SmRoomIs(image->placement.room,SM_ROLE_CLIMB_MIST);
    /* Share live waves only when two water planes coincide in world
     * space. Separate pools retain their own level, palette and FX. */
    int surface=(int16_t)read16(r,0x195e);
    bool joined=fog && fog->fx_room && read16(fog->fx_room,0x196e)==6 &&
        read16(r,0x196e)==6 && surface>=0 &&
        abs(image->placement.y+surface-fog->liquid_surface)<=2;
    if (mist) {
      p=*live_haze;
      tm=p.screenEnabled[0]; ts=p.screenEnabled[1];
    }
    bool mode7=(r[0x56]&7)==7 && read16(r,0x783)!=0;
    SmMode7Line shaft={0};
    if (mode7) {
      int16_t matrix[8];
      for (unsigned j=0; j<6; ++j) matrix[j]=(int16_t)read16(r,0x78+2*j);
      matrix[6]=(int16_t)(camera_x-image->placement.x);matrix[7]=(int16_t)(camera_y-image->placement.y);
      shaft=SmMode7Transform(matrix,r[0x5f],(unsigned)y+1);
    }
    for (int sx=0; sx<view.width; ++sx) {
      int x=sx-view.extra,wx=camera_x+x,wy=camera_y+y+1;
      /* Native padding can face a neighboring canvas after a return, even
       * when the native camera itself supplies continuous coordinates. */
      if (wx>=0 && wx<room_width && wy>=0 && wy<room_height && !padding[(wy/256)*16+wx/256] &&
          !(rooms->ownership && object_room_pixel(rooms,i+1,wx,wy))) continue;
      uint16_t layers[3],screens[2]={0x500,0x500};
      /* Of several rooms at one place the nearest is drawn last. Its rock
       * hides nothing a farther one shows, its filler no wall either. */
      if (room_rock[i].any) {
        SmRoomCover cover=neighbor_cover(rooms,i,wx,wy);
        if (cover>best[sx]) continue;
        best[sx]=(uint8_t)cover;
      }
      if (!SmRoomSceneSample(image,wx,wy,camera_x,camera_y,layers,vram)) continue;
      if (mist) layers[2]=background_pixel(fog,vram,x,y+1,true);
      if (joined && wy>=fog->liquid_surface-8 &&
          SmRoomLiquidInside(r,wx-image->placement.x)) {
        SmBackgroundLine wave=*fog;
        wave.fx_room=r;
        wave.camera_x=camera_x-image->placement.x;
        wave.camera_y=camera_y-image->placement.y;
        wave.liquid_surface=surface;
        layers[2]=background_pixel(&wave,vram,x,y+1,true);
      }
      if (mode7) {
        /* Mode7 stores an 8-bit map in each VRAM word's low byte and
         * packed pixels in its high byte. Mode1 bitplanes turn that native
         * shaft data into stripes. Preserve placement/portal clipping. */
        unsigned pixel=SmMode7Sample(&shaft,private_vram[i],x);
        layers[0]=pixel ? (uint16_t)(0x5000|pixel) : 0;layers[1]=layers[2]=0;
      }
      for (unsigned layer=0; layer<3; ++layer) {
        if ((tm&(1u<<layer)) && layers[layer]>screens[0]) screens[0]=layers[layer];
        if ((ts&(1u<<layer)) && layers[layer]>screens[1]) screens[1]=layers[layer];
      }
      /* Objects keep their resource owner's palette across a doorway. The
       * destination terrain still supplies layer priority and liquid math. */
      uint16_t object=active_objects[sx];
      bool main_object=(tm&16) && object>screens[0];
      bool sub_object=(ts&16) && object>screens[1];
      if (main_object) screens[0]=object;
      if (sub_object) screens[1]=object;
      SnesRenderRegisters pixel=p;
      /* The suit window can cover the last HUD row, where the gameplay
       * haze is absent. Use this row's raster just like the foreground. */
      bool lit=wide && wide->light && x>=wide->left && x<=wide->right;
      /* The power bomb window is display-wide, even when the scene
       * under the flash belongs to another room. */
      bool blast=lit && wide->blast;
      if (blast) {
        /* Hot rooms put lava on the main screen and the room itself
         * on the subscreen. Replacing that subscreen with COLDATA would
         * erase every wall above the surface inside the blast. */
        if (!(tm&3) && (ts&3) && screens[0]==0x500) screens[0]=screens[1];
        pixel=*scanout;
      }
      if (lit) light_colour_math(&pixel,scanout);
      row[sx]=object_colour(&pixel,private_palettes[i],active_palette,preview_brightness,
          screens[0],screens[1],blast && in_window(scanout,5,x,view.extra,wide),object,object_owners[sx]);
    }
  }
}

static void continue_foreground(SmViewport view,int y,int cx,int cy,const uint8_t *root_ram,
    const uint16_t *root_vram,const uint16_t *root_palette,const SnesRenderRegisters *root_registers,
    const SmBackgroundLine *root_backgrounds, const uint16_t *objects,const uint8_t *owners,
    const uint8_t brightness[32],const uint8_t resident_brightness[32],uint32_t *row,
    const SmRoomScene *rooms,const SmWideWindow *wide,const SnesRenderRegisters *live_haze) {
  bool visible=foreground_room_visible(root_ram);
  /* Elevators enter the native loader before its palette fade starts. The
   * departing layout and graphics still own these frames, including their
   * continued side walls. Stop only when the loader replaces those resources. */
  /* Native pause fades still display the live room. Its outer foreground
   * follows the same palette fade until the menu replaces the scanout, and
   * again after unpause restores the room graphics under forced blank. */
  if (y<30) return;
  if (rooms) {
    if (!rooms->native && !visible) return;
  } else if (!view.extra || !visible || !root_registers || (root_registers->bgmode&7)!=1) {
    return;
  }
  unsigned count=rooms ? rooms->count : 0;
  const SmWideWindow no_window={0};
  if (!wide) wide=&no_window;
  unsigned rw=read16(root_ram,0x7a5),rh=read16(root_ram,0x7a7);
  if (!rw || !rh || (uint64_t)rw*rh>0x3200) return;
  for (int sx=0;sx<view.width;++sx) {
    int wx=cx+sx-view.extra,wy=cy+y+1;
    /* Occlude both bubbles and actors, only on the blind side of the
     * intact wall. Never cover a playable view from the other direction. */
    unsigned wall=cx>=32*16-8 ? scenery_spike_wall(root_ram,wx,wy) : 0;
    if (wall && root_registers) {
      unsigned tile=room_block_tile(root_ram,wall,wx,wy);
      unsigned base=(root_registers->bgTileAdr&15)*4096;
      unsigned pixel=tile_pixel(root_vram,base+(tile&1023)*16,wx&7,wy&7,4);
      uint16_t solid=(uint16_t)(0xc000|(((tile>>10)&7)*16+pixel));
      row[sx]=colour(root_registers,root_palette,brightness,solid,0x500,
          in_window(root_registers,5,sx-view.extra,view.extra,wide));
      continue;
    }
    unsigned recipe=scenery_rock_fill(root_ram,SM_ROOM_RESIDENTS,wx,wy);
    /* Standalone widescreen only repairs empty margin pixels. The native
     * view and any authored scenery the regular composition drew keep priority. */
    if (!rooms && ((sx>=view.extra && sx<view.extra+256) ||
        ((row[sx]&0xffffff) && !recipe && !foreground_patterns[SM_ROOM_RESIDENTS]))) continue;
    unsigned required=~0u;
    if (wx>=0 && wy>=0 && wx<(int)rw*16 && wy<(int)rh*16 &&
        !recipe && !foreground_padding(root_ram,read16(root_ram,0x10002+2*((wy/16)*(int)rw+wx/16)))) continue;
    if (wx>=0 && wy>=0 && wx<(int)rw*16 && wy<(int)rh*16) required=SM_ROOM_RESIDENTS;
    bool authored=false;
    for (unsigned i=0;i<count;++i) {
      const SmRoomImage *image=&rooms->rooms[i];const SmRoomPlacement *p=&image->placement;
      if (wx<p->x || wy<p->y || wx>=p->x+p->width || wy>=p->y+p->height ||
          wx<p->left || wy<p->top || wx>=p->right || wy>=p->bottom) continue;
      unsigned tile=read16(image->ram,0x10002+2*(((wy-p->y)/16)*(p->width/16)+(wx-p->x)/16));
      if (!foreground_padding(image->ram,tile) && !scenery_rock_fill(image->ram,i,wx-p->x,wy-p->y)) { authored=true;break; }
      /* A connected allocation can overlap the active room's unused cells.
       * Its own padding is not authored scenery and must not replace the
       * active room's foreground with an unrelated room's wall texture. */
      if (required==~0u) required=i;
    }
    if (authored) continue;
    /* A station can sit in the blank cells of a larger room. The outer
     * wall still belongs to the station when the active room changes. */
    if (required==SM_ROOM_RESIDENTS) for (unsigned i=0;i<count;++i) {
      const SmRoomPlacement *p=&rooms->rooms[i].placement;
      if (foreground_bare_left[i] || foreground_styles[i]!=SM_FOREGROUND_SAVE || wy<p->y || wy>=p->y+p->height ||
          wx<p->left || wx>=p->right || wy<p->top || wy>=p->bottom) continue;
      if ((wx<p->x && p->x-wx<=view.extra) ||
          (wx>=p->x+p->width && wx-p->x-p->width<view.extra)) { required=i;break; }
    }
    unsigned block=0,distance=~0u,owner=SM_ROOM_RESIDENTS,candidate,cost;int lx=wx,ly=wy;
    bool texture=false,candidate_texture;
    if ((required==~0u || required==SM_ROOM_RESIDENTS) &&
        foreground_block(root_ram,SM_ROOM_RESIDENTS,wx,wy,&candidate,&cost,&candidate_texture)) {
      block=candidate;distance=cost;texture=candidate_texture;
    }
    for (unsigned i=0;i<count;++i) {
      if (required!=~0u && required!=i) continue;
      const SmRoomPlacement *p=&rooms->rooms[i].placement;
      if (wx<p->left || wx>=p->right || wy<p->top || wy>=p->bottom) continue;
      if (foreground_block(rooms->rooms[i].ram,i,wx-p->x,wy-p->y,&candidate,&cost,&candidate_texture) && cost<distance) {
        block=candidate;distance=cost;owner=i;lx=wx-p->x;ly=wy-p->y;texture=candidate_texture;
      }
    }
    if (!block) continue;
    const uint8_t *r=owner==SM_ROOM_RESIDENTS ? root_ram : rooms->rooms[owner].ram;
    if ((r[0x56]&7)==7 && read16(r,0x783)) continue;
    const uint16_t *vram=owner==SM_ROOM_RESIDENTS ? root_vram : private_vram[owner];
    const uint16_t *palette=owner==SM_ROOM_RESIDENTS ? root_palette : private_palettes[owner];
    SnesRenderRegisters p={0};
    if (owner==SM_ROOM_RESIDENTS && root_registers) p=*root_registers;
    else {
      p.screenEnabled[0]=r[0x69] ? r[0x69] : 19;p.screenEnabled[1]=r[0x6b];
      room_colour_math(&p,r,live_haze);
    }
    unsigned tile=room_block_tile(r,block,lx,ly),tx=(lx&7)^((tile&0x4000) ? 7 : 0),ty=(ly&7)^((tile&0x8000) ? 7 : 0);
    unsigned base=owner==SM_ROOM_RESIDENTS && root_registers ? (p.bgTileAdr&15)*4096 : (r[0x5d]&15)*4096;
    unsigned pixel=tile_pixel(vram,base+(tile&1023)*16,(int)tx,(int)ty,4);
    uint16_t backgrounds[3]={0},screens[2]={0x500,0x500};
    if (!texture) {
      /* Palette entry zero is the native room backdrop, including its fade.
       * Give this deliberate matte solid foreground ownership so transparent
       * decorative texels cannot reveal unrelated scenery behind the wall. */
      unsigned matte=foreground_mattes[owner];
      backgrounds[0]=(uint16_t)(0xc000|matte);pixel=1;
    } else if (pixel) backgrounds[0]=(uint16_t)(((tile&0x2000 ? 12 : 8)<<12)|(((tile>>10)&7)*16+pixel));
    /* A continued foreground solid still belongs under the active room's
     * other raster layers, including the moving liquid subscreen. */
    if (owner==SM_ROOM_RESIDENTS && root_backgrounds) {
      unsigned enabled=p.screenEnabled[0]|p.screenEnabled[1];
      for (unsigned layer=1; layer<3; ++layer) {
        if (!(enabled&(1u<<layer))) continue;
        /* A liquid stops at its room's bounds (background_pixel: beside the
         * room), above and below it too. */
        if (layer==2 && root_backgrounds[2].fx_room && (wy<0 || wy>=(int)rh*16)) {
          backgrounds[2]=(uint16_t)((root_backgrounds[2].low<<12)|(2<<8)|SM_PIXEL_OPAQUE_BLACK);
          continue;
        }
        int x=wx-root_backgrounds[0].world_x,y=wy-root_backgrounds[0].world_y;
        if (p.mosaic&(1u<<layer)) {
          int size=(p.mosaic>>4)+1;
          x-=((x%size)+size)%size;
          y-=y%size;
        }
        backgrounds[layer]=background_pixel(&root_backgrounds[layer],vram,x,y,true);
      }
    } else if (!pixel) {
      continue;
    }
    for (unsigned sub=0;sub<2;++sub) {
      for (unsigned layer=0;layer<3;++layer) {
        unsigned mask=1u<<layer;
        if ((p.screenEnabled[sub]&mask) && backgrounds[layer]>screens[sub] &&
            (!(p.screenWindowed[sub]&mask) || !in_window(&p,layer,sx-view.extra,view.extra,wide)))
          screens[sub]=backgrounds[layer];
      }
      if ((p.screenEnabled[sub]&16) && objects[sx]>screens[sub] &&
          (!(p.screenWindowed[sub]&16) || !in_window(&p,4,sx-view.extra,view.extra,wide))) screens[sub]=objects[sx];
    }
    if (wide->light && root_registers && sx-view.extra>=wide->left && sx-view.extra<=wide->right) {
      if (wide->blast && !(p.screenEnabled[0]&3) && (p.screenEnabled[1]&3) && screens[0]==0x500)
        screens[0]=screens[1];
      light_colour_math(&p,root_registers);
    }
    row[sx]=object_colour(&p,palette,root_palette,owner==SM_ROOM_RESIDENTS ? brightness : resident_brightness,screens[0],screens[1],
        in_window(&p,5,sx-view.extra,view.extra,wide),objects[sx],owners[sx]);
  }
}

/* Static scenery beyond these widened doorways does not activate
 * the adjoining room or alter the player's saved connected-room choice. */
static void scenery_portal_line(SmViewport view,int y,int cx,int cy,const uint8_t *ram,
    const SnesRenderRegisters *registers,const uint16_t *vram,const uint16_t *palette,const uint16_t *objects,
    const uint8_t *owners,const uint8_t brightness[32],const uint8_t fade[32],
    const SmRoomScene *rooms,uint32_t *row) {
  const SmSceneryPortal *policy=scenery_portal(ram);
  if (rooms || !policy || !view.extra || y<32 || !foreground_room_visible(ram)) return;
  unsigned n=0;const SmWorldDoor *doors=SmRoomPreviewDoors(policy->room,&n),*door=NULL;
  for (unsigned i=0;i<n;++i) if (doors[i].definition==policy->door &&
      doors[i].destination==policy->destination) { door=&doors[i];break; }
  if (!door || door->block_x<0 || door->block_y<0 || !door->reciprocal || (door->flags&0x80)) return;
  unsigned dir=door->direction&3,w=read16(ram,0x7a5),h=read16(ram,0x7a7);
  int bx=door->block_x,by=door->block_y;
  if (!w || !h || (uint64_t)w*h>0x3200 || (unsigned)bx>=w || (unsigned)by>=h) return;
  unsigned trigger=(unsigned)by*w+(unsigned)bx;
  if ((read16(ram,0x10002+2*trigger)>>12)!=9 || (ram[0x16402+trigger]&127)!=door->index) return;
  int along=dir<2 ? cy+y+1-by*16 : 0;
  if (!policy->surroundings && dir<2 && (along<0 || along>=64)) return;
  int ax=bx+(dir==0 ? -1 : dir==1 ? 1 : 0),ay=by+(dir==2 ? -1 : dir==3 ? 1 : 0);
  if (ax<0 || ay<0 || ax+(dir>=2 ? 3 : 0)>=(int)w || ay+(dir<2 ? 3 : 0)>=(int)h) return;
  uint16_t cap[4];
  for (unsigned i=0;i<4;++i) cap[i]=(uint16_t)read16(ram,0x10002+2*((unsigned)ay*w+(unsigned)ax+(dir<2 ? i*w : i)));
  for (unsigned i=0;i<SmRoomPreviewCount();++i) {
    SmRoomPlacement placement;
    if (!SmRoomPreviewPlacement(i,&placement) || placement.incoming!=policy->door || placement.room!=policy->destination) continue;
    for (int sx=0;sx<view.width;++sx) {
      int x=sx-view.extra,wx=cx+x,wy=cy+y+1;
      if (x>=0 && x<256) continue;
      if (!policy->surroundings && dir>=2 && (wx<bx*16 || wx>=(bx+4)*16)) continue;
      uint16_t color;unsigned priority;
      if (!SmRoomPreviewDoorPixelAt(i,wx,wy,cx,cy,cap,ram,&color,&priority)) continue;
      if (objects[sx] && (objects[sx]>>12)>priority) {
        row[sx]=object_colour(registers,palette,palette,brightness,objects[sx],0x500,false,objects[sx],owners[sx]);
      } else {
        uint16_t water;
        if (policy->surroundings && SmRoomPreviewWaterPixelAt(i,wx,wy,ram,vram,&water)) {
          unsigned mixed=0;
          for (unsigned shift=0;shift<15;shift+=5) {
            unsigned channel=((color>>shift)&31)+((water>>shift)&31);
            mixed|=(channel>31 ? 31 : channel)<<shift;
          }
          color=(uint16_t)mixed;
        }
        row[sx]=((uint32_t)brightness[fade[color&31]]<<16)|
            ((uint32_t)brightness[fade[(color>>5)&31]]<<8)|brightness[fade[(color>>10)&31]];
      }
    }
    break;
  }
}

#if SM_NATIVE_RASTER && SM_NATIVE_ROW_PLAN
#include "sm_row_plan.inc"
#endif

/* During native loading the PPU deliberately contains mixed room resources.
 * Keep its scrolling/body animation, but compose complete immutable canvases
 * instead of brightening those transient tilemaps and faded palettes. */
static void native_origin(const uint8_t *ram,const SmRoomScene *rooms,int *x,int *y) {
  *x=*y=0;
  /* The destination header precedes camera setup by several native phases.
   * Those frames still use the departing room's coordinates. */
  if (read16(ram,0x79b)==rooms->root || read16(ram,0x99c)<0xe3c0) return;
  for (unsigned i=0;i<rooms->count;++i) if (rooms->rooms[i].placement.room==read16(ram,0x79b)) {
    *x=rooms->rooms[i].placement.x;*y=rooms->rooms[i].placement.y;return;
  }
}
static void native_camera(const uint8_t *ram,const SmRoomScene *rooms,int *x,int *y) {
  native_origin(ram,rooms,x,y);
  const uint8_t *camera=read16(ram,0x99c)==0xe38e ? rooms->native_root.ram : ram;
  *x+=(int16_t)read16(camera,0x911);*y+=(int16_t)read16(camera,0x915);
}
static void native_body_origin(const uint8_t *ram,const SmRoomScene *rooms,int *x,int *y) {
  native_origin(ram,rooms,x,y);
  /* E3C0 can yield after rebasing Samus. Before that rebase, the old body
   * lies outside the destination camera's screen; afterwards it is local. */
  if (read16(ram,0x99c)==0xe3c0) {
    int sx=(int16_t)(uint16_t)(read16(ram,0xaf6)-read16(ram,0x911));
    int sy=(int16_t)(uint16_t)(read16(ram,0xafa)-read16(ram,0x915));
    if (sx < -32 || sx>288 || sy < -32 || sy>288) *x=*y=0;
  }
}
/* Timer OBJ belongs above the finished picture, including neighboring
 * rooms and the matte outside the shaft. Draw its actual 8x8 tiles once
 * using the raster palette, separate from all world-space clipping. */
static bool timer_row(const SmSourceFrame *f,SmViewport view,int y,uint32_t *row) {
  const SmRasterLine *l=&f->lines[y];
  if (!view.extra || y<32 || y>=56 || read16(f->ram,0x79f)!=6 ||
      !read16(f->ram,0x943) || !ceres_timer(l)) return false;
  SnesRenderRegisters p={0};
  memcpy(&p,l->registers,PPU_SAVESTATE_REGS_SIZE);
  if (p.inidisp&0x80) return false;
  unsigned base=(p.obsel&7)*8192+(((p.obsel>>3)&3)+1)*4096;
  uint8_t brightness[32];
  for (unsigned c=0;c<32;++c)
    brightness[c]=(uint8_t)(((c<<3)|(c>>2))*(p.inidisp&15)/15);
  p.cgwsel=p.cgadsub=0;
  for (int i=16;i>=0;--i) {
    unsigned pos=l->oam[i*2],tile=l->oam[i*2+1]&255;
    int dy=y-32-(int)(pos>>8)+(int)(l->oam[0]>>8);
    if (dy<0 || dy>=8) continue;
    int x=view.width-52+(int)(pos&255)-(int)(l->oam[0]&255);
    for (int dx=0;dx<8;++dx) {
      if (x+dx<0 || x+dx>=view.width) continue;
      unsigned pixel=tile_pixel(l->vram,base+tile*16,dx,dy,4);
      if (!pixel) continue;
      row[x+dx]=colour(&p,l->palette,brightness,(uint16_t)(0x400|128|5*16|pixel),0x500,false);
    }
  }
  return true;
}
static bool native_world(uint32_t *out,SmViewport view,bool hud_anchored,const SmSourceFrame *f,
    const SmSourceFrame *previous,const SmRoomScene *rooms,double alpha) {
  const SmRoomImage *root=&rooms->native_root;
  for (unsigned i=0;i<0x8000;++i) private_vram[SM_ROOM_RESIDENTS][i]=(uint16_t)read16(root->vram,2*i);
  for (unsigned i=0;i<256;++i) private_palettes[SM_ROOM_RESIDENTS][i]=(uint16_t)read16(root->ram,0xc000+2*i);
  int cx,cy;native_camera(f->ram,rooms,&cx,&cy);
  if (previous && previous->rooms && previous->rooms->native && previous->rooms->root==rooms->root && alpha<1) {
    int ox,oy;native_camera(previous->ram,previous->rooms,&ox,&oy);
    if (abs(ox-cx)<=32 && abs(oy-cy)<=32) { cx=lerp_pixel(ox,cx,alpha);cy=lerp_pixel(oy,cy,alpha); }
  }
  uint8_t brightness[32];for (unsigned i=0;i<32;++i) brightness[i]=(uint8_t)((i<<3)|(i>>2));
  for (unsigned y=0;y<224;++y) {
    uint32_t *row=out+y*view.width;
    if (y<30) {
      const uint32_t *native=f->stock+y*256;
      if (hud_anchored) {
        memcpy(row,native,80*sizeof(*row));memcpy(row+80+view.extra,native+80,128*sizeof(*row));
        memcpy(row+208+2*view.extra,native+208,48*sizeof(*row));
      } else memcpy(row+view.extra,native,256*sizeof(*row));
      ++render_stats.hud_lines;continue;
    }
    ++render_stats.custom_lines;
    uint16_t objects[SM_MAX_WIDTH],root_objects[SM_MAX_WIDTH],player[SM_MAX_WIDTH]={0};uint8_t owners[SM_MAX_WIDTH];
    world_objects(view,(int)y,cx,cy,rooms,NULL,1,read16(f->ram,0x93f)<=2,objects,owners);
    memset(root_objects,0,sizeof(root_objects));
    resident_objects(rooms,root,NULL,SM_ROOM_RESIDENTS,cx,cy,(int)y,view,1,true,read16(f->ram,0x93f)<=2,root_objects);
    for (int sx=0;sx<view.width;++sx) if (root_objects[sx] &&
        object_wins(root_objects[sx],rooms->root,objects[sx],owners[sx]<rooms->count ? rooms->rooms[owners[sx]].placement.room : 65536)) {
      objects[sx]=root_objects[sx];owners[sx]=SM_ROOM_RESIDENTS;
    }
    /* Samus uses her native map and graphics, with room-independent body
     * coordinates. She remains visible while terrain VRAM is being replaced. */
    const uint8_t *body=f->object_state_valid ? f->object_ram : root->ram;
    int bx,by;native_body_origin(body,rooms,&bx,&by);
    /* Native loading freezes the last emitted spritemap coordinates. Their
     * bias belongs to the departing pose, not the moving camera/body. */
    int gx=(int16_t)(uint16_t)(read16(root->ram,0xb04)-read16(root->ram,0xaf6)+read16(root->ram,0x911));
    int gy=(int16_t)(uint16_t)(read16(root->ram,0xb06)-read16(root->ram,0xafa)+read16(root->ram,0x915));
    if (abs(gx)>64 || abs(gy)>64) { gx=0;gy=-1; }
    bx+=(int16_t)read16(body,0xaf6)-cx+gx;by+=(int16_t)read16(body,0xafa)-cy+gy;
    SnesRenderRegisters obj={0};obj.obsel=body[0x52];
    for (unsigned half=2;half-- >0;) {
      unsigned index=read16(body,0xac8+2*half);
      if (index>0x7fff || (half && !index)) continue;
      const uint8_t *map=rom_bytes(0x92,0x808d+2*index,2);
      if (map) enemy_map_pixels(&f->lines[y],&obj,0x92,read16(map,0),bx,by,0,0,(int)y,view,player,true,NULL);
    }
    if (f->object_state_valid) {
      SmRasterLine cannon=f->lines[y];uint16_t gun[SM_MAX_WIDTH];
      for (unsigned slot=0;slot<128;++slot) {
        unsigned high=cannon.high_oam[slot/4]>>((slot%4)*2);
        if (!samus_cannon_piece(f,cannon.oam[2*slot],cannon.oam[2*slot+1],high)) {
          cannon.oam[2*slot]=0xf000;
          cannon.high_oam[slot/4]&=(uint8_t)~(3u<<((slot%4)*2));
        }
      }
      int ox,oy;native_body_origin(body,rooms,&ox,&oy);
      SmViewport shifted=view;shifted.extra+=ox+(int16_t)read16(body,0x911)-cx;
      sprites(&obj,&cannon,(int)y-oy-(int16_t)read16(body,0x915)+cy,shifted,gun,f,NULL,1,false,false);
      for (int sx=0;sx<view.width;++sx) if (gun[sx]>=player[sx]) player[sx]=gun[sx];
    }
    for (int sx=0;sx<view.width;++sx) {
      const SmRoomImage *image=NULL;unsigned owner=SM_ROOM_RESIDENTS;uint16_t layers[3];
      int wx=cx+sx-view.extra,wy=cy+(int)y+1;
      /* The same choice as neighboring_scenery's, nearest room first. */
      unsigned over=rooms->count;SmRoomCover shown=SM_COVER_NONE;
      if (room_rock[SM_ROOM_RESIDENTS].any) for (unsigned i=0;i<rooms->count;++i) {
        SmRoomCover cover=neighbor_cover(rooms,i,wx,wy);
        if (cover<shown && neighbor_shown(rooms,wx,wy,cover)) { over=i;shown=cover; }
      }
      if (over<rooms->count && SmRoomSceneSample(&rooms->rooms[over],wx,wy,cx,cy,layers,private_vram[SM_ROOM_RESIDENTS])) {
        image=&rooms->rooms[over];owner=over;
      } else if (SmRoomSceneSample(root,wx,wy,cx,cy,layers,NULL)) image=root;
      for (unsigned i=0;!image && i<rooms->count;++i) if (SmRoomSceneSample(&rooms->rooms[i],wx,wy,cx,cy,layers,private_vram[SM_ROOM_RESIDENTS])) {
        image=&rooms->rooms[i];owner=i;break;
      }
      if (!image) continue;
      const uint8_t *r=image->ram;SnesRenderRegisters p={0};
      if ((r[0x56]&7)==7 && read16(r,0x783)) {
        int16_t matrix[8];for (unsigned j=0;j<6;++j) matrix[j]=(int16_t)read16(r,0x78+2*j);
        matrix[6]=(int16_t)(cx-image->placement.x);matrix[7]=(int16_t)(cy-image->placement.y);
        SmMode7Line shaft=SmMode7Transform(matrix,r[0x5f],y+1);
        unsigned pixel=SmMode7Sample(&shaft,private_vram[owner],sx-view.extra);
        layers[0]=pixel ? (uint16_t)(0x5000|pixel) : 0;layers[1]=layers[2]=0;
      }
      p.cgwsel=r[0x6e];p.cgadsub=r[0x71];p.fixedColor=(r[0x74]&31)|(r[0x75]&31)<<5|(r[0x76]&31)<<10;
      unsigned tm=r[0x69] ? r[0x69] : 19,ts=r[0x6b];uint16_t screens[2]={0x500,0x500};
      for (unsigned layer=0;layer<3;++layer) {
        if ((tm&(1u<<layer)) && layers[layer]>screens[0]) screens[0]=layers[layer];
        if ((ts&(1u<<layer)) && layers[layer]>screens[1]) screens[1]=layers[layer];
      }
      uint16_t object=objects[sx];unsigned palette=owners[sx];
      if (player[sx] && player[sx]>=object) { object=player[sx];palette=SM_ROOM_RESIDENTS; }
      if (sight_mask_enabled) {
        sight_mask_width = view.width;
        sight_mask[y * SM_MAX_WIDTH + sx] = object != 0;
      }
      if ((tm&16) && object>screens[0]) screens[0]=object;
      if ((ts&16) && object>screens[1]) screens[1]=object;
      row[sx]=object_colour(&p,private_palettes[owner],private_palettes[SM_ROOM_RESIDENTS],brightness,
          screens[0],screens[1],false,object,palette);
      if (player[sx] && player[sx]>=objects[sx]) { objects[sx]=player[sx];owners[sx]=SM_ROOM_RESIDENTS; }
    }
    continue_foreground(view,(int)y,cx,cy,root->ram,private_vram[SM_ROOM_RESIDENTS],private_palettes[SM_ROOM_RESIDENTS],
        NULL,NULL,objects,owners,brightness,brightness,row,rooms,NULL,NULL);
  }
  return true;
}

bool SmRendererDraw(uint32_t *out, SmViewport viewport, bool hud_anchored, double alpha) {
  sight_mask_width = 0;
  if (sight_mask_enabled) memset(sight_mask, 0, sizeof(sight_mask));
  SnesHdFrameDestroy(hd_frame); hd_frame = NULL;
  memset(grapple_motion, 0, sizeof(grapple_motion));
  memset(&render_stats, 0, sizeof(render_stats));
  const SmSourceFrame *f = &frames[current];
  const SmSourceFrame *previous = &frames[current ^ 1];
  if (!isfinite(alpha)) alpha = 1;
  if (alpha < 0) alpha = 0;
  if (alpha > 1) alpha = 1;
  if (!continuous_frames(previous, f)) previous = NULL;
  if (!f->valid || !out || viewport.width < 256 || viewport.width > SM_MAX_WIDTH ||
      viewport.extra < 0 || viewport.width != 256 + 2 * viewport.extra) return false;
  memset(out, 0, (size_t)viewport.width * 224 * sizeof(*out));
  unsigned state = read16(f->ram, 0x998);
  bool framed=scenery_native_frame(f->ram);
  /* Keep the composed lab view in standalone widescreen. Connected
   * rooms can show the real staircase throughout the encounter. */
  if (framed && state==8 && f->rooms) {
    for (unsigned i=0; i<f->rooms->count; ++i)
      if (SmRoomIs(f->rooms->rooms[i].placement.room,SM_ROLE_CERES_STAIRS)) framed=false;
  }
  if (framed) hud_anchored=false;
  bool room = room_state(state);
  bool ceres=read16(f->ram,0x79f)==6;
  unsigned phase=read16(f->ram,0xfb2);
  bool dissolving=viewport.extra && SmRoomIs(read16(f->ram,0x79b),SM_ROLE_PHANTOON) &&
      (phase==0xda51 || phase==0xda86 || phase==0xdad7);
  unsigned fx_type=read16(f->ram,0x196e);
  /* Connecting Ceres rooms can install the same haze with no FX header. */
  bool ceres_haze=ceres && state==8 && (read16(f->ram,0x1986)==0x2c ||
      (f->rooms && SmRoomIs(read16(f->ram,0x79b),SM_ROLE_CERES_LAB)));
  const SmRoomScene *rooms=f->rooms && (f->rooms->native || f->rooms->root==read16(f->ram,0x79b)) ? f->rooms : NULL;
  /* The death sequence takes over the entire palette, tilemap and OBJ list.
   * The last connected scene is frozen at the live gameplay frame. */
  if (state>=20 && state<=26) rooms=NULL;
  const SmRoomScene *old_rooms=previous && previous->rooms && rooms && previous->rooms->root==rooms->root ? previous->rooms : NULL;
  int camera_dx, camera_dy;
  room_camera_offset(rooms, old_rooms, alpha, &camera_dx, &camera_dy);
  bool displaced=camera_dx || camera_dy;
  if (rooms) for (unsigned i=0; i<rooms->count; ++i) {
    for (unsigned j=0; j<0x8000; ++j) private_vram[i][j]=(uint16_t)read16(rooms->rooms[i].vram,2*j);
    const uint8_t *adjacent=rooms->rooms[i].ram;
    for (unsigned j=0; j<256; ++j) private_palettes[i][j]=(uint16_t)read16(adjacent,0xc000+2*j);
    /* Phantoon restores the ship palette gradually before the power bit
     * swaps the actual rooms and their actors. Only rows 4 and 5 differ
     * between the two ship sets. Share the live fade, not an early victory. */
    if (SmRoomIs(rooms->root,SM_ROLE_PHANTOON) && read16(f->ram,0xf78)==0xe4bf &&
        read16(f->ram,0xfb2)==0xdb3d && !read16(f->ram,0xfb0) &&
        read16(adjacent,0x7bb)==0xcc81) {
      for (unsigned j=65;j<95;++j) if ((j&15)!=0 && (j&15)!=15)
        private_palettes[i][j]=(uint16_t)read16(f->ram,0xc000+2*j);
    }
  }
  if (rooms || (foreground_room_visible(f->ram) && viewport.extra)) prepare_foreground(f,rooms);
  if (rooms && rooms->native) {
#if SM_NATIVE_RASTER
    if (!materialize_stock(f)) return false;
#endif
    bool result=native_world(out,viewport,hud_anchored,f,previous,rooms,alpha);
    if (result && ceres) for (int y=32;y<56;++y) timer_row(f,viewport,y,out+y*viewport.width);
    if (scenery_native_frame(rooms->native_root.ram))
      for (unsigned y=0;y<224;++y) scenery_frame_row(out+y*viewport.width,viewport);
    return result;
  }
  /* The verified pre-NMI producer owns the displayed palette; pending guest
   * RAM can already contain the following fade step. */
  const uint8_t *preview_state=f->object_state_valid ? f->object_ram : f->ram;
  uint8_t preview_colors[32];native_preview_fade(preview_state,rooms,preview_colors);
  const uint8_t *door_flags=rom_bytes(0x83,read16(preview_state,0x78d)+2,1);
  bool lift_fade=state==11 && door_flags && (*door_flags&0x80) && preview_colors[31]<31;
  bool escape_edge=ceres && state==8 && SmRoomIs(read16(f->ram,0x79b),SM_ROLE_CERES_STAIRS) &&
      read16(f->ram,0x93f)>=2 && viewport.extra;
  if (room && viewport.extra && (rooms || scenery_portal(f->ram)))
    SmRoomPreviewPrepare(f->ram, (int16_t)read16(f->ram, 0x911)-viewport.extra-32,
        (int16_t)read16(f->ram, 0x915)-32,
        (int16_t)read16(f->ram, 0x911)+256+viewport.extra+32,
        (int16_t)read16(f->ram, 0x915)+256);
  /* $8B:C7CA parks the Mode-7 ship outside the native view while the planet
   * title/stars (OBJ) play. $8B:C9C7 starts its authored approach by changing
   * the cinematic function from nullsub_120 to $C9F9. Extra background pixels
   * before that trigger expose the parked ship. Keep the hardware center and
   * all cinematic OAM, and admit margins when the approach really starts. */
  bool parked_intro_ship = state == 34 && read16(f->ram, 0x1f51) == 0xa38f;
  bool space_sky=state==34 && viewport.extra && cinematic_space_scene(f->ram);
  bool hd_rows[224] = {false};
  bool hd_ok = true;
  if (hd_enabled && room) {
    for (unsigned y = 0; y < 224; ++y) {
      SnesRenderRegisters p;
      memcpy(&p, f->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      if ((p.bgmode & 7) == 7 && !(p.inidisp & 128) &&
          !(p.setini & (64 | 8 | 1)) && !(p.cgwsel & 1) &&
          !((p.mosaic & 1) && (p.mosaic >> 4))) {
        hd_frame = SnesHdFrameCreate((unsigned)viewport.width, 224); break;
      }
    }
  }
  const uint16_t *hd_vram[224]; int hd_source[224]; unsigned hd_sources = 0;
  uint8_t padding_screens[256] = {0};
  uint16_t padding_fill[256] = {0};
  if (room && (viewport.extra || displaced)) room_padding_screens(f->ram, padding_screens, padding_fill);
  SmBg2Object bg2 = bg2_object(f, previous, alpha);
  int camera_x = (int16_t)read16(f->ram, 0x911);
  int camera_y = (int16_t)read16(f->ram, 0x915);
  if (previous && alpha < 1) {
    camera_x = lerp_pixel((int16_t)read16(previous->ram, 0x911), camera_x, alpha);
    camera_y = lerp_pixel((int16_t)read16(previous->ram, 0x915), camera_y, alpha);
  }
  uint16_t objects[SM_MAX_WIDTH];
  uint8_t mode7_pixels[SM_MAX_WIDTH];
  SmWideWindow wide_windows[224];
  power_bomb_windows(f, wide_windows);
  /* The stock window follows the native camera. During a handoff that
   * camera jumps to the next screen while the displayed camera eases.
   * Move the full window with the world, including its native portion. */
  if (displaced && viewport.extra) {
    SmWideWindow native[224];
    memcpy(native,wide_windows,sizeof(native));
    for (int y=30; y<224; ++y) {
      int sy=y+camera_dy;
      wide_windows[y]=sy>=30 && sy<224 ? native[sy] : (SmWideWindow){0};
      if (!wide_windows[y].valid) continue;
      wide_windows[y].left-=camera_dx;
      wide_windows[y].right-=camera_dx;
      wide_windows[y].project_center=true;
    }
  }
  bool power_bomb = false;
  for (unsigned y = 0; y < 224; ++y) power_bomb |= wide_windows[y].valid;
  bool suit = !power_bomb && suit_windows(f, wide_windows, viewport.extra);
  bool xray = !suit && xray_windows(f, wide_windows);
  bool eye_beam = !suit && !xray && !power_bomb && eye_beam_windows(f, wide_windows);
  bool mother_brain = !suit && !xray && !power_bomb && !eye_beam && mother_brain_windows(f, wide_windows);
  bool xray_reveal = xray && SmRendererXrayBlocks(f->ram, xray_blocks);
  SmGrapplePiece grapple[17];
  bool grapple_recover_native[17] = {false};
  SmProjectilePose flare;
  bool has_flare = grapple_flare_pose(f, &flare);
  if (has_flare) {
    const SmRasterLine *line = &f->lines[64];
    for (unsigned slot = 0; slot < 128; ++slot) {
      int actual_x;
      if (map_piece(flare.bank, flare.map, flare.x, flare.y, 0, 0,
                    line->oam[slot * 2], line->oam[slot * 2 + 1],
                    (line->high_oam[slot / 4] >> (2 * (slot & 3))) & 3, &actual_x))
        ++render_stats.grapple_flare_native_matches;
    }
    has_flare = render_stats.grapple_flare_native_matches != 0;
  }
  int flare_dx, flare_dy;
  if (has_flare && alpha < 1 && scene_motion(f, previous, SM_SCENE_FLARE, &flare_dx, &flare_dy)) {
    flare.x = lerp_pixel(flare.x + flare_dx, flare.x, alpha);
    flare.y = lerp_pixel(flare.y + flare_dy, flare.y, alpha);
  }
  unsigned grapple_count = f->object_state_valid ? SmRendererGrapplePieces(f->object_ram, grapple) : 0;
  for (unsigned i = 0; i < grapple_count; ++i) {
    if (grapple[i].x < 0 || grapple[i].x >= 256 || grapple[i].y < 0 || grapple[i].y >= 256) continue;
    bool matched = false;
    const SmRasterLine *line = &f->lines[64];
    for (unsigned slot = 0; slot < 128; ++slot)
      if (line->oam[slot * 2] == (unsigned)(grapple[i].x | (grapple[i].y << 8)) &&
          line->oam[slot * 2 + 1] == grapple[i].attr &&
          !((line->high_oam[slot / 4] >> (2 * (slot & 3))) & 3)) matched = true;
    if (!matched) { grapple_count = 0; break; }
    ++render_stats.grapple_native_matches;
  }
  if (grapple_count && previous && previous->object_state_valid && alpha < 1 &&
      read16(f->object_ram, 0xd32) == read16(previous->object_ram, 0xd32) &&
      f->object_ram[0xa1e] == previous->object_ram[0xa1e]) {
    bool continuous = true;
    const unsigned coordinates[] = {0xd08,0xd0c,0xd1a,0xd1c};
    for (unsigned i = 0; i < 4; ++i)
      if (abs((int)read16(f->object_ram, coordinates[i]) - (int)read16(previous->object_ram, coordinates[i])) > 32)
        continuous = false;
    SmGrapplePiece before[17];
    unsigned old_count = continuous ? SmRendererGrapplePieces(previous->object_ram, before) : 0;
    int origin_dx = old_count ? before[0].x - grapple[0].x : 0;
    int origin_dy = old_count ? before[0].y - grapple[0].y : 0;
    for (unsigned i = 0; old_count && i < grapple_count; ++i) {
      unsigned old_index = grapple[i].endpoint ? old_count - 1 : i;
      bool new_segment = old_index >= old_count || before[old_index].endpoint != grapple[i].endpoint;
      if (new_segment && grapple[i].endpoint) continue;
      /* Newly emitted segments have no previous piece. Move their current
       * geometry with the beam origin instead of leaving a translation gap. */
      int dx = new_segment ? origin_dx : before[old_index].x - grapple[i].x;
      int dy = new_segment ? origin_dy : before[old_index].y - grapple[i].y;
      if (abs(dx) > 32 || abs(dy) > 32 || (!dx && !dy)) continue;
      grapple_recover_native[i] = grapple[i].x < 0 || grapple[i].x >= 256 ||
                                  grapple[i].y < 0 || grapple[i].y >= 256;
      const SmRasterLine *line = &f->lines[64];
      for (unsigned slot = 0; slot < 128; ++slot) {
        unsigned position = line->oam[slot * 2], attr = line->oam[slot * 2 + 1];
        unsigned high = (line->high_oam[slot / 4] >> (2 * (slot & 3))) & 3;
        if (grapple[i].x >= 0 && grapple[i].x < 256 && grapple[i].y >= 0 && grapple[i].y < 256 &&
            !high && position == (unsigned)(grapple[i].x | (grapple[i].y << 8)) && attr == grapple[i].attr) {
          grapple_motion[slot].position = position; grapple_motion[slot].attr = attr;
          grapple_motion[slot].high = high; grapple_motion[slot].dx = dx;
          grapple_motion[slot].dy = dy; grapple_motion[slot].valid = true;
        }
      }
      grapple[i].x = lerp_pixel(grapple[i].x + dx, grapple[i].x, alpha);
      grapple[i].y = lerp_pixel(grapple[i].y + dy, grapple[i].y, alpha);
      ++render_stats.grapple_interpolated_pieces;
    }
  }
  if (xray_reveal) {
    const char *report_path = getenv("SM_XRAY_TILE_REPORT");
    FILE *report = report_path ? fopen(report_path, "w") : NULL;
    if (report) fputs("world_x,world_y,quadrant,block,expected,actual,bg1_backup,base_room\n", report);
    unsigned w = read16(f->ram, 0x7a5), h = read16(f->ram, 0x7a7);
    unsigned bx = read16(f->ram, 0x911) / 16, by = read16(f->ram, 0x915) / 16;
    for (unsigned y = 0; y < 16 && by + y < h; ++y)
      for (unsigned x = 0; x < 16 && bx + x < w; ++x)
        for (unsigned q = 0; q < 4; ++q) {
          unsigned expected = xray_entry(f->ram, xray_blocks[(by + y) * w + bx + x], q);
          unsigned actual = read16(f->ram, 0x4000 + y * 128 + x * 4 + (q & 1) * 2 + (q >> 1) * 64);
          if (report) {
            unsigned tx = (((read16(f->ram, 0x911) + read16(f->ram, 0x91d)) & ~15u) / 8 + 2 * x + (q & 1)) & 63;
            unsigned ty = (((read16(f->ram, 0x915) + read16(f->ram, 0x91f)) & ~15u) / 8 + 2 * y + (q >> 1)) & 31;
            unsigned backup = read16(f->ram, 0x6000 + 2 * ((tx & 31) + ty * 32 + ((tx & 32) ? 1024 : 0)));
            uint16_t base = 0;
            SmRendererRoomTile(f->ram, (int)((bx + x) * 16 + (q & 1) * 8),
                               (int)((by + y) * 16 + (q >> 1) * 8), &base);
            fprintf(report, "%u,%u,%u,%04x,%04x,%04x,%04x,%04x\n", bx + x, by + y, q,
                    xray_blocks[(by + y) * w + bx + x], expected, actual, backup, base);
          }
          ++render_stats.xray_tiles_compared;
          if (expected != actual) ++render_stats.xray_tiles_differ;
        }
    if (report) fclose(report);
  }
  for (int y = 0; y < 224; ++y) {
    const SmRasterLine *l = &f->lines[y];
    memcpy(&scanout, l->registers, PPU_SAVESTATE_REGS_SIZE);
    /* Classify actual raster ownership before interpolation can round a
     * changed liquid/message scroll back to the HUD's zero scroll. */
    bool hud_tail = room && hud_tail_line(f, y, &scanout);
    bool anchor_tail = hud_tail && hud_anchored && viewport.extra;
    if (hud_tail) scanout.hScroll[2] = 0;
    /* The native escape haze changes its COLDATA channel ($88:DE10
     * versus $88:DE15) at the next load. A connected lab still has the
     * blue list when the countdown starts. Use its exact gradient on
     * red across both rooms until the stairs load their own red list. */
    bool alarm=ceres_haze && rooms && read16(f->ram,0x93f)>=2 &&
        SmRoomIs(rooms->root,SM_ROLE_CERES_LAB) && y>=30 &&
        (scanout.fixedColor&0x7c00) && !(scanout.fixedColor&0x3ff);
    if (alarm) scanout.fixedColor>>=10;
    uint8_t brightness[32];
    for (unsigned c = 0; c < 32; ++c)
      brightness[c] = (uint8_t)(((c << 3) | (c >> 2)) * (scanout.inidisp & 15) / 15);
    uint8_t preview_brightness[32];
    for (unsigned c=0;c<32;++c) preview_brightness[c]=brightness[preview_colors[c]];
    /* The IRQ status band is an opaque screen-space composite. Moving its
     * three column groups together retains HUD OBJ icons, palette effects
     * and energy digits without moving similarly shaped world sprites. */
    if (room && y < 32 && scanout.screenEnabled[0] == 4 &&
        scanout.cgadsub == 0 && scanout.cgwsel == 0) {
      ++render_stats.hud_lines;
      uint32_t *row = out + y * viewport.width;
      const uint32_t *native = f->stock + y * 256;
      if (hud_anchored) {
        memcpy(row, native, 80 * sizeof(*row));
        memcpy(row + 80 + viewport.extra, native + 80, 128 * sizeof(*row));
        memcpy(row + 208 + 2 * viewport.extra, native + 208, 48 * sizeof(*row));
      } else {
        memcpy(row + viewport.extra, native, 256 * sizeof(*row));
      }
      continue;
    }
    /* The elevator fade intentionally skips the HUD palette. The
     * gameplay hatch borrows its second bank, so transform only that
     * bank below the status IRQ. Other tiles are faded by the game. */
    SmRasterLine faded;
    if (lift_fade && y>=30) {
      faded=*l;
      for (unsigned i=16;i<32;++i) {
        unsigned rgb=l->palette[i];
        faded.palette[i]=(uint16_t)(preview_colors[rgb&31] |
            preview_colors[(rgb>>5)&31]<<5 | preview_colors[(rgb>>10)&31]<<10);
      }
      l=&faded;
    }
    int mode = scanout.bgmode & 7;
    if (!room || (mode != 1 && mode != 7)) {
      ++render_stats.stock_lines;
      memcpy(out + y * viewport.width + viewport.extra,
             f->stock + y * 256, 256 * sizeof(*out));
      uint32_t *row=out+y*viewport.width;
      if (state==1) lab_sides(row,viewport,l,&scanout,brightness,y);
      else menu_sides(row,viewport,f->ram,y,&scanout);
      /* The first 31 frames of the Ceres flight fade the fixed colour
       * behind the moving stars. Composite that same backdrop in the
       * margins, including rows with no objects at all. */
      if (state==30 && viewport.extra && read16(f->ram,0x1f51)==0xbfda &&
          !(scanout.inidisp&128) && (scanout.cgadsub&0x20)) {
        uint32_t sky=colour(&scanout,l->palette,brightness,0x500,0x500,false);
        for (int x=0; x<viewport.extra; ++x) row[x]=row[x+256+viewport.extra]=sky;
      }
      if (state==30 && viewport.extra && cinematic_space_scene(f->ram) &&
          !(scanout.inidisp&128) && (scanout.screenEnabled[0]&16)) {
        uint16_t field[SM_MAX_WIDTH]={0};
        cinematic_objects(f,l,&scanout,y,viewport,field);
        for (int sx=0;sx<viewport.width;++sx)
          if (field[sx]) row[sx]=colour(&scanout,l->palette,brightness,field[sx],0x500,false);
      }
      continue;
    }
    ++render_stats.custom_lines;
    if (mode == 7) ++render_stats.mode7_lines;
    /* The shaft's affine scene already owns the whole row. A neighboring
     * room drawn in unrotated coordinates can cover its lit terrain. */
    const SmRoomScene *row_rooms=ceres && mode==7 && fx_type==0x2a &&
        (state!=8 || read16(f->ram,0x93f)) ? NULL : rooms;
    bool fog=fx_type==12 && mode==1 && !hud_tail;
    const SnesRenderRegisters *live_haze=(ceres_haze || fog) && mode==1 && !hud_tail ? &scanout : NULL;
    if (wide_windows[y].valid) {
      if (xray) ++render_stats.xray_lines;
      else if (eye_beam) ++render_stats.eye_beam_lines;
      else if (mother_brain) ++render_stats.mother_brain_lines;
      else if (power_bomb) ++render_stats.power_bomb_lines;
    }
    if (scanout.inidisp & 128) continue;
#if SM_NATIVE_RASTER
    int wl[2] = {scanout.window1left == 0 ? -viewport.extra : scanout.window1left,
                 scanout.window2left == 0 ? -viewport.extra : scanout.window2left};
    int wr[2] = {scanout.window1right == 255 ? 255 + viewport.extra : scanout.window1right,
                 scanout.window2right == 255 ? 255 + viewport.extra : scanout.window2right};
    SnesRenderWindowPlan native_windows = SnesRenderRegistersWindows(&scanout, wl[0], wr[0], wl[1], wr[1]);
    if (wide_windows[y].valid) {
      unsigned which = !wide_windows[y].first;
      wl[which] = wide_windows[y].left; wr[which] = wide_windows[y].right;
    }
    SnesRenderWindowPlan margin_windows = SnesRenderRegistersWindows(&scanout, wl[0], wr[0], wl[1], wr[1]);
    if (viewport.extra && wide_windows[y].project_center)
      native_windows = margin_windows;
#endif
    int mode7_y = y + 1;
    int mode7_size = (scanout.mosaic >> 4) + 1;
    /* Mode 7 quantizes screen coordinates before the affine transform and
     * flips. BG1 controls vertical mosaic for the shared Mode 7 source. */
    if (scanout.mosaic & 1) mode7_y -= mode7_y % mode7_size;
    SmMode7Line transform = SmMode7Transform(scanout.m7matrix, scanout.m7sel, mode7_y);
    if (mode == 7 && previous && alpha < 1) {
      SnesRenderRegisters old;
      memcpy(&old, previous->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      if ((old.bgmode & 7) == 7 && old.mosaic == scanout.mosaic)
        transform = SmMode7Interpolate(
            SmMode7Transform(old.m7matrix, old.m7sel, mode7_y), transform, alpha);
    }
    if (mode==7 && rooms && y>=30 && !hud_tail) {
      int vertical=scanout.m7sel&2 ? -camera_dy : camera_dy;
      transform.origin_x+=camera_dx*transform.step_x+vertical*scanout.m7matrix[1];
      transform.origin_y+=camera_dx*transform.step_y+vertical*scanout.m7matrix[3];
    }
    SmBg2Object line_bg2 = bg2;
    line_bg2.parked = scanout.hScroll[1] == 256;
    /* Interpolate raster scroll registers, not the final composed image.
     * Layout/mode changes and large jumps snap to the current frame. */
    if (previous && alpha < 1) {
      SnesRenderRegisters old;
      memcpy(&old, previous->lines[y].registers, PPU_SAVESTATE_REGS_SIZE);
      line_bg2.parked |= old.hScroll[1] == 256;
      if (old.bgmode == scanout.bgmode && old.bgTileAdr == scanout.bgTileAdr &&
          !memcmp(old.bgXsc, scanout.bgXsc, sizeof(old.bgXsc))) {
        for (int layer = 0; layer < (mode == 7 ? 0 : 3); ++layer) {
          if (layer == 2 && hud_tail) continue;
          unsigned size = (scanout.bgmode >> layer) & 0x10 ? 16 : 8;
          int dx = background_scroll_delta((int)old.hScroll[layer] - scanout.hScroll[layer],
                                            scanout.bgXsc[layer], size, false);
          int dy = background_scroll_delta((int)old.vScroll[layer] - scanout.vScroll[layer],
                                            scanout.bgXsc[layer], size, true);
          if (layer == 0 && ((dx && abs(dx) <= 32) || (dy && abs(dy) <= 32)))
            ++render_stats.interpolated_scroll_lines;
          if (abs(dx) <= 32)
            scanout.hScroll[layer] = (uint16_t)(scanout.hScroll[layer] + lerp_pixel(dx, 0, alpha));
          if (abs(dy) <= 32)
            scanout.vScroll[layer] = (uint16_t)(scanout.vScroll[layer] + lerp_pixel(dy, 0, alpha));
        }
      }
    }
    SmBackgroundLine background_lines[3];
    if (mode == 1)
      for (unsigned layer = 0; layer < 3; ++layer)
        background_lines[layer] = background_line(&scanout, f->ram, layer, line_bg2);
    /* Death switches the world layers off and fades the backdrop
     * itself. Its extent is the display, even outside the last room. */
    if (mode==1 && state>=20 && state<=25) {
      background_lines[0].room_width=0;
      background_lines[0].room=NULL;
    }
    if (mode == 1) {
      background_lines[0].padding_fill = padding_fill;
      background_lines[0].padding_screens = padding_screens;
    }
    if (anchor_tail) background_lines[2].hud_extra = viewport.extra;
    if (xray_reveal && mode == 1 && scanout.bgXsc[1] == 0x49 && scanout.windowsel == 0x8008c8) {
      background_lines[1].room = f->ram;
      background_lines[1].revealed = xray_blocks;
      background_lines[1].world_x = ((int)read16(f->ram, 0x911) & ~15) + (scanout.hScroll[1] & 15);
      background_lines[1].world_y = ((int)read16(f->ram, 0x915) & ~15) + (scanout.vScroll[1] & 15);
    }
    unsigned enabled=scanout.screenEnabled[0] | scanout.screenEnabled[1];
    int matte_x=mode==1 && (enabled&1) ? background_lines[0].world_x : camera_x;
    int matte_y=mode==1 && (enabled&1) ? background_lines[0].world_y : camera_y;
    if ((mode==1 || mode==7) && y>=30 && !hud_tail) { matte_x+=camera_dx;matte_y+=camera_dy; }
    if (mode==1) {
      /* The displaced sample already includes the doorway offsets. */
      background_lines[2].camera_x=matte_x-camera_dx;
      background_lines[2].camera_y=matte_y-camera_dy;
    }
    /* Move each scroll plane at its own rate during camera easing. The
     * resident sampler uses the same clamped camera at the door plane. */
    int bg2_dx=camera_dx,bg2_dy=camera_dy;
    if (displaced && mode==1 && !hud_tail && !xray_reveal && !bg2.valid) {
      int w=(int)read16(f->ram,0x7a5)*16,h=(int)read16(f->ram,0x7a7)*16;
      int cx=(int16_t)read16(f->ram,0x911),cy=(int16_t)read16(f->ram,0x915);
      int vx=cx+camera_dx,vy=cy+camera_dy;
      int ax=vx<0 ? 0 : vx>w-256 ? w-256 : vx;
      int ay=vy<0 ? 0 : vy>h-224 ? h-224 : vy;
      int rx=f->ram[0x91b],ry=f->ram[0x91c];
      if (w>=256 && rx) bg2_dx=vx-ax+ax*(rx&254)/256-cx*(rx&254)/256;
      if (h>=224 && ry) bg2_dy=vy-ay+ay*(ry&254)/256-cy*(ry&254)/256;
    }
    uint16_t foreign_objects[SM_MAX_WIDTH];uint8_t foreign_owners[SM_MAX_WIDTH],object_owners[SM_MAX_WIDTH];
    memset(object_owners,255,(size_t)viewport.width);
    world_objects(viewport,y,matte_x,matte_y,(mode==1 || mode==7) && !hud_tail ? row_rooms : NULL,
        old_rooms,alpha,read16(f->ram,0x93f)<=2,foreign_objects,foreign_owners);
    bool reuse_center = false;
    /* BG1 can resume underneath the last HUD line, before scanline 32.
     * Match background_pixel even on those first visible rows. */
    bool hatch_line=mode==1 && (enabled&1) && background_lines[0].room &&
        scenery_hatch_line(f->ram,matte_y+y+1);
#if SM_NATIVE_RASTER && SM_NATIVE_CENTER_REUSE
    bool foreign_center=false;
    for (int sx=viewport.extra; sx<viewport.extra+256; ++sx) if (foreign_objects[sx]) { foreign_center=true;break; }
    reuse_center = !alarm && !hatch_line && !(rooms && rooms->ownership) && !foreign_center && !displaced && mode == 1 && alpha >= 1 && native_centers[current][y] && !hud_tail &&
        !(viewport.extra && wide_windows[y].project_center);
    if (reuse_center) ++render_stats.native_center_lines;
#endif
    if (mode==1 && (enabled&1) && y>=47 && y<103 && SmRoomIs(read16(f->ram,0x79b),SM_ROLE_CERES_LAB) &&
        !((y+1)&8) && l->vram[0x5000+6*32+11]==0x3986) {
      background_lines[0].alarm_text=true;
      reuse_center=false;
    }
    bool anchor_timer=ceres && viewport.extra && read16(f->ram,0x943) && ceres_timer(l);
    if (anchor_timer || elevator_ride(f) || lift_fade || escape_edge || (mode==1 && background_lines[1].draygon)) reuse_center=false;
    SmViewport object_view=viewport;
    int object_y=y;
    if ((mode==1 || mode==7) && y>=30 && !hud_tail) { object_view.extra-=camera_dx; object_y+=camera_dy; }
    /* Native-center reuse still owns the final colors. Decode its OBJ only
     * when a sight needs the transparent-pixel mask; no extra composition. */
    sprites(&scanout, l, object_y, object_view, objects, f, previous, alpha,
            reuse_center && !sight_mask_enabled,anchor_timer);
    cinematic_objects(f,l,&scanout,y,viewport,objects);
    uint16_t sky[SM_MAX_WIDTH];
    if (space_sky && mode==7) {
      memset(sky,0,sizeof(sky));
      cinematic_sky(f,l,&scanout,y,viewport,sky);
    }
    if (gameplay_actor_state(state) && (viewport.extra || (rooms && rooms->ownership)) && renderer_rom) {
      /* Reverse $A0:884D's emission order because pixel writes overwrite.
       * The native center continues to use captured OAM exclusively. */
      for (int phase = 7; phase >= 0; --phase) {
        enemies(f, l, &scanout, object_y, object_view, objects, (unsigned)phase, previous, alpha);
        if (phase == 6) enemy_projectiles(f, l, &scanout, object_y, object_view, objects, false, previous, alpha);
        if (phase == 3) player_projectiles(f, l, &scanout, object_y, object_view, objects, false, previous, alpha);
      }
      mother_brain_tank_head(f,l,&scanout,object_y,object_view,objects,previous,alpha);
      enemy_projectiles(f, l, &scanout, object_y, object_view, objects, true, previous, alpha);
      player_projectiles(f, l, &scanout, object_y, object_view, objects, true, previous, alpha);
      sprite_objects(f, l, &scanout, object_y, object_view, objects, previous, alpha);
    }
    grapple_pixels(l, &scanout, y, viewport, objects, grapple, grapple_recover_native, grapple_count);
    if (viewport.extra && has_flare)
      enemy_map(l, &scanout, flare.bank, flare.map, flare.x, flare.y, 0, 0, y, viewport, objects,NULL);
    if (row_rooms) for (int sx=0; sx<viewport.width; ++sx) {
      unsigned owner=foreign_owners[sx];
      if (owner<row_rooms->count && object_wins(foreign_objects[sx],row_rooms->rooms[owner].placement.room,objects[sx],row_rooms->root)) {
        objects[sx]=foreign_objects[sx];object_owners[sx]=(uint8_t)owner;
      }
    }
    if (sight_mask_enabled) {
      sight_mask_width = viewport.width;
      for (int sx = 0; sx < viewport.width; ++sx)
        sight_mask[y * SM_MAX_WIDTH + sx] = objects[sx] != 0;
    }
    if (mode == 7)
      for (int sx = 0; sx < viewport.width; ++sx)
        mode7_pixels[sx] = parked_intro_ship && (sx < viewport.extra || sx >= viewport.extra + 256) ? 0 :
            SmMode7Sample(&transform, l->vram, sx - viewport.extra);
    SnesHdLine hd = {0};
    /* A carried world can combine different room textures and palettes on
     * one line. Its CPU composition is the complete native-row fallback. */
    bool hd_line = hd_frame && !space_sky && mode == 7 && !(rooms && (rooms->count || displaced)) && !(scanout.setini & (64 | 8 | 1)) &&
        !(scanout.cgwsel & 1) && !((scanout.mosaic & 1) && (scanout.mosaic >> 4)) &&
        !((scanout.cgadsub & 64) && (scanout.cgwsel >> 6));
    if (hd_line) {
      unsigned s;
      for (s = 0; s < hd_sources && hd_vram[s] != l->vram; ++s) {}
      if (s == hd_sources) {
        hd_vram[s] = l->vram; hd_source[s] = SnesHdFrameAddPicture(hd_frame, l->vram); ++hd_sources;
      }
      hd_ok &= hd_source[s] >= 0;
      hd.kind = kSnesHdAffine; hd.source = (uint16_t)hd_source[s];
      hd.control = transform.control; hd.brightness = scanout.inidisp & 15;
      hd.screen_left = hd.active_left = -viewport.extra;
      hd.active_right = 256 + viewport.extra;
      hd.affine[0] = transform.origin_x; hd.affine[1] = transform.origin_y;
      hd.affine[2] = transform.step_x; hd.affine[3] = transform.step_y;
      /* Interpolate the camera within a compatible raster span. IRQ mode,
       * mosaic and flip boundaries remain discrete. */
      SnesRenderRegisters next_registers = scanout;
      if (y < 223) memcpy(&next_registers, f->lines[y + 1].registers, PPU_SAVESTATE_REGS_SIZE);
      if ((next_registers.bgmode & 7) == 7 && next_registers.m7sel == scanout.m7sel &&
          next_registers.mosaic == scanout.mosaic) {
        SmMode7Line next = SmMode7Transform(next_registers.m7matrix, next_registers.m7sel, y + 2);
        if (previous && alpha < 1) {
          SnesRenderRegisters old;
          memcpy(&old, previous->lines[y < 223 ? y + 1 : y].registers, PPU_SAVESTATE_REGS_SIZE);
          if ((old.bgmode & 7) == 7 && old.mosaic == next_registers.mosaic)
            next = SmMode7Interpolate(SmMode7Transform(old.m7matrix, old.m7sel, y + 2), next, alpha);
        }
        hd.affine[4] = next.origin_x - transform.origin_x;
        hd.affine[5] = next.origin_y - transform.origin_y;
        hd.affine[6] = next.step_x - transform.step_x;
        hd.affine[7] = next.step_y - transform.step_y;
      }
      hd.fixed_color = scanout.fixedColor; hd.cgwsel = scanout.cgwsel; hd.cgadsub = scanout.cgadsub;
      memcpy(hd.palette, l->palette, sizeof(hd.palette));
    }
#if SM_NATIVE_RASTER
    /* The hardware center uses unmodified tilemap addressing; scene-aware
     * room/object reconstruction still owns margins. Decode each enabled
     * ordinary layer a tile at a time after raster-scroll interpolation. */
    uint16_t native_backgrounds[3][256];
    bool native_layer[3] = {false, false, false};
    if (mode == 1 && !reuse_center && !displaced) for (unsigned layer = 0; layer < 3; ++layer) {
      if (!(enabled & (1u << layer)) ||
          (layer == 0 && background_lines[0].alarm_text) ||
          (layer == 1 && background_lines[1].draygon) ||
          (layer == 2 && anchor_tail) ||
          ((scanout.mosaic & (1u << layer)) && (scanout.mosaic >> 4))) continue;
      native_layer[layer] = SnesRenderRegistersMode1TileRow(&scanout, l->vram, layer,
          0, y + 1, 256, native_backgrounds[layer]);
      /* During the escape shake, the first partially exposed tile
       * column can still address the wrapped end of the hardware map.
       * Fetch its actual terrain with the same shake as the margin. */
      if (escape_edge && layer<2 && native_layer[layer] && background_lines[layer].room)
        for (int x=0;x<8;++x)
          native_backgrounds[layer][x]=background_pixel(&background_lines[layer],l->vram,x,y+1,true);
      if (layer==0 && native_layer[layer] && hatch_line && background_lines[0].room)
        for (int x=0;x<256;++x)
          if (scenery_hatch_frame(f->ram,matte_x+x,matte_y+y+1))
            native_backgrounds[0][x]=background_pixel(&background_lines[0],l->vram,x,y+1,true);
    }
#endif
    /* BG1 scroll is meaningful when terrain is enabled. Color-only and
     * BG2-only effect lines can leave its registers stale. */
#if SM_NATIVE_RASTER && SM_NATIVE_ROW_PLAN
    if (mode == 1 && !displaced) {
      native_render_mode1_row(&scanout, l, background_lines, native_backgrounds,
          native_layer, objects, object_owners, y, viewport, matte_x, matte_y, brightness,
          &native_windows, &margin_windows, reuse_center ? f->stock + y * 256 : NULL,
          out + y * viewport.width);
      if (anchor_tail) hud_tail_matte(&scanout, l, background_lines, y, viewport, matte_x, matte_y,
          brightness, &wide_windows[y], out + y * viewport.width);
      light_backdrop_margin(viewport,&wide_windows[y],&scanout,brightness,out+y*viewport.width);
      if (!hud_tail) neighboring_scenery(viewport, y, matte_x, matte_y,
          read16(f->ram, 0x7a5)*16, read16(f->ram, 0x7a7)*16, padding_screens, preview_brightness,out + y * viewport.width,
          objects,l->palette,object_owners,row_rooms,old_rooms,alpha,&scanout,live_haze,&wide_windows[y],
          (fog || (mode==1 && background_lines[2].fx_room)) ? &background_lines[2] : NULL,l->vram);
      if (!hud_tail) continue_foreground(viewport,y,matte_x,matte_y,f->ram,l->vram,l->palette,&scanout,
          background_lines,objects,object_owners,brightness,preview_brightness,out+y*viewport.width,row_rooms,&wide_windows[y],live_haze);
      if (!hud_tail) scenery_portal_line(viewport,y,matte_x,matte_y,f->ram,&scanout,l->vram,l->palette,
          objects,object_owners,brightness,preview_colors,row_rooms,out+y*viewport.width);
      if (ceres_haze && !hud_tail) ceres_haze_margin(viewport,y,matte_x,matte_y,&background_lines[0],
          &scanout,l->palette,brightness,out+y*viewport.width);
      if (dissolving) phantoon_wave(viewport,y,&background_lines[1],&scanout,l,brightness,out+y*viewport.width);
      continue;
    }
#endif
    for (int sx = 0; sx < viewport.width; ++sx) {
      int x = sx - viewport.extra;
      /* The room matte owns the finished world pixel, including OBJ and
       * liquid/window color math. Clipping only individual BG samples lets
       * COLDATA and effects paint over the black side bars. Use the same
       * raster/interpolated BG1 camera as terrain so the edge cannot wobble
       * between simulation ticks and intermediate presentations. */
      const SmBackgroundLine *world = &background_lines[0];
      if (mode == 1 && (displaced || x < 0 || x >= 256) && world->room_width &&
          (matte_x + x < 0 || matte_x + x >= world->room_width ||
           matte_y + y + 1 < 0 || matte_y + y + 1 >= world->room_height)) continue;
      unsigned padding_x = (unsigned)(matte_x + x) / 256;
      unsigned padding_y = (unsigned)(matte_y + y + 1) / 256;
      if (mode == 1 && (displaced || x < 0 || x >= 256) && world->room &&
          padding_x < 16 && padding_y < 16 &&
          padding_screens[padding_y * 16 + padding_x] &&
          !padding_fill[padding_y * 16 + padding_x]) continue;
      uint16_t screens[2] = {0x500, 0x500};
#if SM_NATIVE_RASTER
      unsigned window_mask = SnesRenderWindowMask(x < 0 || x >= 256 ? &margin_windows : &native_windows, x);
#endif
      uint16_t backgrounds[3] = {0, 0, 0};
      if (hd_line) {
        unsigned mask = 0;
        for (unsigned sub = 0; sub < 2; ++sub) for (unsigned obj = 0; obj < 2; ++obj) {
          unsigned layer = obj ? 4 : 0;
          if (!obj && parked_intro_ship && (x < 0 || x >= 256)) continue;
          if ((scanout.screenEnabled[sub] & (1u << layer)) &&
              (!(scanout.screenWindowed[sub] & (1u << layer)) ||
               !in_window(&scanout, layer, x, viewport.extra, &wide_windows[y])))
            mask |= 1u << (sub + 2 * obj);
        }
        if (in_window(&scanout, 5, x, viewport.extra, &wide_windows[y])) mask |= 16;
        hd.visibility[sx] = (uint8_t)mask;
        hd.object[sx] = objects[sx]; hd.object_color[sx] = l->palette[objects[sx] & 255];
      }
      int layers = mode == 7 ? ((scanout.setini & 64) ? 2 : 1) : 3;
      /* Tile addressing/decoding is identical on main and sub. Cache it
       * before applying each screen's independent layer/window enables. */
      for (int layer = 0; layer < layers; ++layer) {
        if (!(enabled & (1u << layer))) continue;
        if (mode == 7) {
          unsigned index = mode7_pixels[sx];
          if ((scanout.mosaic & (1u << layer)) && mode7_size > 1) {
            int mx = x - ((x % mode7_size) + mode7_size) % mode7_size;
            index = SmMode7Sample(&transform, l->vram, mx);
          }
          unsigned priority = 5;
          if (layer == 1) {
            priority = index & 128 ? 9 : 1;
            index &= 127;
          }
          backgrounds[layer] = index ? (priority << 12) | (layer << 8) | index : 0;
        } else {
#if SM_NATIVE_RASTER
          if (native_layer[layer] && x >= 0 && x < 256) {
            backgrounds[layer] = native_backgrounds[layer][x];
            continue;
          }
#endif
          int sample_x = x, sample_y = y + 1;
          if (mode==1 && y>=30 && !hud_tail) {
            sample_x+=layer==1 ? bg2_dx : camera_dx;
            sample_y+=layer==1 ? bg2_dy : camera_dy;
          }
          if (scanout.mosaic & (1u << layer)) {
            int size = (scanout.mosaic >> 4) + 1;
            /* Mosaic precedes scroll and tile lookup, independently per BG.
             * Floor division extends the native X=0 grid into negative X;
             * C's truncating remainder would shift blocks in the left margin. */
            sample_x -= ((sample_x % size) + size) % size;
            sample_y -= sample_y % size;
          }
          bool margin = displaced || sample_x < 0 || sample_x >= 256 || (escape_edge && layer<2 && sample_x<8);
          backgrounds[layer] = background_pixel(&background_lines[layer], l->vram,
                                                 sample_x, sample_y, margin);
        }
      }
      for (int sub = 0; sub < 2; ++sub) {
        for (int layer = 0; layer < layers; ++layer) {
          if (!(scanout.screenEnabled[sub] & (1u << layer))) continue;
          if ((scanout.screenWindowed[sub] & (1u << layer)) &&
#if SM_NATIVE_RASTER
              (window_mask & (1u << layer))) continue;
#else
              in_window(&scanout, layer, x, viewport.extra, &wide_windows[y])) continue;
#endif
          if (backgrounds[layer] > screens[sub]) screens[sub] = backgrounds[layer];
        }
        if ((scanout.screenEnabled[sub] & 16) &&
            (!(scanout.screenWindowed[sub] & 16) ||
#if SM_NATIVE_RASTER
             !(window_mask & 16)) &&
#else
             !in_window(&scanout, 4, x, viewport.extra, &wide_windows[y])) &&
#endif
            objects[sx] > screens[sub]) screens[sub] = objects[sx];
      }
      if (space_sky && mode==7 && sky[sx] && !objects[sx] && !backgrounds[0] &&
          !backgrounds[1] && (scanout.screenEnabled[0]&16)) screens[0]=sky[sx];
      out[y * viewport.width + sx] = object_colour(&scanout,l->palette,l->palette,brightness,screens[0],screens[1],
#if SM_NATIVE_RASTER
                                            (window_mask & 32) != 0,objects[sx],object_owners[sx]);
#else
                                            in_window(&scanout, 5, x, viewport.extra, &wide_windows[y]),objects[sx],object_owners[sx]);
#endif
    }
    if (anchor_tail) hud_tail_matte(&scanout, l, background_lines, y, viewport, matte_x, matte_y,
        brightness, &wide_windows[y], out + y * viewport.width);
    light_backdrop_margin(viewport,&wide_windows[y],&scanout,brightness,out+y*viewport.width);
    if (!hud_tail && (mode == 1 || mode == 7))
      neighboring_scenery(viewport, y, matte_x, matte_y,
          read16(f->ram, 0x7a5)*16, read16(f->ram, 0x7a7)*16, padding_screens, preview_brightness,out + y * viewport.width,
          objects,l->palette,object_owners,row_rooms,old_rooms,alpha,&scanout,live_haze,&wide_windows[y],
          (fog || (mode==1 && background_lines[2].fx_room)) ? &background_lines[2] : NULL,l->vram);
    if (!hud_tail) continue_foreground(viewport,y,matte_x,matte_y,f->ram,l->vram,l->palette,&scanout,
        mode==1 ? background_lines : NULL,objects,object_owners,brightness,preview_brightness,out+y*viewport.width,row_rooms,&wide_windows[y],live_haze);
    if (!hud_tail) scenery_portal_line(viewport,y,matte_x,matte_y,f->ram,&scanout,l->vram,l->palette,
        objects,object_owners,brightness,preview_colors,row_rooms,out+y*viewport.width);
    if (mode==1 && ceres_haze && !hud_tail) ceres_haze_margin(viewport,y,matte_x,matte_y,&background_lines[0],
        &scanout,l->palette,brightness,out+y*viewport.width);
    if (mode==1 && dissolving) phantoon_wave(viewport,y,&background_lines[1],&scanout,l,brightness,out+y*viewport.width);
    if (hd_line) {
      memcpy(hd.native, out + y * viewport.width, viewport.width * 4);
      hd_ok &= SnesHdFrameSetLine(hd_frame, (unsigned)y, &hd); hd_rows[y] = true;
    }
  }
  bool frame=framed;
  if (frame || (state==34 && (read16(f->ram,0x1f51)==0xc79c || read16(f->ram,0x1f51)==0xc7ca))) {
    for (unsigned y=0;y<224;++y) {
      uint32_t *row=out+y*viewport.width;
      cinematic_picture_sides(row,f->ram,viewport);
      if (frame) scenery_frame_row(row,viewport);
      if (hd_frame) {
        SnesHdLine native={0};native.kind=kSnesHdNative;
        memcpy(native.native,row,(size_t)viewport.width*sizeof(*row));
        hd_ok &= SnesHdFrameSetLine(hd_frame,y,&native);hd_rows[y]=true;
      }
    }
  }
  if (ceres && room) for (int y=32;y<56;++y)
    if (timer_row(f,viewport,y,out+y*viewport.width)) hd_rows[y]=false;
  if (hd_frame) {
    for (unsigned y = 0; y < 224; ++y) if (!hd_rows[y]) {
      SnesHdLine row = {0}; row.kind = kSnesHdNative;
      memcpy(row.native, out + y * viewport.width, viewport.width * 4);
      hd_ok &= SnesHdFrameSetLine(hd_frame, y, &row);
    }
    if (!hd_ok || !SnesHdFrameSeal(hd_frame)) { SnesHdFrameDestroy(hd_frame); hd_frame = NULL; }
  }
  return true;
}
