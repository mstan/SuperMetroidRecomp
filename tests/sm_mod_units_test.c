/* Feature units (src/mods/sm_mod_support.c) against the engine's REAL feature
 * group decision (snesrecomp runner/src/mod_group.c) and the real plugins that
 * share a hook (movement respin / quick-morph at $91:81A9), the direct missile
 * action and the item-layout units.
 *
 * The engine pieces below mod_group -- per-site hook/operand guards and the
 * source certificate -- are simulated here: each hook can be refused (its guard
 * bytes differ) and each declared routine reported changed, exactly the probe
 * results mod_group consumes. Those pieces are tested for real in snesrecomp
 * tests/v2/test_mod_groups.py, test_mod_hook.py and test_mod_operand.py.
 *
 * Covers: a unit off for each objective reason (hook refused, routine changed,
 * ROM data differs, RAM claimed by the content) with a one-line reason; the
 * unit's live flag written by the decision; a hook shared by an on unit and
 * an off unit firing for the on unit only; the off callback unwinding the
 * direct missile bracket before guest code resumes; units coming back when
 * their checks hold again; a mod-plan reset; an undeclared hook as a build
 * defect that turns its unit off without aborting. Nothing is refused for
 * writing guest RAM or the in-memory image (owner rule 2026-11-24). */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_rtl.h"
#include "mod_group.h"
#include "mod_hook.h"
#include "mod_operand.h"
#include "mod_runtime.h"
#include "program_module.h"
#include "program_sources.h"
#include "runner_input.h"
#include "snes_overlay_draw.h"
#include "sm_direct_missile.h"
#include "sm_mod_support.h"
#include "sm_movement_plugins.h"
#include "sm_site_code.h"
#include "sm_content.h"
#include "sm_host_units.h"
#include "sm_video.h"
#include "widescreen_mod.h"
#include "snes/cart.h"
#include "snes/snes.h"

/* ── the machine: a 3 MiB LoROM image and its verified reference ─────────── */
enum { kImage = 0x300000 };
static uint8_t image[kImage], reference[kImage];
static Cart cart;
static Snes machine;
Snes *g_snes;
uint8 g_ram[0x20000];
static uint64_t generation = 1;
uint8_t *cart_getRomPtr(Cart *c, uint8_t bank, uint16_t adr) {
  if (!(adr & 0x8000)) return NULL;
  uint32_t offset = (uint32_t)(bank & 0x7F) * 0x8000u + (adr & 0x7FFFu);
  return offset < (uint32_t)c->romSize ? c->rom + offset : NULL;
}
uint64_t snes_loaded_image_generation(void) { return generation; }
static uint32_t lorom(uint32_t pc24) { return ((pc24 >> 16) & 0x7F) * 0x8000u + (pc24 & 0x7FFF); }

/* ── simulated per-site guards and certificate ───────────────────────────── */
enum { kMax = 128 };
static uint32_t refused[kMax], changed[kMax];
static unsigned refused_n, changed_n;
static struct { uint32_t pc; int holds; } holds[kMax];
static unsigned holds_n;
static bool in(const uint32_t *list, unsigned n, uint32_t pc) {
  for (unsigned i = 0; i < n; ++i) if ((list[i] & 0x7FFFFF) == (pc & 0x7FFFFF)) return true;
  return false;
}
static void set(uint32_t *list, unsigned *n, uint32_t pc, bool on) {
  for (unsigned i = 0; i < *n; ++i)
    if ((list[i] & 0x7FFFFF) == (pc & 0x7FFFFF)) { if (!on) list[i] = list[--*n]; return; }
  if (on) { assert(*n < kMax); list[(*n)++] = pc; }
}
static int *hold_slot(uint32_t pc) {
  for (unsigned i = 0; i < holds_n; ++i) if ((holds[i].pc & 0x7FFFFF) == (pc & 0x7FFFFF)) return &holds[i].holds;
  assert(holds_n < kMax);
  holds[holds_n].pc = pc; holds[holds_n].holds = 0;
  return &holds[holds_n++].holds;
}
static bool held(uint32_t pc) { return *hold_slot(pc) > 0; }
static const uint32_t kUndeclared = 0x80DEAD;

bool snes_mod_hook_hold(uint32 pc24, bool hold) {
  int *h = hold_slot(pc24);
  *h += hold ? 1 : -1;
  assert(*h >= 0);
  return true;
}
SnesModHookState snes_mod_hook_probe(uint32 pc24, char *reason, size_t cap) {
  if ((pc24 & 0x7FFFFF) == (kUndeclared & 0x7FFFFF)) return SNES_MOD_HOOK_UNDECLARED;
  if (in(refused, refused_n, pc24)) {
    snprintf(reason, cap, "the loaded image holds other bytes at $%06X", (unsigned)pc24);
    return SNES_MOD_HOOK_REFUSED;
  }
  return SNES_MOD_HOOK_LIVE;
}
unsigned snes_mod_hook_revalidate_counts(unsigned *restored) { if (restored) *restored = 0; return 0; }
void snes_mod_hook_disarm_all(void) {}
bool snes_mod_operand_hold(uint32 pc24, uint16 value, bool hold) { (void)pc24; (void)value; (void)hold; return true; }
bool snes_mod_operand_hold_reviewed(uint32 pc24, uint16 value, bool hold) { (void)pc24; (void)value; (void)hold; return true; }
SnesModOperandState snes_mod_operand_probe_reviewed(uint32 pc24, SnesModOperandGuardAccept accept, void *context,
    unsigned *accepted, char *reason, size_t cap, int32_t *requested) {
  (void)pc24; (void)accept; (void)context; (void)reason; (void)cap;
  if (accepted) *accepted = 0;
  if (requested) *requested = -1;
  return SNES_MOD_OPERAND_LIVE;
}
unsigned snes_mod_operand_revalidate_counts(unsigned *restored) { if (restored) *restored = 0; return 0; }
void snes_mod_operand_clear_all(void) {}
/* The certificate: sites listed in sm_site_code.c have no certified routine
 * (tests/sm_source_cover_test.c proves that list against the real generated
 * certificate); every other site and routine is certified, changed when the
 * test says so. */
static bool uncertified_site(uint32_t pc24) {
  for (size_t i = 0; i < kSmSiteCodeCount; ++i)
    if (((kSmSiteCode[i].site ^ pc24) & 0x7FFFFF) == 0) return true;
  return false;
}
int snes_program_sources_code_state(uint32_t pc24, uint32_t offset, char *reason, size_t cap) {
  if (offset != UINT32_MAX && uncertified_site(pc24)) { snprintf(reason, cap, "no certified routine"); return -3; }
  if (in(changed, changed_n, pc24)) { snprintf(reason, cap, "certified bytes differ"); return 0; }
  return 1;
}
/* No title of this test declares reviewed differences. */
bool snes_mod_hook_hold_reviewed(uint32 pc24, bool hold) { (void)pc24; (void)hold; assert(false); return false; }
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

/* What the host units (src/sm_host_units.c) act on when they leave. */
static unsigned rooms_resets, pause_closes;
static bool pause_active;
void SmRoomsReset(void) { ++rooms_resets; }
bool SmPauseOptions_IsActive(void) { return pause_active; }
void SmPauseOptions_SetActive(bool active) { if (pause_active && !active) ++pause_closes; pause_active = active; }
bool SmActivityNetworkWide(void) { return false; }
/* Views from elsewhere: a netplay activity view or a replay recorded wide. */
static int forced_view_width;
void SmActivityViewport(SmViewport *view) { (void)view; }
void SmReplayViewport(SmViewport *view) {
  if (forced_view_width) {
    view->width = forced_view_width; view->extra = (forced_view_width - 256) / 2;
    view->enhanced = forced_view_width > 256;
  }
}
/* What the host does with the frame size SmPrepareFrame reports when the
 * game hands it the PPU field (custom renderer not drawing): read frame_w
 * pixels per row out of the 256-wide field. True when every presented row is
 * the field's row (the stride matches). */
static bool presented_rows_match_field(int frame_w) {
  static uint32_t field[256 * 224];
  for (unsigned y = 0; y < 224; ++y)
    for (unsigned x = 0; x < 256; ++x) field[y * 256 + x] = y << 16 | x;
  for (unsigned y = 0; y < 224; ++y) {
    size_t at = (size_t)y * (size_t)frame_w;
    if (at + 256 > 256u * 224u || field[at] != (y << 16) || field[at + 255] != (y << 16 | 255))
      return false;
  }
  return true;
}
static unsigned extra_activity;
unsigned SmActivityRequestedExtra(void) { return extra_activity; }
bool SmRendererNeedsSightMask(void) { return false; }
static char last_breadcrumb[256];
void host_report_breadcrumb(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  vsnprintf(last_breadcrumb, sizeof(last_breadcrumb), fmt, args);
  va_end(args);
}

/* ── the mod runtime the plugins register with ───────────────────────────── */
static struct { const char *id; SNESModActivationCallback fn; } plugins[64];
static unsigned plugin_n;
static SNESModActivationCallback resets[32];
static unsigned reset_n;
static SNESModInputTransform transforms[8];
static unsigned transform_n;
int snes_mod_register_activation_plugin(const char *id, SNESModActivationCallback fn) {
  assert(plugin_n < 64); plugins[plugin_n].id = id; plugins[plugin_n++].fn = fn; return 1;
}
int snes_mod_register_presentation_plugin(const char *id, SNESModActivationCallback fn) {
  return snes_mod_register_activation_plugin(id, fn);
}
int snes_mod_register_reset_callback(SNESModActivationCallback fn) { assert(reset_n < 32); resets[reset_n++] = fn; return 1; }
int snes_mod_register_input_transform(SNESModInputTransform fn) { assert(transform_n < 8); transforms[transform_n++] = fn; return 1; }
int snes_mod_runtime_feature_option_value_c(const char *p, const char *f, const char *o, char *out, uint32_t cap) {
  (void)p; (void)f;
  if (!strcmp(o, "air-morph")) { snprintf(out, cap, "true"); return 1; }
  return 0;
}
/* The title has the item swap (title.json builtin_mods). */
static bool swap_offered = true;
int snes_mod_runtime_builtin_offered_c(const char *p, const char *f) {
  return swap_offered || strcmp(p, "super-metroid.balance-fixes") || strcmp(f, "swap-spring-xray");
}
static bool dread_selected;
int snes_mod_runtime_feature_enabled_c(const char *p, const char *f) {
  return dread_selected && !strcmp(p, "super-metroid.controls") && !strcmp(f, "dread-shoulders");
}
static void Activate(const char *id) {
  for (unsigned i = 0; i < plugin_n; ++i) if (!strcmp(plugins[i].id, id)) { plugins[i].fn(); return; }
  assert(!"missing activation plugin");
}
/* What mod_runtime_activate_plugins does before activating a plan. */
static void PlanReset(void) {
  snes_mod_group_reset();
  for (unsigned i = 0; i < reset_n; ++i) resets[i]();
  transform_n = 0;
}

uint32 SmMoveTransitionHook(CpuState *, uint32);
uint32 SmItemLayoutHeaderHook(CpuState *, uint32);
uint32_t SmDirectMissileBeginHook(CpuState *, uint32_t);

static void Put(unsigned a, uint16_t v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }
static uint16_t Get(unsigned a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void Revalidate(void) { ++generation; snes_mod_group_revalidate(NULL, NULL, NULL, NULL); }
static bool Reason(const char *unit, const char *needle) {
  const char *r = SmModUnitReason(unit);
  return r && strstr(r, needle) != NULL;
}

#if defined(SM_TEST_PLAIN_CONTENT)
/* A title without the host enhancements and without the item swap. */
const SmContent g_sm_content = {.snapshot_prefix = "tst-", .offers = {0}};
static void CheckPlainContent(void) {
  swap_offered = false;
  /* Every setting a player of the other executable may have saved. */
  g_sm_video.enhanced = g_sm_video.fps_enabled = true;
  g_sm_video.aspect = SM_ASPECT_16_9;
  g_sm_video.connected_rooms = g_sm_video.seamless = true;
  extra_activity = 64;
  PlanReset();
  SmHostUnitsStart();
  assert(!strncmp(last_breadcrumb, "custom renderer: 0 ", 19));
  for (unsigned i = 0; i < SM_HOST_UNIT_COUNT; ++i) {
    /* Absent: never requested, so neither on nor off with a reason. */
    assert(snes_mod_group_find(SmHostUnitName((SmHostUnit)i)) < 0);
    assert(!SmHostUnitLive((SmHostUnit)i) && !SmHostUnitOffReason((SmHostUnit)i));
  }
  assert(!SmConnectedRoomsEnabled() && !SmSeamlessEnabled());
  /* The frame is the PPU field's width, whatever is saved or was recorded. */
  assert(!SmVideoPresented().enhanced && !SmVideoPresented().fps_enabled);
  for (forced_view_width = 0; forced_view_width <= 400; forced_view_width += 400) {
    SmViewport view = SmPresentedViewport(1280, 720);
    assert(view.width == 256 && view.extra == 0 && !view.enhanced && presented_rows_match_field(view.width));
  }
  forced_view_width = 0;
  /* No widescreen declaration (main.c SmWidescreen): no Mods entry for it. */
  assert(!SnesWidescreenModProvider(NULL));
  /* No swap, no units for it -- and nothing off on content that edits the
   * items' data. */
  assert(snes_mod_group_find("item-layout save continuity") < 0);
  image[lorom(0x84EF03)] ^= 0xFF; Revalidate();
  assert(snes_mod_group_off_count() == 0 && SmDirectMissileLive());
}
#endif

int main(void) {
  for (size_t i = 0; i < kImage; ++i) image[i] = (uint8_t)(i * 7 + 3);
  memcpy(reference, image, kImage);
  cart.rom = image; cart.romSize = kImage; cart.romImageSize = kImage;
  machine.cart = &cart; g_snes = &machine;
  assert(snes_mod_group_set_reference_image(reference, kImage));
#if defined(SM_TEST_PLAIN_CONTENT)
  CheckPlainContent();
  puts("plain content: no host units, stock frame, no item-swap units");
  return 0;
#endif
  CpuState cpu = {0}; cpu.ram = g_ram;

  /* Before anything is requested no host unit is wanted, so none has a
   * reason to be off. */
  for (unsigned i = 0; i < SM_HOST_UNIT_COUNT; ++i)
    assert(!SmHostUnitLive((SmHostUnit)i) && !SmHostUnitOffReason((SmHostUnit)i));

  /* A plan activation: the reset callbacks request the always-on units
   * (direct missile, item-layout continuity), then the plan's features. */
  PlanReset();
  assert(SmDirectMissileLive() && SmModUnitLive("item-layout save continuity"));

  /* ---- a hook shared by two units: respin and quick-morph ($91:81A9) ---- */
  Activate("super-metroid.movement.respin");
  Activate("super-metroid.movement.quick-morph");
  assert(SmModUnitLive("respin") && SmModUnitLive("quick-morph"));
  assert(held(0x9181A9) && held(0x91FC99));
  assert(transform_n == 1);   /* the air-morph input transform */
  /* Content with no RAM manifest may use all RAM the original never uses:
   * quick-morph's scratch $0B28 makes it off; respin needs none. */
  snes_mod_group_set_content_ram("Test Content", true, NULL, 0, NULL, 0);
  assert(!SmModUnitLive("quick-morph") && SmModUnitLive("respin"));
  assert(Reason("quick-morph", "$7E:0B28") && Reason("quick-morph", "Test Content"));
  assert(held(0x9181A9));   /* respin still holds the shared hook */
  /* Crouched with Down held: quick-morph would count in $0B28. It is off, so
   * the shared hook leaves its RAM alone; respin is not triggered either. */
  Put(0x998, 8); Put(0x9A2, 0x0004); Put(0x9AC, 0x0400); Put(0x9B4, 0x0080); Put(0x9B8, 0x0040);
  Put(0x8B, 0x0400); Put(0x8F, 0); g_ram[0xA1F] = 5; Put(0xA1C, 0x35); Put(0xB28, 0);
  assert(SmMoveTransitionHook(&cpu, 0x9181A9) == 0 && Get(0xB28) == 0);
  /* Its input transform passes input through while it is off. */
  SnesModInputContext ctx = {.player = 0, .wram = g_ram};
  g_ram[0xA1F] = 2; uint16_t pad = SNES_PAD_L | SNES_PAD_DOWN;
  assert(transforms[0](pad, &ctx) == pad);
  g_ram[0xA1F] = 5;
  /* A manifest that frees $0B28 brings it back by itself. */
  SnesModRamRange free_ram[] = {{0x7E0B00, 0x7E0B2F}};
  snes_mod_group_set_content_ram("Test Content", true, free_ram, 1, NULL, 0);
  assert(SmModUnitLive("quick-morph") && SmModUnitLive("respin"));
  assert(SmMoveTransitionHook(&cpu, 0x9181A9) == 0 && Get(0xB28) == 1);
  g_ram[0xA1F] = 2;
  assert(transforms[0](pad, &ctx) != pad);   /* live: the air-morph chord maps */
  /* Respin's other hook refused (image edit): respin off as a whole, its
   * $91:FC99 released; quick-morph keeps the shared hook live and respin's
   * behaviour does not run through it. */
  set(refused, &refused_n, 0x91FC99, true); Revalidate();
  assert(!SmModUnitLive("respin") && SmModUnitLive("quick-morph"));
  assert(Reason("respin", "$91FC99") && !held(0x91FC99) && held(0x9181A9));
  g_ram[0xA1F] = 2; Put(0xB36, 2); Put(0x8F, 0x0080); Put(0x8B, 0); Put(0xA1C, 0x29); Put(0xA28, 0);
  assert(SmMoveTransitionHook(&cpu, 0x9181A9) == 0 && Get(0xA28) == 0);
  set(refused, &refused_n, 0x91FC99, false); Revalidate();
  assert(SmModUnitLive("respin") && held(0x91FC99));
  assert(SmMoveTransitionHook(&cpu, 0x9181A9) == 0x9181E2 && Get(0xA28) == 0x19);
  snes_mod_group_set_content_ram(NULL, false, NULL, 0, NULL, 0);   /* the original */

  /* ---- direct missile: routine changed mid-bracket unwinds at once ------- */
  SmDirectMissileReset();
  assert(SmDirectMissileLive() && held(0x90DD3D) && held(0x90DD5F));
  Put(0x998, 8); Put(0xA78, 0); Put(0xD32, 0xC4F0); Put(0x9C6, 5); Put(0x9D2, 3); Put(0xA04, 3);
  Put(0x9B2, 0x40); Put(0x8F, 0x8000); Put(0xE00, 0x2000);
  uint32_t in_word = SnesInputPackSeat(0x1000, 0); SmDirectMissileFrame(&in_word);
  SmDirectMissileBeginHook(&cpu, 0x90DD3D);
  assert(g_sm_direct_missile.active && Get(0x9D2) == 1 && Get(0xA04) == 0 && Get(0x8F) == 0x8040);
  set(changed, &changed_n, 0x9BC4F0, true); Revalidate();   /* GrappleBeamFunc_Inactive edited */
  assert(!SmDirectMissileLive() && !g_sm_direct_missile.active);
  assert(Get(0x9D2) == 3 && Get(0xA04) == 3 && Get(0x8F) == 0x8000 && Get(0xE00) == 0x2000);
  assert(!held(0x90DD3D) && !held(0x90DD5F));
  assert(Reason("direct missile action", "$9BC4F0"));
  set(changed, &changed_n, 0x9BC4F0, false); Revalidate();
  assert(SmDirectMissileLive() && held(0x90DD3D));

  /* ---- item layout: fixed ROM data compared with the original ----------- */
  Activate("super-metroid.balance-fixes.swap-spring-xray");
  assert(SmModUnitLive("swap-spring-xray") && SmModUnitLive("item-layout save continuity"));
  image[lorom(0x84EF03)] ^= 0xFF; Revalidate();
  assert(!SmModUnitLive("swap-spring-xray") && !SmModUnitLive("item-layout save continuity"));
  assert(Reason("swap-spring-xray", "$84EF03") && !held(0x8484AD));
  cpu.m_flag = cpu.x_flag = 0; cpu.Y = 0; cpu.A = 0xEF03; Put(0x1DC7, 0x96);
  assert(SmItemLayoutHeaderHook(&cpu, 0x8484AD) == 0 && cpu.A == 0xEF03);
  image[lorom(0x84EF03)] ^= 0xFF; Revalidate();
  assert(SmModUnitLive("swap-spring-xray") && held(0x8484AD));
  SmItemLayoutHeaderHook(&cpu, 0x8484AD);
  assert(cpu.A == 0xEF03 + 12);   /* swapped */

  /* ---- a site no certified routine covers: the unit relies on the original
   * routine around it (sm_site_code.c), compared with the verified original */
  static const uint32_t magnet_like[] = {0x86EFE0};
  bool magnet_live = false;
  SmModArmHooksLive("magnet-like", magnet_like, 1, &magnet_live);
  assert(magnet_live);
  SmModSummary("magnet-like", "charging, %s", "normal");
  image[lorom(0x86EFE2)] ^= 0xFF; Revalidate();   /* a changed JSL after the hook */
  assert(!magnet_live && Reason("magnet-like", "original code $86EF89+306"));
  image[lorom(0x86EFE2)] ^= 0xFF; Revalidate();
  assert(magnet_live);
  /* A changed certified routine containing a site turns its unit off. */
  static const uint32_t covered[] = {0x909771};
  bool covered_live = false;
  SmModArmHooksLive("covered-site", covered, 1, &covered_live);
  assert(covered_live);
  set(changed, &changed_n, 0x909771, true); Revalidate();
  assert(!covered_live && Reason("covered-site", "$909771"));
  set(changed, &changed_n, 0x909771, false); Revalidate();
  assert(covered_live);
  SmModWithdrawUnit("covered-site");

  /* ---- the run report: one on-line naming every live unit with its
   * configuration; nothing for units that are off ------------------------- */
  {
    FILE *f = fopen("sm_mod_units_report.txt", "w+");
    assert(f);
    image[lorom(0x86EFE2)] ^= 0xFF; Revalidate();   /* magnet-like off */
    snes_mod_group_report(f);
    rewind(f);
    char text[4096] = {0};
    size_t got = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    remove("sm_mod_units_report.txt");
    text[got] = 0;
    assert(!strstr(text, "magnet-like (charging"));
    assert(strstr(text, "[mods] off: magnet-like -- original code $86EF89+306"));
    image[lorom(0x86EFE2)] ^= 0xFF; Revalidate();
    f = fopen("sm_mod_units_report.txt", "w+");
    assert(f);
    snes_mod_group_report(f);
    rewind(f);
    got = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    remove("sm_mod_units_report.txt");
    text[got] = 0;
    assert(strstr(text, "magnet-like (charging, normal)"));
  }
  SmModWithdrawUnit("magnet-like");

  /* ---- a state restore keeps verdicts and unwinds what it brought back
   * into a unit that is off: a snapshot saved mid-bracket while direct missile
   * was on, from this session or a file, loaded while it is off, is unwound
   * before guest code resumes ------------------------------------------------ */
  set(changed, &changed_n, 0x9BC4F0, true); Revalidate();
  assert(!SmDirectMissileLive());
  for (int from_file = 0; from_file < 2; ++from_file) {
    g_sm_direct_missile.active = true;        /* what the snapshot restored */
    Put(0x9D2, 1); Put(0xA04, 0);
    snes_mod_group_state_restored(from_file);
    assert(!SmDirectMissileLive() && !g_sm_direct_missile.active);
  }
  set(changed, &changed_n, 0x9BC4F0, false); Revalidate();
  assert(SmDirectMissileLive());

  /* ---- host units leave for real at the frame boundary ------------------- */
  g_sm_video.connected_rooms = true;
  /* The machine's start: the log line is written once the units are decided. */
  SmHostUnitsStart();
  assert(!strncmp(last_breadcrumb, "custom renderer: 1 aspect=", 26));
  assert(SmHostUnitLive(SM_HOST_RENDERER) && SmHostUnitLive(SM_HOST_ROOMS) &&
         SmHostUnitLive(SM_HOST_PAUSE_TAB));
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 0 && pause_closes == 0);
  set(changed, &changed_n, 0xA08FD4, true); Revalidate();   /* EnemyMain, run by resident rooms */
  assert(!SmHostUnitLive(SM_HOST_ROOMS) && SmHostUnitOffReason(SM_HOST_ROOMS) &&
         strstr(SmHostUnitOffReason(SM_HOST_ROOMS), "$A08FD4"));
  assert(rooms_resets == 0);                 /* not in the middle of the edit */
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 1);                 /* at the boundary: residents dropped */
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 1);                 /* once per transition */
  /* A state restore while the unit is off: rooms the snapshot carried are
   * dropped again before guest code runs. */
  snes_mod_group_state_restored(false);
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 2);
  set(changed, &changed_n, 0xA08FD4, false); Revalidate();
  assert(SmHostUnitLive(SM_HOST_ROOMS));
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 2);
  /* The renderer it needs goes off: connected rooms leaves too. */
  set(changed, &changed_n, 0x8884B9, true); Revalidate();
  assert(!SmHostUnitLive(SM_HOST_RENDERER) && !SmHostUnitLive(SM_HOST_ROOMS));
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 3);
  set(changed, &changed_n, 0x8884B9, false); Revalidate();
  /* A routine only the renderer relies on: connected rooms is off through
   * its requirement (engine-decided), with the renderer's reason. */
  set(changed, &changed_n, 0x888000, true); Revalidate();
  assert(!SmHostUnitLive(SM_HOST_RENDERER) && !SmHostUnitLive(SM_HOST_ROOMS));
  assert(strstr(SmHostUnitOffReason(SM_HOST_ROOMS), "needs custom renderer, which is off") &&
         strstr(SmHostUnitOffReason(SM_HOST_ROOMS), "$888000"));
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 4);
  set(changed, &changed_n, 0x888000, false); Revalidate();
  assert(SmHostUnitLive(SM_HOST_RENDERER) && SmHostUnitLive(SM_HOST_ROOMS));

  /* ---- every host unit refused by one of its own checks: off with that
   * reason, what needs it off with it, the others on; back when it holds -- */
  g_sm_video.seamless = true;
  extra_activity = 64;
  SmHostUnitsSync();
  {
    static const struct { uint32_t pc; bool hook; unsigned off; const char *why; } kRefuse[] = {
      {0x8882C1, false, 1u << SM_HOST_RENDERER | 1u << SM_HOST_ROOMS | 1u << SM_HOST_SEAMLESS, "$8882C1"},
      {0xA08FD4, true, 1u << SM_HOST_ROOMS | 1u << SM_HOST_SEAMLESS, "$A08FD4"},
      {0x949B9E, true, 1u << SM_HOST_SEAMLESS, "$949B9E"},
      {0xA0AD79, true, 1u << SM_HOST_ACTIVITY, "$A0AD79"},
      {0x818ACB, true, 1u << SM_HOST_ACTIVITY, "$818ACB"},
      {0x82A50C, false, 1u << SM_HOST_PAUSE_TAB, "$82A50C"},
    };
    for (size_t i = 0; i < sizeof kRefuse / sizeof kRefuse[0]; ++i) {
      for (unsigned u = 0; u < SM_HOST_UNIT_COUNT; ++u) assert(SmHostUnitLive((SmHostUnit)u));
      assert(SmConnectedRoomsEnabled() && SmSeamlessEnabled());
      if (kRefuse[i].hook) set(refused, &refused_n, kRefuse[i].pc, true);
      else set(changed, &changed_n, kRefuse[i].pc, true);
      Revalidate();
      for (unsigned u = 0; u < SM_HOST_UNIT_COUNT; ++u) {
        const bool off = kRefuse[i].off >> u & 1;
        const char *reason = SmHostUnitOffReason((SmHostUnit)u);
        assert(SmHostUnitLive((SmHostUnit)u) == !off && !!reason == off);
        assert(!off || strstr(reason, kRefuse[i].why));
      }
      assert(SmConnectedRoomsEnabled() == !(kRefuse[i].off >> SM_HOST_ROOMS & 1));
      assert(SmSeamlessEnabled() == !(kRefuse[i].off >> SM_HOST_SEAMLESS & 1));
      if (kRefuse[i].hook) set(refused, &refused_n, kRefuse[i].pc, false);
      else set(changed, &changed_n, kRefuse[i].pc, false);
      Revalidate();
    }
  }
  SmHostUnitsLeaveOff();
  rooms_resets = 4; pause_closes = 0;   /* the counts the checks below continue */
  g_sm_video.seamless = false;
  extra_activity = 0;
  SmHostUnitsSync();
  assert(!SmHostUnitLive(SM_HOST_SEAMLESS) && !SmHostUnitOffReason(SM_HOST_SEAMLESS) &&
         !SmHostUnitLive(SM_HOST_ACTIVITY));   /* turned off, not refused */

  /* ---- Widescreen requested: the presented geometry follows the renderer
   * unit, not the saved setting. With the unit off (e.g. an image whose code
   * differs where the renderer hooks in) the host is handed the 256-pixel
   * PPU field, so the frame must be stock width; a wider frame was read at
   * the wrong stride (a garbled widescreen picture). ------------------- */
  {
    SmVideoSettings saved = g_sm_video;
    g_sm_video.enhanced = true; g_sm_video.aspect = SM_ASPECT_16_9; g_sm_video.fps_enabled = true;
    SmHostUnitsSync();
    assert(SmHostUnitLive(SM_HOST_RENDERER));
    SmViewport wide = SmPresentedViewport(1280, 720);
    assert(wide.width > 256 && wide.extra == (wide.width - 256) / 2 && wide.enhanced);
    assert(SmVideoPresented().enhanced && SmVideoPresented().fps_enabled);
    set(changed, &changed_n, 0x8884B9, true); Revalidate();    /* renderer unit off */
    assert(!SmHostUnitLive(SM_HOST_RENDERER));
    SmViewport stock = SmPresentedViewport(1280, 720);
    assert(stock.width == 256 && stock.extra == 0 && !stock.enhanced);
    assert(presented_rows_match_field(stock.width) && !presented_rows_match_field(wide.width));
    assert(!SmVideoPresented().enhanced && !SmVideoPresented().fps_enabled);
    assert(g_sm_video.enhanced && g_sm_video.fps_enabled);    /* the player's choice is kept */
    forced_view_width = wide.width;                            /* a replay recorded wide */
    assert(SmPresentedViewport(1280, 720).width == 256);
    set(changed, &changed_n, 0x8884B9, false); Revalidate();   /* back on: wide again */
    assert(SmHostUnitLive(SM_HOST_RENDERER) && SmPresentedViewport(1280, 720).width == wide.width);
    forced_view_width = 0;
    g_sm_video = saved;
    SmHostUnitsSync();
  }
  /* The Options tab's routines change while it is open: it closes. */
  pause_active = true;
  set(changed, &changed_n, 0x80894D, true); Revalidate();
  assert(!SmHostUnitLive(SM_HOST_PAUSE_TAB) && pause_active);
  SmHostUnitsLeaveOff();
  assert(!pause_active && pause_closes == 1);
  set(changed, &changed_n, 0x80894D, false); Revalidate();
  assert(SmHostUnitLive(SM_HOST_PAUSE_TAB));
  /* The player switching the setting off is the setting's own path. */
  g_sm_video.connected_rooms = false;
  SmHostUnitsSync();
  SmHostUnitsLeaveOff();
  assert(rooms_resets == 4);

  /* ---- dread-shoulders: the control scheme and its lock-aim require each
   * other, so they go on and off together (one plan, decided as a batch) -- */
  dread_selected = true;
  snes_mod_group_defer(true);
  Activate("super-metroid.controls.zero-mission");
  snes_mod_group_defer(false);
  assert(SmModUnitLive("dread-shoulders") && SmModUnitLive("Dread shoulder aim"));
  image[lorom(0x91B62B + 8 * 5)] ^= 0xFF; Revalidate();   /* the pose table the aim reads */
  assert(!SmModUnitLive("dread-shoulders") && !SmModUnitLive("Dread shoulder aim"));
  assert(Reason("dread-shoulders", "needs Dread shoulder aim, which is off -- ROM data $91B62B"));
  image[lorom(0x91B62B + 8 * 5)] ^= 0xFF; Revalidate();
  assert(SmModUnitLive("dread-shoulders") && SmModUnitLive("Dread shoulder aim"));
  set(changed, &changed_n, 0x9181F4, true); Revalidate();  /* the scheme's binding routine */
  assert(!SmModUnitLive("dread-shoulders") && !SmModUnitLive("Dread shoulder aim"));
  assert(Reason("Dread shoulder aim", "needs dread-shoulders, which is off"));
  set(changed, &changed_n, 0x9181F4, false); Revalidate();
  assert(SmModUnitLive("dread-shoulders") && SmModUnitLive("Dread shoulder aim"));
  SmModWithdrawUnit("dread-shoulders"); SmModWithdrawUnit("Dread shoulder aim");
  dread_selected = false;

  /* ---- missile-station rewrites message $16's text row; it declares the
   * row, the message table entry pointing at it and the font tiles it uses,
   * so content that rewrites any of them turns it off ---------------- */
  Activate("super-metroid.balance-fixes.missile-station");
  assert(SmModUnitLive("missile-station"));
  static const struct { uint32_t pc; const char *why; } kStation[] = {
    {0x85930B + 0x10, "ROM data $85930B"},    /* the text row */
    {0x85871F, "ROM data $85871F"},           /* message $16's tilemap pointer */
    {0x9AC000 + 25 * 16, "ROM data $9AC000"}, /* glyph Z */
    {0x9AB6E0 + 3, "ROM data $9AB6E0"},       /* the blank tile */
  };
  for (size_t i = 0; i < sizeof kStation / sizeof kStation[0]; ++i) {
    image[lorom(kStation[i].pc)] ^= 0x5A; Revalidate();
    assert(!SmModUnitLive("missile-station") && Reason("missile-station", kStation[i].why));
    image[lorom(kStation[i].pc)] ^= 0x5A; Revalidate();
    assert(SmModUnitLive("missile-station"));
  }
  image[lorom(0x85930B + 0x22)] ^= 0x5A; Revalidate();   /* the next row is not assumed */
  assert(SmModUnitLive("missile-station"));
  image[lorom(0x85930B + 0x22)] ^= 0x5A; Revalidate();
  SmModWithdrawUnit("missile-station");

  /* ---- an undeclared hook is a build defect: off, no abort --------------- */
  static const uint32_t bogus[] = {0x9181A9, kUndeclared};
  bool bogus_live = true;
  SmModArmHooksLive("bogus", bogus, 2, &bogus_live);
  assert(!bogus_live && Reason("bogus", "build defect"));
  assert(snes_mod_group_off_count() == 1);

  /* ---- a plan reset forgets every unit (callbacks see false); the always-on
   * units (direct missile, item-layout continuity) are requested again ---- */
  PlanReset();
  assert(!SmModUnitLive("respin") && !SmModUnitLive("swap-spring-xray") && !held(0x9181A9));
  assert(snes_mod_group_find("bogus") < 0);
  assert(SmDirectMissileLive() && held(0x90DD3D) && SmModUnitLive("item-layout save continuity"));
  puts("feature units: objective checks, shared hooks, unwinding and revival pass");
  return 0;
}
