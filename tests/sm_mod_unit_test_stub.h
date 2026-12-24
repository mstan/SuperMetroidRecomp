/* Plugin behaviour tests: every feature unit's checks hold, as on the
 * original game. The decision itself (hooks, routines, ROM data, RAM, shared
 * hooks, unwinding) is tested against the engine's real mod_group.c in
 * sm_mod_units_test.c and snesrecomp tests/v2/test_mod_groups.py.
 *
 * A test may define SM_TEST_ARM_HOOKS(name, pcs, count) before including this
 * to check the hooks a unit asks for. */
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include "sm_mod_support.h"

#ifndef SM_TEST_ARM_HOOKS
#define SM_TEST_ARM_HOOKS(name, pcs, count) ((void)(name), (void)(pcs), (count))
#endif

static void (*sm_test_unwind_restored)(void);   /* the last armed unit's that has one */
int SmModArmUnit(const SmModUnit *unit) {
  if (unit->unwind_restored) sm_test_unwind_restored = unit->unwind_restored;
  if (unit->hook_count) (void)SM_TEST_ARM_HOOKS(unit->name, unit->hooks, unit->hook_count);
  if (unit->live) *unit->live = true;
  if (unit->on_change) unit->on_change(true, "");
  return 0;
}
int SmModArmHooksLive(const char *name, const uint32_t *pcs, size_t count, bool *live) {
  SmModUnit unit = {.name = name, .hooks = pcs, .hook_count = count, .live = live};
  return SmModArmUnit(&unit);
}
void SmModWithdrawUnit(const char *name) { (void)name; }
bool SmModUnitLive(const char *name) { (void)name; return true; }
const char *SmModUnitReason(const char *name) { (void)name; return ""; }
static char sm_test_summary[2][160];   /* the last one: unit, text */
void SmModSummary(const char *name, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  snprintf(sm_test_summary[0], sizeof(sm_test_summary[0]), "%s", name);
  vsnprintf(sm_test_summary[1], sizeof(sm_test_summary[1]), fmt, ap);
  va_end(ap);
}
