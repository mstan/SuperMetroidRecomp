/* super-metroid.pacing / intro-skip, ceres-skip, credits-skip.
 *
 * intro-skip (behaviour of Super Metroid Redux IntroSkip.asm by samsamcmoi):
 *   GameState_37_CeresGoesBoomWithSamus_ ($8B:A35B) also runs the new-game
 *   intro (game state $1E). While the story is on screen (cinematic_function
 *   $1F51 is one of the states Redux allows: CinematicFunc_Nothing,
 *   nullsub_121 and the five "wait for input" pages) a new Start press jumps
 *   the cinematic to CinematicFunction_Intro_Func34 ($8B:B72F), the stock
 *   fade-out that ends the story and starts the flight to Ceres. The fade is
 *   primed like CinematicBgInstr_Func17, the stock path into Func34. As in
 *   Redux it is not offered with Japanese text; Redux's on-screen prompt is
 *   not reproduced. The hook runs before the cinematic call, so it reads
 *   the pad state ReadJoypadInputs left this frame, not the demo input the
 *   intro's gameplay segments substitute later in the frame.
 *
 * ceres-skip (Redux "Skip Ceres - Start In Zebes.ips", 11 bytes at $82:EEB7):
 *   GameOptionsMenu_4_StartGame for a file that has not reached Zebes
 *   (loading_game_state $7E:D914 is 0 = new game or $1F = starting at Ceres)
 *   clears area_index and load_station_index and continues at $82:EEF6, the
 *   stock debug path that saves the file as loading state 5 and opens the
 *   file-select map, so the game starts at the Landing Site ship.
 *
 * credits-skip:
 *   During the staff roll of GameState_39_EndingAndCredits_ ($8B:D443) the
 *   credits object ($19F7 list pointer into bank $8C) is moved to its last
 *   instruction at $8C:DC97, CinematicFunction_Intro_Func219, which ends the
 *   roll exactly as the stock list does; the ending pose and the final
 *   screen follow unchanged. The next list step is made due immediately.
 */

#include <stdbool.h>

#include "mod_hook.h"
#include "mod_runtime.h"
#include "sm_mod_support.h"

#define RAM16(cpu, a) ((uint16_t)((cpu)->ram[(a)] | (cpu)->ram[(a) + 1] << 8))
static void Put16(CpuState *cpu, uint32_t a, uint16_t v) {
  cpu->ram[a] = (uint8_t)v;
  cpu->ram[a + 1] = (uint8_t)(v >> 8);
}

enum {
  kJoypad1New = 0x8F, kButtonStart = 0x1000,
  kScreenFadeDelay = 0x723, kScreenFadeCounter = 0x725,
  kGameState = 0x998, kAreaIndex = 0x79F, kLoadStationIndex = 0x78B,
  kJapaneseText = 0x9E2, kCinematicFunction = 0x1F51,
  kLoadingGameState = 0xD914,
  kCinematicVar10 = 0x1997, kCreditsListPtr = 0x19F7, kTextGlow = 0x19FF,
  kCreditsLastStep = 0x1A03,
};

/* Each skip is one unit; its hook is not shared, so it only fires while live. */
static bool g_intro_live, g_ceres_live, g_credits_live;

/* ---- intro-skip ---- */
static const uint16_t kIntroSkippable[] = {
  0xA391, /* CinematicFunc_Nothing */
  0xA390, /* nullsub_121 */
  0xAEB8, /* CinematicFunction_Intro_WaitInputSetupMotherBrainFight */
  0xAF6C, /* CinematicFunction_Intro_WaitInputSetupBabyMetroid */
  0xB0F2, /* CinematicFunction_Intro_Func11 */
  0xB123, /* CinematicFunction_Intro_Func12 */
  0xB1DA, /* CinematicFunction_Intro_Func15 */
};

uint32 SmIntroSkipHook(CpuState *cpu, uint32 pc24) {
  (void)pc24;
  if (!g_intro_live || RAM16(cpu, kGameState) != 0x1E || RAM16(cpu, kJapaneseText) ||
      !(RAM16(cpu, kJoypad1New) & kButtonStart))
    return 0;
  uint16_t fn = RAM16(cpu, kCinematicFunction);
  for (size_t i = 0; i < sizeof(kIntroSkippable) / sizeof(kIntroSkippable[0]); ++i) {
    if (fn == kIntroSkippable[i]) {
      Put16(cpu, kCinematicFunction, 0xB72F); /* CinematicFunction_Intro_Func34 */
      Put16(cpu, kScreenFadeDelay, 1);
      Put16(cpu, kScreenFadeCounter, 1);
      break;
    }
  }
  return 0;
}

static void SmIntroSkipActivate(void) {
  static const uint32_t kHooks[] = {0x8BA35B};
  /* The cinematic steps it compares with, and Func34 it jumps to. */
  static const uint32_t kRoutines[] = {0x8BA391, 0x8BA390, 0x8BAEB8, 0x8BAF6C,
                                       0x8BB0F2, 0x8BB123, 0x8BB1DA, 0x8BB72F};
  SmModUnit unit = {.name = "intro-skip", .hooks = kHooks, .hook_count = 1,
      .routines = kRoutines, .routine_count = 8, .live = &g_intro_live};
  SmModArmUnit(&unit);
}

/* ---- ceres-skip ---- */
uint32 SmCeresSkipHook(CpuState *cpu, uint32 pc24) {
  if (!g_ceres_live) return 0;
  uint16_t loading = RAM16(cpu, kLoadingGameState);
  if (loading != 0x00 && loading != 0x1F) return 0;
  Put16(cpu, kAreaIndex, 0);
  Put16(cpu, kLoadStationIndex, 0);
  return (pc24 & 0xFF0000u) | 0xEEF6u;
}

static void SmCeresSkipActivate(void) {
  static const uint32_t kHooks[] = {0x82EEB7};
  SmModArmHooksLive("ceres-skip", kHooks, 1, &g_ceres_live);
}

/* ---- credits-skip ---- */
enum { kCreditsFirst = 0xD91B, kCreditsEnd = 0xDC97 };

uint32 SmCreditsSkipHook(CpuState *cpu, uint32 pc24) {
  (void)pc24;
  uint16_t list = RAM16(cpu, kCreditsListPtr);
  if (!g_credits_live || RAM16(cpu, kGameState) != 0x27 || !(RAM16(cpu, kTextGlow) & 0x8000) ||
      list < kCreditsFirst || list >= kCreditsEnd ||
      !(RAM16(cpu, kJoypad1New) & kButtonStart))
    return 0;
  Put16(cpu, kCreditsListPtr, kCreditsEnd);
  /* The normal roll replaces each ring-buffer row with blank credits before
   * reaching its end. A jump to the final instruction skips those writes;
   * the ending later reuses this BG map for the completion screen. Clear the
   * same 32x32 map to the native blank tile. CreditsObject_Process still
   * queues its ordinary DMA, so no VRAM writes or pose-sequence bypass are
   * needed here. */
  for (unsigned at = 0x3000; at < 0x3800; at += 2)
    Put16(cpu, at, 0x007F);
  /* CreditsObject_ProcessOne steps the list once cinematic_var10 has moved
   * 8 px past the last step. */
  Put16(cpu, kCreditsLastStep, (uint16_t)(RAM16(cpu, kCinematicVar10) - 8));
  return 0;
}

static void SmCreditsSkipActivate(void) {
  static const uint32_t kHooks[] = {0x8BD443};
  /* The credits instruction list it jumps to the end of ($8C:D91B-$DC98),
   * and the ending routines whose blank fill ($007F into the same BG map)
   * the skip mirrors: CinematicFunction_Intro_Func135/141/147. */
  static const SnesModDataRange kList[] = {{0x8CD91B, 0xDC99 - 0xD91B}};
  static const uint32_t kBlankFill[] = {0x8BE293, 0x8BE48A, 0x8BE780};
  SmModUnit unit = {.name = "credits-skip", .hooks = kHooks, .hook_count = 1,
      .routines = kBlankFill, .routine_count = 3,
      .data = kList, .data_count = 1, .live = &g_credits_live};
  SmModArmUnit(&unit);
}

SNES_MOD_CONSTRUCTOR(sm_register_cinematic_skip_plugins) {
  snes_mod_register_activation_plugin("super-metroid.pacing.intro-skip",
                                      SmIntroSkipActivate);
  snes_mod_register_activation_plugin("super-metroid.pacing.ceres-skip",
                                      SmCeresSkipActivate);
  snes_mod_register_activation_plugin("super-metroid.pacing.credits-skip",
                                      SmCreditsSkipActivate);
}
