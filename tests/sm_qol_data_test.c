/* Regression boundaries for the production data-consumer callbacks. The
 * stock-routine/gameplay checks live in tools/test_qol_rom_removal.py. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mod_hook.h"
#include "mod_runtime.h"
#include "sm_mod_support.h"

uint32 SmShakeRoomOffsets(CpuState *, uint32);
uint32 SmShakeProjectileOffsets(CpuState *, uint32);
uint32 SmModAmmoStationMessage(CpuState *, uint32);
uint32 SmCreditsSkipHook(CpuState *, uint32);

static SNESModActivationCallback shake_activate, credits_activate;
static const char *level = "half";
static unsigned threshold_sets;
int snes_mod_register_activation_plugin(const char *id, SNESModActivationCallback fn) {
  if (!strcmp(id, "super-metroid.pacing.screen-shake")) shake_activate = fn;
  if (!strcmp(id, "super-metroid.pacing.credits-skip")) credits_activate = fn;
  return 1;
}
int snes_mod_register_reset_callback(SNESModActivationCallback fn) { (void)fn; return 1; }
const char *SmModOption(SmModValue *out, const char *pkg, const char *feature,
                        const char *option, const char *fallback) {
  (void)pkg; (void)feature; (void)option; (void)fallback;
  snprintf(out->text, sizeof(out->text), "%s", level);
  return out->text;
}
/* Screen shake requests its hooks and (Off/Quarter) the jitter threshold as
 * one feature unit (sm_mod_support.h). */
int SmModArmUnit(const SmModUnit *unit) {
  if (!strcmp(unit->name, "screen-shake")) {
    assert(unit->hooks && unit->hook_count == 2);
    if (unit->operand_count) {
      assert(unit->operand_count == 1 && unit->operands[0] == 0xA08705 && unit->values[0] == 0x7FFF);
      threshold_sets++;
    }
  }
  if (unit->live) *unit->live = true;
  if (unit->on_change) unit->on_change(true, "");
  return 0;
}
int SmModArmHooksLive(const char *name, const uint32_t *pcs, size_t count, bool *live) {
  SmModUnit unit = {.name = name, .hooks = pcs, .hook_count = count, .live = live};
  return SmModArmUnit(&unit);
}
void SmModWithdrawUnit(const char *name) { (void)name; }
void SmModSummary(const char *name, const char *fmt, ...) { (void)name; (void)fmt; }

static uint8_t ram[0x20000];
static void Put(unsigned addr, uint16_t value) {
  ram[addr] = (uint8_t)value; ram[addr + 1] = (uint8_t)(value >> 8);
}
static uint16_t Get(unsigned addr) { return (uint16_t)(ram[addr] | ram[addr + 1] << 8); }

int main(void) {
  assert(shake_activate);
  shake_activate();
  CpuState cpu = {0}; cpu.ram = ram; cpu.S = 0x1FF; cpu.X = 17 * 8;
  /* A positive overflow on the last BG scroll ADC must survive the stock
   * continuation's DEC/LDA/CMP, which do not change V. */
  Put(0xB7, 0x7FFF); Put(0x1840, 4);
  assert(SmShakeRoomOffsets(&cpu, 0xA086A5) == 0xA086FF);
  assert(Get(0xB7) == 0x8001 && cpu._flag_V);
  Put(0xB7, 0x0400); cpu._flag_V = 1;
  SmShakeRoomOffsets(&cpu, 0x2086A5);
  assert(Get(0xB7) == 0x0402 && !cpu._flag_V);
  Put(0xB7, 0x8000); Put(0x1840, 2);
  SmShakeRoomOffsets(&cpu, 0xA086A5);
  assert(Get(0xB7) == 0x7FFE && cpu._flag_V);
  assert(cpu.S == 0x1FF && cpu.X == 17 * 8 && !cpu.m_flag && !cpu.x_flag);
  /* Off reproduces an ADC of zero (V cleared). Projectile LDA/EOR/INC
   * preserves the incoming V, while returning zero offsets and N/Z. */
  level = "off"; shake_activate(); assert(threshold_sets == 1);
  Put(0xB7, 0x8000); cpu._flag_V = 1;
  SmShakeRoomOffsets(&cpu, 0xA086A5);
  assert(Get(0xB7) == 0x8000 && !cpu._flag_V);
  cpu.X = 35 * 4; cpu._flag_V = 1;
  assert(SmShakeProjectileOffsets(&cpu, 0x86843C) == 0x868465);
  assert(!Get(0x22) && !Get(0x24) && !cpu.A && cpu._flag_Z && !cpu._flag_N && cpu._flag_V);
  /* The last old letter is at $85:932B. Omitting it leaves a trailing D.
   * The adjacent tile and every other message must remain untouched. */
  Put(0x1C1F, 0x16); Put(0, 0x92FF); cpu.Y = 0x2C;
  cpu.A = 0x3CE3;
  assert(!SmModAmmoStationMessage(&cpu, 0x858311));
  assert(cpu.A == 0x3C4E && !cpu._flag_N && !cpu._flag_Z);
  cpu.Y = 0x2E; cpu.A = 0x1234;
  SmModAmmoStationMessage(&cpu, 0x858311); assert(cpu.A == 0x1234);
  Put(0x1C1F, 0x15); cpu.Y = 0x10; cpu.A = 0x3CE3;
  SmModAmmoStationMessage(&cpu, 0x858311); assert(cpu.A == 0x3CE3);
  /* A shortened roll must not leave the staff row under the final screen.
   * Outside the actual skip gesture, neither the map nor its guards change. */
  assert(credits_activate);
  credits_activate();   /* the skip acts only while its unit is live */
  memset(ram + 0x3000, 0x42, 0x800);
  Put(0x998, 0x27); Put(0x19ff, 0x8000); Put(0x19f7, 0xd91b);
  Put(0x8f, 0); SmCreditsSkipHook(&cpu, 0x8bd443);
  assert(Get(0x3000) == 0x4242 && Get(0x19f7) == 0xd91b);
  Put(0x8f, 0x1000); Put(0x998, 8); SmCreditsSkipHook(&cpu, 0x8bd443);
  assert(Get(0x3000) == 0x4242);
  Put(0x998, 0x27); Put(0x2ffe, 0x1234); Put(0x3800, 0x5678);
  Put(0x1997, 0x100); SmCreditsSkipHook(&cpu, 0x8bd443);
  for (unsigned a = 0x3000; a < 0x3800; a += 2) assert(Get(a) == 0x7f);
  assert(Get(0x2ffe) == 0x1234 && Get(0x3800) == 0x5678);
  assert(Get(0x19f7) == 0xdc97 && Get(0x1a03) == 0xf8);
  puts("QoL data-consumer boundaries passed");
  return 0;
}
