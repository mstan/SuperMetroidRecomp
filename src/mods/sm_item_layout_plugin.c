/* Swap the two native item PLMs without changing their location/save bits.
 * A partial file identifies its layout through location flags and collected
 * abilities, so an existing stock file keeps its missing item and a started
 * swap remains coherent after the elective feature is switched off. */
#include "mod_hook.h"
#include "snes/interp816.h"
#include "mod_runtime.h"
#include "sm_mod_support.h"
#include "sm_item_layout_plugin.h"

/* Live states of the two units sharing the hook (sm_mod_support.h). */
static bool swap_enabled, continuity_live;
static unsigned Word(const CpuState *cpu, unsigned at) {
  return cpu->ram[at] | cpu->ram[at + 1] << 8;
}

/* SpawnRoomPLM, immediately before storing the loaded header through Y.
 * X still names the original 8F room-list entry. The native routine retains
 * the room argument, sprite/script setup, pickup, sound and save handlers. */
uint32 SmItemLayoutHeaderHook(CpuState *cpu, uint32 pc) {
  (void)pc;
  unsigned slot = cpu->Y, header = cpu->A;
  if (!continuity_live || cpu->m_flag || cpu->x_flag || slot >= 0x50 || (slot & 1)) return 0;
  bool spring = header == 0xef03 || header == 0xef57 || header == 0xefab;
  bool xray = header == 0xef0f || header == 0xef63 || header == 0xefb7;
  if (!spring && !xray) return 0;
  unsigned argument = Word(cpu, 0x1dc7 + slot);
  if (argument != (spring ? 0x96u : 0x26u)) return 0;

  /* Verified JU room entries: 8F:C6E5 Spring Ball (flag96), 8F:8876 X-ray
   * (flag26). Native item_bit_array starts at 7E:D870. */
  bool spring_location = (cpu->ram[0xd882] & 0x40) != 0;
  bool xray_location = (cpu->ram[0xd874] & 0x40) != 0;
  bool has_spring = (Word(cpu, 0x9a4) & 2) != 0;
  bool has_xray = (Word(cpu, 0x9a4) & 0x8000) != 0;
  bool swapped_partial = (spring_location && !xray_location && has_xray && !has_spring) ||
      (xray_location && !spring_location && has_spring && !has_xray);
  bool stock_partial = (spring_location && !xray_location && has_spring && !has_xray) ||
      (xray_location && !spring_location && has_xray && !has_spring);
  if ((!swap_enabled && !swapped_partial) || stock_partial) return 0;
  cpu->A = (uint16_t)(spring ? header + 12 : header - 12);
  return 0;
}

/* Both the adjacent room and a continuous crossing run SpawnRoomPLM
 * outside the generated dispatch. Use the same policy in all three paths. */
void SmItemLayoutEntry(Interp816 *c, uint8_t ram[0x20000]) {
  CpuState cpu={0};
  cpu.ram=ram; cpu.A=c->a; cpu.Y=c->y;
  cpu.m_flag=c->mf; cpu.x_flag=c->xf;
  SmItemLayoutHeaderHook(&cpu,0x8484ad);
  c->a=cpu.A;
}

/* Both units recognise the Spring Ball / X-ray item PLM headers (three
 * variants each, $84:EF03-$EFBA) and the two room PLM entries named above. */
static const uint32_t kHooks[] = {0x8484ad};
static const SnesModDataRange kItemData[] = {
  {0x84EF03, 4}, {0x84EF0F, 4}, {0x84EF57, 4}, {0x84EF63, 4}, {0x84EFAB, 4}, {0x84EFB7, 4},
  {0x8FC6E5, 6}, {0x8F8876, 6},
};
static void ArmLayoutUnit(const char *name, bool *live) {
  SmModUnit unit = {.name = name, .hooks = kHooks, .hook_count = 1,
      .data = kItemData, .data_count = sizeof(kItemData) / sizeof(kItemData[0]), .live = live};
  SmModArmUnit(&unit);
}
/* Continuity serves saves started with the swap, also after the player turned
 * it off -- where this executable has the swap at all. */
void SmItemLayoutReset(void) {
  swap_enabled = continuity_live = false;
  if (snes_mod_runtime_builtin_offered_c("super-metroid.balance-fixes", "swap-spring-xray"))
    ArmLayoutUnit("item-layout save continuity", &continuity_live);
}
static void activate(void) { ArmLayoutUnit("swap-spring-xray", &swap_enabled); }
SNES_MOD_CONSTRUCTOR(sm_register_item_layout) {
  snes_mod_register_activation_plugin("super-metroid.balance-fixes.swap-spring-xray", activate);
}
