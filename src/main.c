/*
 * Super Metroid — desktop host shim.
 *
 * Identity and hooks, nothing else. The host itself is the framework's
 * (snesrecomp/runner/src/desktop/host_main.c): launcher, ROM resolution,
 * config, window, presenters, audio, gamepads, overlays, pacing, crash
 * reporting. Until 2026-09 all of that was a 2,800-line copy in this file,
 * which is why a second scaffold of this game booted to a black frame while
 * this one played: the fixes lived here, not one level up.
 *
 * What stays here is what is actually Super Metroid:
 *   - the read-only custom widescreen renderer (sm_renderer.c) and its
 *     aspect/fps policy (sm_video.c), presented through the draw_frame hook;
 *   - the SPC upload interception (sm_spc_player.c);
 *   - the door-transition pacing rule: those frames may repay wall-time debt
 *     so the guest-driven audio queue stays fed while Samus has no control;
 *   - the presentation Mods page (sm_mods.c);
 *   - SM_AUDIO_PROBE, a per-frame audio/doorway measurement, and
 *     SM_WRAM_PROBE, a per-frame log of chosen WRAM values.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef SM_NATIVE_RASTER
#define SM_NATIVE_RASTER 0
#endif

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED 1
#endif
#include "desktop/sdl_compat.h"
#ifdef __ANDROID__
/* SDLActivity loads libmain.so and dlsyms its SDL_main. */
#define main SDL_main
#endif

#include "host_main.h"
#include "host_clock.h"
#include "common_rtl.h"
#include "netplay/snes_netplay.h"
#include "snes_osd.h"
#include "common_cpu_infra.h"
#include "cpu_state.h"
#include "host_report.h"
#include "config.h"
#include "widescreen.h"
#include "audio_trace.h"
#include "snes/apu.h"
#include "snes/snes.h"
#include "snesrecomp_rom_identity.h"  /* generated from rom_identity.txt */

#include "sm_display.h"
#include "sm_renderer.h"
#include "sm_rooms.h"
#include "sm_video.h"
#include "sm_pause_options.h"
#include "sm_spc_player.h"
#include "sm_replay.h"
#include "sm_activity.h"
#include "sm_content.h"
#include "sm_room_art.h"
#include "mods/sm_world.h"
#include "sm_host_units.h"
#include "program_sources.h"
#include "presentation_settings.h"
#if defined(RECOMP_LAUNCHER)
#include "mods/sm_mod_overlay.h"
#endif

#ifndef SNESRECOMP_BUILD_VERSION
#define SNESRECOMP_BUILD_VERSION "dev"
#endif

extern const RtlGameInfo kSuperMetroidGameInfo;
extern Snes *g_snes;
extern uint8_t g_ram[0x20000];

static const char *kSmVideoConfig = SM_VIDEO_CONFIG_FILE;
static SmViewport g_sm_viewport;
static uint32_t g_sm_output[SM_MAX_WIDTH * SM_HEIGHT];
static double g_sm_present_alpha = 1;
static bool g_sm_door_visual_drawn;
static uint64_t g_sm_capture_generation;
#if SM_NATIVE_RASTER
static bool g_sm_composed_ready, g_sm_render_valid;
static SmViewport g_sm_composed_view;
static bool g_sm_composed_hud;
#endif

/* The shared generation changes on visible timeline jumps and is preserved
 * across speculative rollback. A rollback's on_state_loaded hook must not
 * erase the future raster that run-ahead has just captured for presentation. */
void SmDisplay_SyncCaptureGeneration(void) {
  uint64_t generation = RtlStateGeneration();
  if (generation != g_sm_capture_generation) {
    SmRendererReset();
#if SM_NATIVE_RASTER
    g_sm_composed_ready = false;
#endif
    g_sm_capture_generation = generation;
  }
}

/* Wanted by the settings and its feature unit holds on the loaded image
 * (sm_host_units.h). While the unit is off the original presentation runs and
 * the settings are left as the player saved them. */
static bool SmCustomRendererEnabled(void) {
  return SmHostUnitLive(SM_HOST_RENDERER);
}

bool SmDisplay_IsWidescreenActive(void) { return g_sm_viewport.enhanced; }
int SmDisplay_GetCurrentFrameWidth(void) { return snesrecomp_desktop_frame_width(); }
bool SmDisplay_GetPlayer(SmPlayerView *player) {
  if (SmCustomRendererEnabled() && SmRendererGetPlayer(g_sm_present_alpha, player)) return true;
  return g_snes && SmRendererGetNativePlayer(g_snes->ppu, player);
}

static bool SmOffersSettings(void) {
  const SmContentFeatures *offers = &g_sm_content.offers;
  return SmContentRenderer() || offers->diagnostics;
}
static void SmAfterConfig(void) {
  fprintf(stderr, "SM renderer: native=%d row-plan=%d\n", SM_NATIVE_RASTER,
#if defined(SM_NATIVE_ROW_PLAN) && SM_NATIVE_RASTER
          SM_NATIVE_ROW_PLAN
#else
          0
#endif
  );
  SmWorldSetProfile(g_sm_content.world);
  SmRoomArtSet(g_sm_content.room_art);
  /* A title that offers none of these settings has no settings file. */
  if (!SmOffersSettings()) SmVideoDefaults(&g_sm_video);
  else if (!SmVideoLoad(&g_sm_video, kSmVideoConfig))
    fprintf(stderr, "[video] Invalid settings in %s; valid entries retained.\n", kSmVideoConfig);
  SmPresentationLimit(&g_sm_video);
  SmRendererReset();
  /* Compatibility with existing capture commands: these select the custom
   * renderer, never the old guest activation/culling overrides. */
  if (g_sm_content.offers.widescreen) {
    const char *ws_env = getenv("SNESRECOMP_WIDESCREEN");
    if (ws_env && *ws_env) g_sm_video.enhanced = atoi(ws_env) != 0;
    const char *aspect = getenv("SM_VIDEO_ASPECT");
    if (aspect && !SmParseAspect(aspect, &g_sm_video.aspect))
      fprintf(stderr, "[video] Ignoring invalid SM_VIDEO_ASPECT\n");
  }
  { SmVideoSettings presented = SmVideoPresented();
    g_sm_viewport = SmCalculateViewport(&presented, 16, 9); }
}

/* Host-side ROM readers (renderer, rooms, room preview) read the image the
 * machine runs: g_snes->cart->rom after SnesInit, copier header already
 * removed, the prepared image (sm_content.h). on_rom_loaded's buffer is the
 * host's pre-SnesInit copy and is not that image. A guarded image edit writes
 * that image in place (same pointer and size); the readers re-read it after
 * every commit so nothing they derived from the old bytes survives. */
static void SmRefreshRomReaders(const char *entry) {
  (void)entry;
  const Cart *cart = g_snes ? g_snes->cart : NULL;
  const uint8_t *rom = cart ? cart->rom : NULL;
  size_t size = cart ? cart->romImageSize : 0;
  SmRendererSetRom(rom, size);
  SmRoomsSetRom(rom, size);
}

static void SmOnMachineReady(void) {
  /* The content's RAM claims feed every feature unit's RAM check; then the
   * host units are requested and decided. */
  if (g_sm_content.machine_ready) g_sm_content.machine_ready();
  SmHostUnitsStart();
  SmRefreshRomReaders("machine ready");
  (void)snes_image_edit_add_observer(SmRefreshRomReaders);
}

static void SmOnReset(void) {
  SmRendererReset();
#if SM_NATIVE_RASTER
  g_sm_composed_ready = false;
#endif
  /* The host also sends this notification after loading a snapshot. Keep
   * the panel flag restored by SmOnStateLoaded when the guest is paused;
   * ordinary gameplay and actual reset states close it through this sync. */
  SmPauseOptions_SyncToGuest();
}

/* Door loading can take longer than a frame. Keep its debt only while the
 * guest is in its non-interactive transition states: those frames refill the
 * guest-driven SPC queue. The moment state 8 gameplay returns, drop any
 * remainder so Samus can never burst forward after the doorway. */
static int SmKeepPacingDebt(void) {
  const uint8_t gs = g_ram[0x0998];
  return gs >= 9 && gs <= 11;
}

static void SmPrepareFrame(int drawable_w, int drawable_h, int *frame_w, int *frame_h) {
  g_sm_viewport = SmPresentedViewport(drawable_w, drawable_h);
  *frame_w = g_sm_viewport.width;
  *frame_h = SM_HEIGHT;
}

/* Simulation owns these: the renderer's per-frame capture runs exactly once
 * per simulated frame, never for an interpolated present. */
static void SmBeginSimFrame(unsigned number) {
  SmDisplay_SyncCaptureGeneration();
  SmPauseOptions_SyncToGuest();
  SmRendererSetInterpolationEnabled(SmVideoPresented().fps_enabled);
  SmRendererSetDoorPresentation(g_sm_video.door_presentation);
  if (SmCustomRendererEnabled()) SmRendererBeginFrame(g_ram, number);
}

static void SmEndSimFrame(const uint8_t *field, unsigned number) {
#if SM_NATIVE_RASTER
  g_sm_render_valid = false;
  if (SmCustomRendererEnabled())
    g_sm_render_valid = SmRendererEndFrame((const uint32_t *)field);
#else
  if (SmCustomRendererEnabled())
    SmRendererEndFrame((const uint32_t *)field);
#endif
  SnesReplaySessionRendered();
  const char *capture_frame = getenv("SM_CAPTURE_FRAME");
  const char *capture_path = getenv("SM_CAPTURE_PATH");
  if (capture_frame && capture_path && number == strtoul(capture_frame, NULL, 10))
    SmRendererSaveCapture(capture_path);
}

#if SM_NATIVE_RASTER
/* Lines left to the full-view renderer that it could not draw (it ran out of
 * memory): the field is shown incomplete for this frame. */
static void SmReportUndrawnField(void) {
  static bool said;
  if (!said) fprintf(stderr, "[sm-render] a frame could not be drawn\n");
  said = true;
}
static void SmPublishNativeField(uint8_t *field, unsigned number) {
  (void)number;
  g_sm_composed_ready = false;
  if (!SmCustomRendererEnabled()) return;
  if (g_sm_video.fps_enabled && g_sm_render_valid) {
    /* The host needs a primary native field, not an extra full-width present.
     * Interpolated presentation will compose its own selected phase. Keep the
     * captured authentic field for native consumers and avoid drawing both
     * a discrete widescreen frame and an interpolated one every guest tick. */
    const uint32_t *native = SmRendererStockFrame();
    if (native) memcpy(field, native, 256 * 224 * sizeof(*native));
    else if (SmRendererNativeLines()) SmReportUndrawnField();
    return;
  }
  if (!g_sm_render_valid ||
      !SmRendererDraw(g_sm_output, g_sm_viewport, g_sm_video.hud_anchored, 1)) {
    if (SmRendererNativeLines()) SmReportUndrawnField();
    return;
  }
  g_sm_composed_view = g_sm_viewport;
  g_sm_composed_hud = g_sm_video.hud_anchored;
  g_sm_composed_ready = true;
#if defined(SM_NATIVE_CENTER_REUSE) && SM_NATIVE_CENTER_REUSE
  /* One selected discrete frame proves which provider the built game used.
   * Opt-in diagnostics do not enter the guest snapshot or match identity. */
  static bool report_initialized;
  static const char *report_path;
  static unsigned report_frame;
  if (!report_initialized) {
    report_initialized = true;
    report_path = getenv("SM_NATIVE_CENTER_REPORT");
    const char *selected = getenv("SM_CAPTURE_FRAME");
    report_frame = selected ? (unsigned)strtoul(selected, NULL, 10) : 0;
  }
  if (report_path && number == report_frame) {
    SmRendererStats stats = SmRendererGetStats();
    FILE *report = fopen(report_path, "w");
    if (report) {
      fprintf(report, "{\"frame\":%u,\"width\":%d,\"native_center_lines\":%u,\"custom_lines\":%u}\n",
          number, g_sm_viewport.width, stats.native_center_lines, stats.custom_lines);
      fclose(report);
    }
  }
#endif
  for (unsigned y = 0; y < 224; ++y)
    memcpy((uint32_t *)field + y * 256,
        g_sm_output + y * g_sm_viewport.width + g_sm_viewport.extra, 256 * 4);
}
#endif

static int SmDrawFrame(uint8_t *dst, size_t pitch, const uint8_t *field,
                       int frame_w, int frame_h, double alpha) {
  g_sm_present_alpha = alpha;
  g_sm_door_visual_drawn = false;
  const bool overlay = SmPauseOptions_Visible();
  const bool mod_overlay = SmModOverlayActive();
  SmRendererSetHdEnabled(g_config.mode7.enabled && !g_config.frame_blend && !overlay && SmCustomRendererEnabled());
  if (!SmCustomRendererEnabled() && !overlay && !mod_overlay && !SmPauseOptions_TabVisible())
    return 0;
  SmDisplay_SyncCaptureGeneration();
  int drew = 0;
#if SM_NATIVE_RASTER
  drew = g_sm_composed_ready && alpha >= 1 &&
      g_sm_composed_view.width == g_sm_viewport.width &&
      g_sm_composed_view.extra == g_sm_viewport.extra &&
      g_sm_composed_hud == g_sm_video.hud_anchored;
  g_sm_composed_ready = false;
#endif
  if (!drew && SmCustomRendererEnabled())
    drew = SmRendererDraw(g_sm_output, g_sm_viewport, g_sm_video.hud_anchored, alpha);
  if (!drew) {
    memset(g_sm_output, 0, sizeof(g_sm_output));
    for (int y = 0; y < SM_HEIGHT; ++y)
      memcpy(g_sm_output + y * frame_w + g_sm_viewport.extra,
             field + y * 256 * 4, 256 * 4);
  }
  if (drew)
    g_sm_door_visual_drawn = SmRendererApplyDoorPresentation(g_sm_output, g_sm_viewport, alpha);
  if (!overlay)
    SmPauseOptions_DrawTab(g_sm_output,frame_w,frame_w,frame_h);
  if (mod_overlay)
    SmModOverlayRender(g_sm_output, frame_w, frame_w, frame_h, g_sm_viewport.extra);
  if (overlay)
    SmPauseOptions_Render(g_sm_output, frame_w, frame_w, frame_h);
  RtlWidescreenPresent(dst, pitch, (const uint8_t *)g_sm_output, frame_w, frame_h);
  return 1;
}

/* Presentation-only iterations reuse a captured simulation frame, so they
 * are custom-renderer only; without the fps mod the picture is presented
 * in lockstep with the simulation (and vsync stays on). */
static double SmPresentationHzHook(double display_refresh) {
  if (!SmCustomRendererEnabled() || !g_sm_video.fps_enabled)
    return 0;
  return SmPresentationHz(g_sm_video.fps, display_refresh > 0 ? display_refresh : 60);
}

/* A mod may paint over the completed CPU picture after the immutable HD job
 * was sealed. Keep that frame on the native presenter when its pixels differ;
 * otherwise the GPU would reconstruct the world over the laser/map/readouts.
 * Unchanged frames retain HD, including cinematics with registered but idle
 * overlays. No RGB transparency guess or guest state is involved. */
static const SnesHdFrame *SmHdFrame(void) {
  if (g_sm_door_visual_drawn) return NULL;
  const SnesHdFrame *frame = SmRendererHdFrame();
  if (frame && SmModOverlayActive()) {
    SnesHdView view;
    if (!SnesHdFrameView(frame, &view) || view.width != (unsigned)g_sm_viewport.width ||
        view.height != SM_HEIGHT) return NULL;
    for (unsigned y = 0; y < view.height; ++y)
      if (memcmp(view.lines[y].native, g_sm_output + y * view.width, view.width * 4)) return NULL;
  }
  return frame;
}

#if defined(RECOMP_LAUNCHER)
/* Settings exist only for the features this title offers (sm_content.h). */
static const struct RecompLauncherCModProvider *SmMods(void) {
  return SmPresentationSettings(&g_sm_video, kSmVideoConfig);
}
static const SnesWidescreenMod *SmWidescreen(void) {
  return g_sm_content.offers.widescreen ? SmWidescreenDeclaration() : NULL;
}
#endif

/* SM_AUDIO_PROBE=<csv>: production-path measurement. Sampled after guest
 * execution so a trace proves that the saved doorway was crossed, and
 * attributes missing PCM to the transition rather than boot or loading the
 * save itself. Kept in memory until close: frequent small writes can block
 * behind filesystem/antivirus work and create the very underruns being
 * measured. */
static FILE *g_audio_probe;
static void SmCloseAudioProbe(void) {
  if (g_audio_probe) fclose(g_audio_probe);
  g_audio_probe = NULL;
}
/* SM_WRAM_PROBE=<csv> with SM_WRAM_PROBE_ADDRS=<hex addr>[:<1|2>],...: the
 * listed WRAM bytes/words after every guest frame, from the first frame on,
 * for gameplay measurements (Samus pose, speeds, timers). Read-only. */
enum { kWramProbeMax = 32 };
static FILE *g_wram_probe;
static unsigned g_wram_probe_addr[kWramProbeMax], g_wram_probe_width[kWramProbeMax];
static int g_wram_probe_count;
static void SmCloseWramProbe(void) {
  if (g_wram_probe) fclose(g_wram_probe);
  g_wram_probe = NULL;
}
static void SmOpenWramProbe(void) {
  const char *path = getenv("SM_WRAM_PROBE");
  const char *spec = getenv("SM_WRAM_PROBE_ADDRS");
  if (!path || !spec) return;
  while (*spec && g_wram_probe_count < kWramProbeMax) {
    char *end;
    unsigned long addr = strtoul(spec, &end, 16), width = 1;
    if (end == spec || addr + 1 >= 0x20000) break;
    if (*end == ':') width = strtoul(end + 1, &end, 10) == 2 ? 2 : 1;
    g_wram_probe_addr[g_wram_probe_count] = (unsigned)addr;
    g_wram_probe_width[g_wram_probe_count++] = (unsigned)width;
    spec = *end == ',' ? end + 1 : end;
    if (*end != ',') break;
  }
  g_wram_probe = fopen(path, "w");
  if (!g_wram_probe) return;
  setvbuf(g_wram_probe, NULL, _IOFBF, 1024 * 1024);
  fprintf(g_wram_probe, "frame");
  for (int i = 0; i < g_wram_probe_count; ++i)
    fprintf(g_wram_probe, ",%04x", g_wram_probe_addr[i]);
  fprintf(g_wram_probe, "\n");
  atexit(SmCloseWramProbe);
}
static void SmWriteWramProbe(void) {
  fprintf(g_wram_probe, "%d", snes_frame_counter);
  for (int i = 0; i < g_wram_probe_count; ++i) {
    unsigned a = g_wram_probe_addr[i];
    unsigned v = g_ram[a] | (g_wram_probe_width[i] == 2 ? g_ram[a + 1] << 8 : 0);
    fprintf(g_wram_probe, g_wram_probe_width[i] == 2 ? ",%04x" : ",%02x", v);
  }
  fprintf(g_wram_probe, "\n");
}

/* An external close (including Stop Game on a handheld) need not reach
 * desktop shutdown. Publish completed native file writes at the boundary
 * of the real frame. Bracketing just the guest step excludes loading a
 * snapshot, and run-ahead has restored the committed frame by this point.
 * The three files at $70:0010 use two sets of sums and complements. */
enum { kSmFileSize = 0x65c, kSmBatterySize = 0x2000 };
static uint8_t sm_before_files[kSmBatterySize];
static bool sm_observe_save;

static void SmBeforeRunFrame(void) {
  if (g_sm_content.save_before_frame) { g_sm_content.save_before_frame(); return; }
  sm_observe_save = g_sram && g_sram_size == kSmBatterySize &&
      !snes_netplay_active() && !SnesReplaySessionPlaying();
  if (sm_observe_save)
    memcpy(sm_before_files, g_sram, sizeof(sm_before_files));
}

static unsigned SmBatteryWord(const uint8_t *p) {
  return p[0] | (unsigned)p[1] << 8;
}

static void SmCommitNativeSave(void) {
  if (g_sm_content.save_after_frame) { g_sm_content.save_after_frame(); return; }
  if (!sm_observe_save || !g_sram || g_sram_size != kSmBatterySize ||
      !memcmp(sm_before_files, g_sram, sizeof(sm_before_files))) return;
  for (unsigned i = 0; i < 3; i++) {
    unsigned offset = 0x10 + i * kSmFileSize;
    const uint8_t *header = g_sram + 2 * i;
    if (!memcmp(g_sram + offset, sm_before_files + offset, kSmFileSize) &&
        !memcmp(header, sm_before_files + 2 * i, 2) &&
        !memcmp(header + 0x1ff8, sm_before_files + 2 * i + 0x1ff8, 2)) continue;
    uint16_t sum = 0;
    for (unsigned j = 0; j < kSmFileSize; j += 2)
      sum += SmBatteryWord(g_sram + offset + j);
    unsigned inverse = sum ^ 0xffffu;
    if (SmBatteryWord(header) != sum || SmBatteryWord(header + 8) != inverse ||
        SmBatteryWord(header + 0x1ff0) != sum || SmBatteryWord(header + 0x1ff8) != inverse)
      continue;
    if (!RtlTryWriteSram()) {
      fprintf(stderr, "[saves] Could not persist file %c\n", 'A' + i);
      snes_osd_push("Could not write save. Check free space and save again.", 6000);
    }
    break;
  }
}

static void SmAfterRunFrame(const SnesDesktopHostFrameStats *st) {
  SmCommitNativeSave();
  static int wram_probe_checked;
  if (!wram_probe_checked) {
    wram_probe_checked = 1;
    SmOpenWramProbe();
  }
  if (g_wram_probe) SmWriteWramProbe();
  static int probe_checked;
  if (!probe_checked) {
    probe_checked = 1;
    const char *path = getenv("SM_AUDIO_PROBE");
    g_audio_probe = path ? fopen(path, "w") : NULL;
    if (g_audio_probe) {
      setvbuf(g_audio_probe, NULL, _IOFBF, 1024 * 1024);
      fprintf(g_audio_probe, "frame,seconds,guest_ms,state,door_step,room,master,port_clock,guest_anchor,target_anchor,last_guest,last_target,produced,consumed,underflows,occupancy,missing_frames,dropped,output_rate\n");
      atexit(SmCloseAudioProbe);
    }
  }
  if (!g_audio_probe) return;
  AudioTraceStats stats;
  audio_trace_get_stats(&stats);
  Apu *apu = g_snes->apu;
  fprintf(g_audio_probe, "%d,%.6f,%.3f,%u,%04x,%04x,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,%llu,%d\n",
      snes_frame_counter, st->run_seconds, st->guest_seconds * 1000,
      g_ram[0x998] | g_ram[0x999] << 8, g_ram[0x99c] | g_ram[0x99d] << 8,
      g_ram[0x79b] | g_ram[0x79c] << 8,
      (unsigned long long)g_cpu.master_cycles,
      (unsigned long long)apu->portClock, (unsigned long long)apu->portGuestAnchor,
      (unsigned long long)apu->portTargetAnchor, (unsigned long long)apu->portLastGuest,
      (unsigned long long)apu->portLastTarget, (unsigned long long)stats.produced,
      (unsigned long long)stats.consumed, (unsigned long long)stats.output_underflows,
      stats.occupancy_current,
      (unsigned long long)stats.output_missing_frames,
      (unsigned long long)stats.dropped, st->audio_output_rate);
}

static const char *const kInputActions[] = {"Fire missile"};

/* The custom renderer publishes the HD frames; without it there are none. */
static int SmHdMode7Supported(void) { return g_sm_content.offers.hd_mode7; }

static int SmPrepareRom(uint8_t **rom, size_t *size, const char *path, char *reason, size_t cap) {
  return g_sm_content.prepare_rom ? g_sm_content.prepare_rom(rom, size, path, reason, cap) : 1;
}

static const SnesDesktopHostGame kSuperMetroidHost = {
  .display_name = SNESRECOMP_GAME_NAME,
  .rom_name = SNESRECOMP_ROM_DISPLAY_NAME,   /* the ROM is the original's in every title */
  .window_title = SNESRECOMP_GAME_NAME " (Recompiled)",
  .region = SNESRECOMP_ROM_REGION,
  .rom_file = SNESRECOMP_ROM_FILE,
  .expected_sha256_hex = SNESRECOMP_ROM_EXPECTED_SHA256,
  .expected_crc32_hex = SNESRECOMP_ROM_EXPECTED_CRC32,
  .game_id = SNESRECOMP_ROM_GAME_ID,
  .build_version = SNESRECOMP_BUILD_VERSION,
  .env_prefix = "SM",
  .sram_path = "saves/save.srm",   /* battery SRAM: the launcher shows SAVES */
  .game_info = &kSuperMetroidGameInfo,
  .num_players = 1,
  .editable_state_menu_controller = 1,
  .input_action_labels = kInputActions,
  .input_action_count = 1,
  /* Per-game debug server port: 4377 SMW, 4378 Zelda LttP, 4379 MMX, 4380 SM. */
  .debug_port = 4380,
  .widescreen_supported = 0,       /* widescreen is this title's Mods page */
  .msu1_supported = 0,
  .shader_supported = 1,
  .simulation_hz = SM_SIMULATION_HZ,
  .frame_width = 256,
  .frame_height = SM_HEIGHT,

  .create_spc_player = &SmSpcPlayer_Create,
#if defined(RECOMP_LAUNCHER)
  .mods_provider = &SmMods,
  .widescreen_mod = &SmWidescreen,
#endif
  .after_config = &SmAfterConfig,
  /* What this executable plays (sm_content.h). */
  .prepare_rom_with_reason = &SmPrepareRom,
  .on_machine_ready = &SmOnMachineReady,
  .on_reset = &SmOnReset,
  .before_run_frame = &SmBeforeRunFrame,
  .after_run_frame = &SmAfterRunFrame,
  /* Gameplay Diagnostics: the host owns --replay-diagnostic, playback
   * isolation, the audio report, exit status and draining. */
  .replay_session = &kSmReplaySession,
  .keep_pacing_debt = &SmKeepPacingDebt,

  .prepare_frame = &SmPrepareFrame,
  .begin_sim_frame = &SmBeginSimFrame,
  .end_sim_frame = &SmEndSimFrame,
#if SM_NATIVE_RASTER
  .publish_native_field = &SmPublishNativeField,
#endif
  .draw_frame = &SmDrawFrame,
  .hd_frame = &SmHdFrame,
  .hd_mode7_supported = &SmHdMode7Supported,
  .presentation_hz = &SmPresentationHzHook,
  .old_rewind_key = "Shift+F12",
  .window_base_width = &SmDisplay_GetWindowBaseWidth,
  .window_base_height = &SmDisplay_GetWindowBaseHeight,
};

#ifndef __ANDROID__
#undef main   /* desktop: keep plain main() even if SDL_main.h remapped it */
#endif
int main(int argc, char **argv) {
  return snesrecomp_desktop_main(&kSuperMetroidHost, argc, argv);
}
