/* sm_mod_support.c — see sm_mod_support.h. */

#include "sm_mod_support.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_cpu_infra.h"
#include "host_report.h"
#include "mod_hook.h"
#include "sm_direct_missile.h"
#include "sm_item_layout_plugin.h"
#include "sm_site_code.h"
#include "mod_runtime.h"
#include "snes/snes.h"

const char *SmModOption(SmModValue *out, const char *package, const char *feature,
                        const char *option, const char *fallback) {
  if (!snes_mod_runtime_feature_option_value_c(package, feature, option,
                                               out->text, sizeof(out->text)) || !out->text[0])
    snprintf(out->text, sizeof(out->text), "%s", fallback);
  return out->text;
}

bool SmModOptionBool(const char *package, const char *feature,
                     const char *option, bool fallback) {
  SmModValue value;
  return !strcmp(SmModOption(&value, package, feature, option,
                             fallback ? "true" : "false"), "true");
}

bool SmModSwitch(const char *package, const char *feature, const char *option) {
  SmModValue value;
  return snes_mod_runtime_feature_option_value_c(package, feature, option, value.text,
                                                 sizeof(value.text)) &&
         !strcmp(value.text, "true");
}

/* ── feature units ─────────────────────────────────────────────────────────
 * Each unit is an engine feature group (mod_group.h). The engine owns the
 * decision; this table only carries each unit's `live` pointer and callback
 * (the group's context), so plugins can gate their callbacks, input
 * transforms and overlays on the unit's own state. */
typedef struct SmModBinding {
  char name[64];
  bool *live;
  void (*on_change)(bool live, const char *reason);
  void (*unwind_restored)(void);
  bool used;
} SmModBinding;
enum { kMaxBindings = 160 };
static SmModBinding s_bindings[kMaxBindings];

static void binding_changed(void *context, bool live, const char *reason) {
  SmModBinding *b = context;
  if (!b || !b->used) return;
  if (b->live) *b->live = live;
  if (b->on_change) b->on_change(live, reason ? reason : "");
}
static void binding_restored(void *context) {
  SmModBinding *b = context;
  if (b && b->used && b->unwind_restored) b->unwind_restored();
}

static SmModBinding *binding_for(const char *name) {
  SmModBinding *free_slot = NULL;
  for (size_t i = 0; i < kMaxBindings; ++i) {
    if (s_bindings[i].used && !strcmp(s_bindings[i].name, name)) return &s_bindings[i];
    if (!s_bindings[i].used && !free_slot) free_slot = &s_bindings[i];
  }
  return free_slot;
}

static unsigned count32(size_t n) { return n > 0xFFFFu ? 0xFFFFu : (unsigned)n; }

int SmModArmUnit(const SmModUnit *u) {
  if (!u || !u->name) return -1;
  SmModBinding *b = binding_for(u->name);
  if (!b) {
    fprintf(stderr, "[mods] %s: off -- the feature table is full\n", u->name);
    if (u->live) *u->live = false;
    return -1;
  }
  memset(b, 0, sizeof(*b));
  snprintf(b->name, sizeof(b->name), "%s", u->name);
  b->live = u->live;
  b->on_change = u->on_change;
  b->unwind_restored = u->unwind_restored;
  b->used = true;
  if (b->live) *b->live = false;   /* until the engine decides */
  /* Original code relied on at sites no certified routine covers. */
  SnesModDataRange code[16];
  size_t code_count = 0;
  bool code_fits = SmSiteCodeCollect(u->hooks, u->hook_count, code, &code_count, 16) &&
                   SmSiteCodeCollect(u->operands, u->operand_count, code, &code_count, 16);
  if (!code_fits) fprintf(stderr, "[mods] %s: more original-code ranges than fit; the rest stay undeclared\n", u->name);
  SnesModGroupDecl d = {
    .name = u->name,
    .hooks = u->hooks, .hook_count = count32(u->hook_count),
    .operands = u->operands, .values = u->values, .operand_count = count32(u->operand_count),
    .routines = u->routines, .routine_count = count32(u->routine_count),
    .data = u->data, .data_count = count32(u->data_count),
    .scratch = u->scratch, .scratch_count = count32(u->scratch_count),
    .state = u->state, .state_count = count32(u->state_count),
    .on_change = binding_changed, .context = b,
    .code = code, .code_count = count32(code_count),
    .summary = u->summary,
    .needs = u->needs, .need_count = count32(u->need_count),
    .unwind_restored = u->unwind_restored ? binding_restored : NULL,
  };
  int id = snes_mod_group_request(&d);
  if (id < 0) {
    if (b->live) *b->live = false;
    b->used = false;
    host_report_breadcrumb("mod feature not requested: %s", u->name);
  }
  return id;
}

int SmModArmHooksLive(const char *name, const uint32_t *pcs, size_t count, bool *live) {
  SmModUnit u = {.name = name, .hooks = pcs, .hook_count = count, .live = live};
  return SmModArmUnit(&u);
}

void SmModWithdrawUnit(const char *name) {
  int id = snes_mod_group_find(name);
  if (id >= 0) snes_mod_group_withdraw(id);
}

void SmModSummary(const char *name, const char *fmt, ...) {
  char text[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  (void)snes_mod_group_set_summary(snes_mod_group_find(name), text);
}

bool SmModUnitLive(const char *name) {
  return snes_mod_group_live(snes_mod_group_find(name));
}

const char *SmModUnitReason(const char *name) {
  const char *r = snes_mod_group_reason(snes_mod_group_find(name));
  return r ? r : "";
}

uint16_t SmModReadRom16(uint32_t snes_addr) {
  if (snes_addr > 0xFFFFFFu || !g_snes || !g_snes->cart) return 0;
  const uint8_t *lo = cart_getRomPtr(g_snes->cart, snes_addr >> 16, (uint16_t)snes_addr);
  const uint8_t *hi = cart_getRomPtr(g_snes->cart, snes_addr >> 16, (uint16_t)(snes_addr + 1));
  return lo && hi ? (uint16_t)(*lo | *hi << 8) : 0;
}

/* Reset the generated, declaration-sized runtime before each activation. */
static void SmModSupportReset(void) {
  /* The engine already forgot every group (mod_runtime runs
   * snes_mod_group_reset before the reset callbacks, calling each live unit's
   * callback with false), so the bindings can go. */
  memset(s_bindings, 0, sizeof(s_bindings));
  snes_mod_hook_disarm_all();
  snes_mod_operand_clear_all();
  SmDirectMissileReset();
  SmItemLayoutReset();
}

SNES_MOD_CONSTRUCTOR(sm_register_mod_support) {
  snes_mod_register_reset_callback(SmModSupportReset);
}
