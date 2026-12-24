/* The direct missile bracket through the REAL load path: the engine's
 * snapshot loader (snesrecomp common_rtl.c, whole), this title's state
 * callbacks (src/sm_rtl.c: SmStateSaveExtra / SmSnapshotPreflight /
 * SmStateLoadExtra / SmOnStateLoaded, SmExecStateSave / SmExecStateLoad), the
 * engine's feature groups (mod_group.c) as the restore observer, and the real
 * unit (src/sm_direct_missile.c via src/mods/sm_mod_support.c).
 *
 * A state saved mid-bracket while the unit was on, loaded while it is off,
 * must come back unwound: SmOnStateLoaded (file/slot/rewind/replay) and
 * SmExecStateLoad (rollback) copy the saved bracket back, so the engine runs
 * the observer after them (common_rtl.h g_rtl_state_restored_observer). Run
 * before them, the bracket would survive with the forced missile selection.
 *
 * Below the loader the machine is simulated (guest = WRAM only); below the
 * groups the hook/operand guards and the certificate are simulated as in
 * sm_mod_units_test.c. Everything between is production code. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_rtl.h"
#include "common_cpu_infra.h"
#include "mod_group.h"
#include "mod_hook.h"
#include "mod_operand.h"
#include "mod_runtime.h"
#include "program_module.h"
#include "program_sources.h"
#include "sm_activity.h"
#include "sm_direct_missile.h"
#include "sm_pause_options.h"
#include "sm_rooms.h"
#include "sm_rtl.h"
#include "sm_spc_player.h"
#include "mods/sm_return_to_title_plugin.h"
#include "snes/cart.h"
#include "snes/snes.h"
#include "snes/cx4.h"
#include "snes/dsp1.h"
#include "snes/msu1.h"
#include "snes/superfx.h"
#include "snes/dsp.h"
#include "snes/ppu.h"
#include "snes/apu.h"

/* ---- the machine: guest = WRAM; a LoROM image for the unit's checks ---- */
enum { kImage = 0x200000 };
static uint8_t image[kImage];
static Cart cart;
static Snes machine;
static Cpu cpu;
static Apu apu;
static Dsp dsp;
static Ppu ppu;
static Dma dma;
Snes *g_snes;
CpuState g_cpu;
int snes_frame_counter;
const RtlGameInfo *g_rtl_game_info;
static uint32_t s_version;
void cpu_saveload(Cpu *c, SaveLoadInfo *s) { (void)c; (void)s; }
void apu_saveload(Apu *a, SaveLoadInfo *s) { (void)a; (void)s; }
void dma_saveload(Dma *d, SaveLoadInfo *s) { (void)d; (void)s; }
void snes_saveload(Snes *snes, SaveLoadInfo *s) {
  uint32_t header[2] = {0x30555050u, PPU_SAVESTATE_REGS_SIZE + PPU_SAVESTATE_MEM_SIZE};
  s->func(s, header, sizeof(header));
  s->func(s, snes->ram, 0x20000);   /* the loader locates WRAM by this pointer */
}
uint32_t snes_saveload_get_version(void) { return s_version; }
void snes_saveload_set_version(uint32_t v) { s_version = v; }
void snes_rebase_master_clock(Snes *snes, uint64_t clock) { (void)snes; (void)clock; }
void snes_refresh_state_get(uint64_t *phase, uint64_t *upto) { *phase = *upto = 0; }
void snes_refresh_state_set(uint64_t phase, uint64_t upto) { (void)phase; (void)upto; }
void apu_port_sched_save(const Apu *a, ApuPortSched *out) { (void)a; memset(out, 0, sizeof(*out)); }
void apu_port_sched_restore(Apu *a, const ApuPortSched *in) { (void)a; (void)in; }
uint8_t dma_hdma_pending_init_get(const Dma *d) { (void)d; return 0; }
void dma_hdma_pending_init_set(Dma *d, uint8_t mask) { (void)d; (void)mask; }
void dsp_output_ring_save(const Dsp *d, DspOutputRing *out) { (void)d; memset(out, 0, sizeof(*out)); }
void dsp_output_ring_restore(Dsp *d, const DspOutputRing *in) { (void)d; (void)in; }
void ppu_rb_residue_get(const Ppu *p, PpuRollbackResidue *out) { (void)p; memset(out, 0, sizeof(*out)); }
void ppu_rb_residue_set(Ppu *p, const PpuRollbackResidue *in) { (void)p; (void)in; }
size_t interp_bridge_rb_state_size(void) { return 0; }
void interp_bridge_rb_state_save(void *out) { (void)out; }
void interp_bridge_rb_state_load(const void *in) { (void)in; }
void InterpExecutionObserveCpu(void) {}
void InterpExecutionRebaseCpu(void) {}
void PpuResetWidescreenOamHistory(Ppu *p) { (void)p; }
void RtlApuLock(void) {}
void RtlApuUnlock(void) {}
void snes_mod_audio_stop_all(void) {}
void SnesReplaySessionStateLoaded(void) {}
bool msu1_enabled(void) { return false; }
void msu1_save_state(uint8_t out[MSU1_STATE_SIZE]) { memset(out, 0, MSU1_STATE_SIZE); }
bool msu1_state_valid(const uint8_t *state, size_t size) { (void)state; (void)size; return false; }
bool msu1_load_state(const uint8_t *state, size_t size) { (void)state; (void)size; return false; }
void msu1_state_absent(void) {}
void cx4_state_restored(Cx4 *c) { (void)c; }
void cx4_saveload_clock(Cx4 *c, struct SaveLoadInfo *s) { (void)c; (void)s; }
void dsp1_saveload_clock(Dsp1 *d, struct SaveLoadInfo *s) { (void)d; (void)s; }
void superfx_state_restored(SuperFx *f) { (void)f; }
bool superfx_semantic_progress_valid(const SuperFxSemanticProgress *p) { (void)p; return true; }

/* ---- the title's other restored host state, neutral here --------------- */
unsigned SmActivityExtra(void) { return 0; }
bool SmActivityExtraValid(unsigned extra) { return extra == 0; }
void SmActivityRestore(unsigned extra) { (void)extra; }
static bool pause_active;
bool SmPauseOptions_IsActive(void) { return pause_active; }
void SmPauseOptions_SetActive(bool active) { pause_active = active; }
unsigned SmPauseOptions_Cursor(void) { return 0; }
bool SmPauseOptions_CursorValid(unsigned row) { return row < 8; }
void SmPauseOptions_RestoreCursor(unsigned row) { (void)row; }
uint32_t SmQuitFileSelectState(void) { return 0; }
bool SmQuitFileSelectStateValid(uint32_t state) { return state == 0; }
void SmQuitFileSelectRestore(uint32_t state) { (void)state; }
size_t SmRoomsStateBound(void) { return 4; }
size_t SmRoomsSave(void *out, size_t capacity) { if (capacity < 4) return 0; memset(out, 0x5A, 4); return 4; }
bool SmRoomsValidate(const void *in, size_t size) { return size == 4 && ((const uint8_t *)in)[0] == 0x5A; }
bool SmRoomsLoad(const void *in, size_t size) { return SmRoomsValidate(in, size); }
size_t SmSpcPlayer_StateSize(void) { return 0; }
size_t SmSpcPlayer_SaveState(void *out, size_t capacity) { (void)out; (void)capacity; return 0; }
int SmSpcPlayer_LoadState(const void *in, size_t size) { (void)in; (void)size; return 1; }

/* ---- below the feature groups: guards and certificate ------------------ */
static bool routine_changed;   /* GrappleBeamFunc_Inactive ($9B:C4F0) differs */
static uint64_t generation = 1;
uint8_t *cart_getRomPtr(Cart *c, uint8_t bank, uint16_t adr) {
  if (!(adr & 0x8000)) return NULL;
  uint32_t offset = (uint32_t)(bank & 0x7F) * 0x8000u + (adr & 0x7FFFu);
  return offset < (uint32_t)c->romSize ? c->rom + offset : NULL;
}
uint64_t snes_loaded_image_generation(void) { return generation; }
bool snes_mod_hook_hold(uint32 pc24, bool hold) { (void)pc24; (void)hold; return true; }
SnesModHookState snes_mod_hook_probe(uint32 pc24, char *reason, size_t cap) {
  (void)pc24; if (reason && cap) reason[0] = 0; return SNES_MOD_HOOK_LIVE;
}
unsigned snes_mod_hook_revalidate_counts(unsigned *restored) { if (restored) *restored = 0; return 0; }
void snes_mod_hook_disarm_all(void) {}
bool snes_mod_operand_hold(uint32 pc24, uint16 value, bool hold) { (void)pc24; (void)value; (void)hold; return true; }
bool snes_mod_operand_hold_reviewed(uint32 pc24, uint16 value, bool hold) { (void)pc24; (void)value; (void)hold; return true; }
SnesModOperandState snes_mod_operand_probe_reviewed(uint32 pc24, SnesModOperandGuardAccept accept, void *context,
    unsigned *accepted, char *reason, size_t cap, int32_t *requested) {
  (void)pc24; (void)accept; (void)context; (void)reason; (void)cap;
  if (accepted) *accepted = 0;
  if (requested) *requested = -1; return SNES_MOD_OPERAND_LIVE;
}
unsigned snes_mod_operand_revalidate_counts(unsigned *restored) { if (restored) *restored = 0; return 0; }
void snes_mod_operand_clear_all(void) {}
int snes_program_sources_code_state(uint32_t pc24, uint32_t offset, char *reason, size_t cap) {
  (void)offset;
  if (routine_changed && (pc24 & 0x7FFFFF) == 0x1BC4F0) {
    snprintf(reason, cap, "GrappleBeamFunc_Inactive's certified bytes differ");
    return 0;
  }
  return 1;
}
/* No title of this test declares reviewed differences. */
bool snes_mod_hook_hold_reviewed(uint32 pc24, bool hold) { (void)pc24; (void)hold; return true; }
SnesModHookState snes_mod_hook_probe_reviewed(uint32 pc24, SnesModHookGuardAccept accept, void *context,
                                              unsigned *accepted, char *reason, size_t cap) {
  (void)accept; (void)context; if (accepted) *accepted = 0;
  return snes_mod_hook_probe(pc24, reason, cap);
}
int snes_program_sources_code_state_accepting(uint32_t pc24, uint32_t offset, SnesSourceSpanAccept accept,
                                              void *context, char *reason, size_t cap) {
  (void)accept; (void)context; return snes_program_sources_code_state(pc24, offset, reason, cap);
}
int snes_program_sources_loaded_image_is(const uint8_t sha256[32]) { (void)sha256; return -1; }
/* Never asked: this test hands over the reference bytes, no digest. */
int snes_program_sources_image_is(const uint8_t *image, size_t size, const uint8_t sha256[32]) {
  (void)image; (void)size; (void)sha256; return -1;
}
int snes_program_module_add_select_listener(SnesProgramModuleListener l) { (void)l; return 1; }
/* sm_mod_support.c's other neighbours. */
void host_report_breadcrumb(const char *fmt, ...) { (void)fmt; }
int snes_mod_register_reset_callback(SNESModActivationCallback fn) { (void)fn; return 1; }
int snes_mod_runtime_feature_option_value_c(const char *p, const char *f, const char *o, char *out, uint32_t cap) {
  (void)p; (void)f; (void)o; (void)out; (void)cap; return 0;
}
void SmItemLayoutReset(void) {}

/* ---- the scenario ------------------------------------------------------- */
static void Put(unsigned a, uint16_t v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }
static uint16_t Get(unsigned a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void Edit(bool changed) {   /* an image edit that changes (or restores) $9B:C4F0 */
  routine_changed = changed; ++generation;
  snes_mod_group_revalidate(NULL, NULL, NULL, NULL);
}
/* Mid-bracket, as SmDirectMissileBeginHook leaves it: the player's selection
 * (3) and cancel flag (1) saved, the missile (1) forced in. */
static void OpenBracket(void) {
  Put(0x9D2, 3); Put(0xA04, 1); Put(0x8F, 0x0040); Put(0xE00, 0x0011);
  SmDirectMissileState *s = &g_sm_direct_missile;
  memset(s, 0, sizeof(*s));
  s->active = 1; s->selection = 3; s->cancel = 1; s->new_keys = 0x0040; s->filtered = 0x0011;
  Put(0x9D2, 1); Put(0xA04, 0); Put(0x8F, 0x2040);
}
static void Scramble(void) {       /* the live machine before the load */
  memset(&g_sm_direct_missile, 0, sizeof(g_sm_direct_missile));
  Put(0x9D2, 5); Put(0xA04, 0); Put(0x8F, 0); Put(0xE00, 0);
}

int main(void) {
  for (size_t i = 0; i < kImage; ++i) image[i] = (uint8_t)(i * 7 + 3);
  cart.rom = image; cart.romSize = kImage; cart.romImageSize = kImage;
  machine.cart = &cart; machine.cpu = &cpu; machine.apu = &apu; machine.dma = &dma;
  machine.ppu = &ppu; machine.ram = g_ram; apu.dsp = &dsp;
  g_snes = &machine;
  assert(snes_mod_group_set_reference_image(image, kImage));
  static const RtlGameInfo game = {
    .state_save_extra = SmStateSaveExtra, .state_load_extra = SmStateLoadExtra,
    .on_state_loaded = SmOnStateLoaded, .snapshot_preflight = SmSnapshotPreflight,
    .exec_state_bound = SmExecStateBound, .exec_state_save = SmExecStateSave,
    .exec_state_load = SmExecStateLoad,
  };
  g_rtl_game_info = &game;
  g_rtl_state_restored_observer = snes_mod_group_state_restored;   /* as the desktop host */

  SmDirectMissileReset();                         /* arms the unit */
  assert(SmDirectMissileLive());
  static unsigned char snapshot[1 << 18], rollback[1 << 18];

  /* 1. Savestate / rewind / replay: RtlLoadSnapshotFromMemory. */
  OpenBracket();
  size_t n = RtlSaveSnapshotToMemory(snapshot, sizeof(snapshot));
  assert(n > 0);
  Scramble();
  Edit(true);                                     /* the unit goes off */
  assert(!SmDirectMissileLive());
  assert(RtlLoadSnapshotFromMemory(snapshot, n));
  assert(!g_sm_direct_missile.active);            /* SmOnStateLoaded restored it; then unwound */
  assert(Get(0x9D2) == 3 && Get(0xA04) == 1 && Get(0x8F) == 0x0040 && Get(0xE00) == 0x0011);

  /* 2. File (slot) load: RtlLoadSnapshot. */
  Edit(false);
  assert(SmDirectMissileLive());
  OpenBracket();
  assert(RtlSaveSnapshot("sm_state_restore.sav"));
  Scramble();
  Edit(true);
  assert(RtlLoadSnapshot("sm_state_restore.sav"));
  remove("sm_state_restore.sav");
  assert(!g_sm_direct_missile.active && Get(0x9D2) == 3 && Get(0xA04) == 1);

  /* 3. Rollback: SmExecStateLoad restores the bracket after the guest. */
  Edit(false);
  OpenBracket();
  n = RtlRollbackSaveToMemory(rollback, sizeof(rollback));
  assert(n > 0);
  Scramble();
  Edit(true);
  assert(RtlRollbackLoadFromMemory(rollback, n));
  assert(!g_sm_direct_missile.active && Get(0x9D2) == 3 && Get(0xA04) == 1 && Get(0x8F) == 0x0040);

  /* 4. Unit on: the restored bracket is kept, untouched. */
  Edit(false);
  OpenBracket();
  n = RtlSaveSnapshotToMemory(snapshot, sizeof(snapshot));
  Scramble();
  assert(RtlLoadSnapshotFromMemory(snapshot, n));
  assert(g_sm_direct_missile.active && Get(0x9D2) == 1 && Get(0xA04) == 0);

  puts("sm state restore: direct missile bracket unwound after the title's restore on every path PASS");
  return 0;
}
