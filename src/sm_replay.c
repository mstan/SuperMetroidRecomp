/* Super Metroid's Gameplay Diagnostics adapter for the shared snesrecomp
 * recorder (runner/src/diagnostics/replay_session.c). This file only says
 * what Super Metroid records: its presentation/gameplay settings per input,
 * the hashed machine regions, resident rooms and the raster viewport. */
#include "sm_replay.h"
#include "sm_activity.h"
#include "sm_rooms.h"
#include "sm_direct_missile.h"
#include "sm_video.h"
#include "common_rtl.h"
#include "cpu_state.h"
#include "desktop/config.h"
#include "host_main.h"
#include "execution_mode.h"
#include "snes/snes.h"
#include "snes/apu.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef SNESRECOMP_BUILD_VERSION
#define SNESRECOMP_BUILD_VERSION "dev"
#endif
#ifndef SM_REPLAY_REVISION
#define SM_REPLAY_REVISION "unknown"
#endif
#ifndef SM_REPLAY_ENGINE
#define SM_REPLAY_ENGINE "unknown"
#endif
#ifndef SM_REPLAY_TARGET
#define SM_REPLAY_TARGET "unknown"
#endif

extern Snes *g_snes;
extern uint8_t g_ram[0x20000];
extern CpuState g_cpu;

static unsigned recorded_width = 256, viewport_width = 256;
static double recorded_aspect = 4.0 / 3.0, viewport_aspect = 4.0 / 3.0;
static bool viewport_known;
static void *room_buffer;
static size_t room_capacity;
static uint64_t cpu[23];

static bool recording_enabled(void) { return g_sm_video.replay_recording; }

/* Policy labels select registered replacements, not the SM scheduler. With
 * none registered, on/force/auto still execute the same faithful guest. */
static const char *blocker(void) {
  return snesrecomp_execution_publishes_floor(snesrecomp_execution_policy()) ||
      snesrecomp_execution_optimization_count() == 0 ? NULL :
      "requires faithful guest execution (optional HLE suspends capture)";
}

static unsigned policy(void) {
  return g_sm_video.enhanced | g_sm_video.fps_enabled<<1 | g_sm_video.hud_anchored<<2 |
      snesrecomp_desktop_new_renderer()<<3 | g_config.no_sprite_limits<<4 |
      rtl_apu_extended_frame_timing()<<5 | g_sm_video.neighboring_logic<<6 |
      g_sm_video.seamless<<7 | g_sm_video.connected_rooms<<8;
}
static bool encode_settings(char *out, size_t capacity) {
  return snprintf(out, capacity, "%02x %u %u %u", policy(), (unsigned)g_sm_video.aspect,
                  g_sm_video.fps, SmActivityExtra()) < (int)capacity;
}
static const char *apply_settings(const char *fields) {
  unsigned flags, aspect, fps, extra; char tail;
  if (sscanf(fields, "%x %u %u %u %c", &flags, &aspect, &fps, &extra, &tail) != 4 || flags > 511 ||
      aspect >= SM_ASPECT_COUNT || !SmValidFps(fps) || !SmActivityExtraValid(extra))
    return "invalid input/settings record";
  g_sm_video = (SmVideoSettings){.enhanced = (flags&1) != 0, .aspect = (SmAspect)aspect, .fps = fps,
      .fps_enabled = (flags&2) != 0, .hud_anchored = (flags&4) != 0, .neighboring_logic = (flags&64) != 0,
      .seamless = (flags&128) != 0, .connected_rooms = (flags&256) != 0,
      .door_presentation = g_sm_video.door_presentation,
      .replay_recording = g_sm_video.replay_recording};
  SmActivityRestore(extra);
  snesrecomp_desktop_set_new_renderer((flags&8) != 0);
  g_config.no_sprite_limits = (flags&16) != 0;
  if (flags&32) RtlEnableExtendedFrameTiming();
  return !!(flags&32) != rtl_apu_extended_frame_timing() ? "different frame timing mode" : NULL;
}

/* Explicit integers exclude process pointers and struct padding. */
static void frame_parts(SnesReplayPart parts[4]) {
  cpu[0]=g_cpu.A; cpu[1]=g_cpu.X; cpu[2]=g_cpu.Y; cpu[3]=g_cpu.S; cpu[4]=g_cpu.D;
  cpu[5]=g_cpu.DB; cpu[6]=g_cpu.PB; cpu[7]=g_cpu.P; cpu[8]=g_cpu.m_flag; cpu[9]=g_cpu.x_flag;
  cpu[10]=g_cpu.emulation; cpu[11]=g_cpu.cycles; cpu[12]=g_cpu.master_cycles;
  cpu[13]=g_cpu.coprocessor_master_cycles; cpu[14]=g_cpu.open_bus; cpu[15]=g_cpu.host_return_valid;
  const SmDirectMissileState *action = &g_sm_direct_missile;
  cpu[16]=action->held; cpu[17]=action->pending; cpu[18]=action->active;
  cpu[19]=action->selection; cpu[20]=action->cancel; cpu[21]=action->new_keys; cpu[22]=action->filtered;
  parts[0] = (SnesReplayPart){g_ram, sizeof(g_ram)};
  parts[1] = (SnesReplayPart){cpu, sizeof(cpu)};
  parts[2] = (SnesReplayPart){g_snes->apu->ram, sizeof(g_snes->apu->ram)};
  parts[3] = (SnesReplayPart){g_ppu->vram, sizeof(g_ppu->vram)};
}

static bool resident_hash(uint32_t *out) {
  size_t bound = SmRoomsStateBound();
  if (room_capacity < bound) {
    void *next = realloc(room_buffer, bound); if (!next) return false;
    room_buffer = next; room_capacity = bound;
  }
  size_t size = SmRoomsSave(room_buffer, room_capacity);
  if (!size) return false;
  *out = SnesReplayHash(room_buffer, size); return true;
}
static bool rooms_record(char *out, size_t capacity) {
  uint32_t h;
  return resident_hash(&h) && snprintf(out, capacity, "%08x", h) < (int)capacity;
}
static const char *check_rooms(const char *fields) {
  uint32_t current; unsigned expected; char tail;
  return sscanf(fields, "%x %c", &expected, &tail) == 1 && resident_hash(&current) && current == expected
      ? NULL : "resident room checkpoint mismatch";
}

/* View geometry is only known after the recording host queries its window
 * for this raster; playback reads it ahead and uses the same Fit width. */
static bool viewport_record(char *out, size_t capacity) {
  return snprintf(out, capacity, "%u %.17g", recorded_width, recorded_aspect) < (int)capacity;
}
static const char *apply_viewport(const char *fields) {
  unsigned width; double ratio; char tail;
  if (sscanf(fields, "%u %lf %c", &width, &ratio, &tail) != 2 || width < 256 || width > SM_MAX_WIDTH ||
      (width & 1) || !isfinite(ratio) || ratio < 1 || ratio > 4)
    return "invalid raster geometry record";
  viewport_width = width; viewport_aspect = ratio; viewport_known = true;
  return NULL;
}
static const char *check_rendered(void) {
  return snesrecomp_desktop_new_renderer() != g_config.new_renderer
      ? "active renderer differs from the recording" : NULL;
}
void SmReplayViewport(SmViewport *view) {
  if (SnesReplaySessionPlaying() && viewport_known) {
    view->width = (int)viewport_width; view->extra = ((int)viewport_width - 256) / 2;
    view->aspect = viewport_aspect; view->enhanced = viewport_width > 256;
  }
  recorded_width = (unsigned)view->width; recorded_aspect = view->aspect;
}

const SnesReplaySessionGame kSmReplaySession = {
  .tag = "sm", .env_prefix = "SM", .magic = "SMREPLAY", .format = 6,
  .build = SNESRECOMP_BUILD_VERSION " " SM_REPLAY_REVISION " " SM_REPLAY_ENGINE " " SM_REPLAY_TARGET,
  .fallback_folder = "SuperMetroidSNESRecomp",
  .header_extra = "MODE lle\n",
  .snapshot_limit = 8 * 1024 * 1024,
  .recording_enabled = recording_enabled, .blocker = blocker,
  .encode_settings = encode_settings, .apply_settings = apply_settings,
  .frame_parts = frame_parts,
  .frame_record_tag = 'R', .frame_record = rooms_record, .check_frame_record = check_rooms,
  .render_record_tag = 'V', .render_record = viewport_record, .apply_render_record = apply_viewport,
  .check_rendered = check_rendered,
};
