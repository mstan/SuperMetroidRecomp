/* super-metroid.pacing / item-pickup: independent pacing and sound options.
 *
 * Stock pickup: the item PLM runs PlmInstr_ClearMusicQueueAndQueueTrack
 * ($84:8BDD, track 2 = item fanfare), then its collect instruction, which
 * schedules the room music after 360 frames (PlayRoomMusicTrackAfterAFrames,
 * JSL $82:E118) and opens the message box (DisplayMessageBox, JSL $85:8080).
 * HandleMessageBoxInteraction ($85:846D) then waits 360 frames (10 for the
 * map/recharge/"Save completed" boxes, $14/$15/$16/$18) before a held button
 * on the pad registers closes it; the game is frozen throughout.
 *
 * skip-message (Super Metroid Redux, "message boxes can be skipped"): a
 * mod_hook on the DEX of that minimum-wait loop ($85:84A0) ends the wait when
 * a button is pressed that was not already held when the box opened. The
 * loop does not run ReadJoypadInputs, so the hook reads the same auto-joypad
 * registers ($4218/$4219) the stock code reads right after the loop and
 * compares them with joypad1_lastkeys ($8B), frozen at the box opening. Every
 * box that uses the loop is covered: items, map station, energy and missile
 * recharge, "Save completed". The save yes/no prompt keeps its own input.
 *
 * no-freeze (Ancient Chozo): a mod_hook on each collect instruction's
 * JSL DisplayMessageBox skips the box (and its freeze); the fanfare plays as
 * music while the game runs and the room music returns after 360 frames as
 * scheduled.
 *
 * short-jingle (Redux item sounds, with existing sounds only): for an
 * E-tank, a reserve tank, or a missile/super/power-bomb expansion that is
 * not the first of its kind, the fanfare is not started (hook on $84:8BDD,
 * continuing at its INY/RTS $84:8C05), the room music is not rescheduled
 * (hook on the collect's LDA #$0168, continuing at the box's LDA #id) and
 * the pickup sound of the matching enemy drop plays instead (sound library
 * 2: big energy $02, missile $03, super $04, power bomb $05; Eproj_Pickup_*).
 * With the message box shown, DisplayMessageBox's CancelSoundEffects would
 * cut a sound queued before it, so the sound is queued on the box's first
 * wait frame, when no music is pending (stock always has the fanfare's
 * scheduled room music pending there). With no-freeze it is queued at the
 * skipped box call instead. "First of its kind" is decided from guest state
 * alone: max ammo 0 before the collect, max == the PLM argument after it.
 *
 * mute-jingle: skip the fanfare and delayed room-music restart for every
 * collect instruction, including major upgrades and first ammo pickups.
 * The room track continues; this takes priority over short-jingle, so no
 * replacement pickup sound is queued. Message boxes and suit animations
 * retain their normal behavior unless changed by their own options.
 */

#include <stdio.h>

#include "common_cpu_infra.h"
#include "mod_hook.h"
#include "mod_runtime.h"
#include "sm_mod_support.h"
#include "sm_item_pickup_plugin.h"
#include "snes/snes.h"

#define PACKAGE "super-metroid.pacing"
#define FEATURE "item-pickup"

#define RAM16(cpu, a) ((uint16_t)((cpu)->ram[(a)] | (cpu)->ram[(a) + 1] << 8))

enum {
  kJoypad1Held = 0x8B,
  kSfxReadPos2 = 0x644, kSfxWritePos2 = 0x647, kSfxMaxQueued2 = 0x654,
  kSfx2Queue = 0x666, kDebugDisableSounds = 0x5F5, kPowerBombStatus = 0x592,
  kGameState = 0x998,
  kMusicWritePos = 0x639, kMusicReadPos = 0x63B,
  kMaxMissiles = 0x9C8, kMaxSupers = 0x9CC, kMaxPowerBombs = 0x9D0,
  kMessageBoxIndex = 0x1C1F,
};

static bool g_skip_message, g_no_freeze, g_short_jingle, g_mute_jingle;
/* The unit's live state (sm_mod_support.h); the seamless-door path calls
 * SmItemPlanDoorMusic outside any hook, so it checks this too. */
static bool g_pickup_live;

typedef enum { kEtank, kReserve, kMissile, kSuper, kPowerBomb, kKinds } Kind;
typedef struct {
  uint16_t instr;      /* PLM instruction entry in bank $84 */
  uint16_t music_lda;  /* LDA #$0168 before JSL PlayRoomMusicTrackAfterAFrames */
  uint16_t box_lda;    /* LDA #index before JSL DisplayMessageBox */
  uint16_t box_jsl;    /* JSL DisplayMessageBox */
  uint16_t after;      /* INY after the box (documentation; see kBoxCalls) */
  uint16_t box_index;
  uint16_t max_addr;   /* 0: always minor */
  uint8_t sfx;
} Minor;
static const Minor kMinor[kKinds] = {
  {0x8968, 0x8975, 0x897C, 0x897F, 0x8983, 0x01, 0, 0x02},             /* E-tank */
  {0x8986, 0x8998, 0x899F, 0x89A2, 0x89A6, 0x19, 0, 0x02},             /* reserve */
  {0x89A9, 0x89C1, 0x89C8, 0x89CB, 0x89CF, 0x02, kMaxMissiles, 0x03},  /* missile */
  {0x89D2, 0x89EA, 0x89F1, 0x89F4, 0x89F8, 0x03, kMaxSupers, 0x04},    /* super */
  {0x89FB, 0x8A13, 0x8A1A, 0x8A1D, 0x8A21, 0x04, kMaxPowerBombs, 0x05},/* PB */
};
/* Major collect instructions, their music delay, and message-argument load.
 * Beam/equipment message IDs are loaded from the PLM argument, not immediate. */
static const struct { uint16_t instr, music_lda, box_lda; } kMajor[] = {
  {0x88B0, 0x88DE, 0x88E5}, /* beam */
  {0x88F3, 0x8905, 0x890C}, /* equipment */
  {0x891A, 0x8930, 0x8937}, /* grapple */
  {0x8941, 0x8957, 0x895E}, /* X-ray */
};
/* Every collect instruction's JSL DisplayMessageBox and the INY after it. */
static const struct { uint16_t jsl, after; } kBoxCalls[] = {
  {0x88EB, 0x88EF}, /* PlmInstr_PickupBeamAndShowMessage */
  {0x8912, 0x8916}, /* PlmInstr_PickupEquipmentAndShowMessage */
  {0x893A, 0x893E}, /* PlmInstr_PickupEquipmentAddGrappleShowMessage */
  {0x8961, 0x8965}, /* PlmInstr_PickupEquipmentAddXrayShowMessage */
  {0x897F, 0x8983}, /* PlmInstr_CollectHealthEnergyTank */
  {0x89A2, 0x89A6}, /* PlmInstr_CollectHealthReserveTank */
  {0x89CB, 0x89CF}, /* PlmInstr_CollectAmmoMissileTank */
  {0x89F4, 0x89F8}, /* PlmInstr_CollectAmmoSuperMissileTank */
  {0x8A1D, 0x8A21}, /* PlmInstr_CollectAmmoPowerBombTank */
};

/* QueueSfx2_Max6 ($80:90CB): the stock queue rules, written directly. */
static void QueueSfx2(CpuState *cpu, uint8_t id) {
  uint8_t *r = cpu->ram;
  const uint8_t max = 6;
  r[kSfxMaxQueued2] = max;
  if (((r[kSfxWritePos2] - r[kSfxReadPos2]) & 0xF) >= max) return;
  if (RAM16(cpu, kDebugDisableSounds) || RAM16(cpu, kGameState) >= 0x28 ||
      (RAM16(cpu, kPowerBombStatus) & 0x8000))
    return;
  uint8_t w = r[kSfxWritePos2], next = (uint8_t)((w + 1) & 0xF);
  if (next == r[kSfxReadPos2]) return; /* full: stock keeps the lower id */
  r[kSfx2Queue + w] = id;
  r[kSfxWritePos2] = next;
  r[kSfx2Queue + next] = 0;
}

/* Before the collect instruction runs (max still stock). */
static bool MinorBefore(const CpuState *cpu, const Minor *m) {
  return !m->max_addr || RAM16(cpu, m->max_addr) != 0;
}
/* Inside the collect instruction: max already raised by the PLM argument
 * at bank $84:Y; the first expansion of a kind leaves max == argument. */
static bool MinorAfter(const CpuState *cpu, const Minor *m) {
  return !m->max_addr || RAM16(cpu, m->max_addr) != SmModReadRom16(0x840000u | cpu->Y);
}

/* $84:8BDD PlmInstr_ClearMusicQueueAndQueueTrack. Y -> track byte; the next
 * PLM instruction follows it. */
uint32 SmItemFanfareHook(CpuState *cpu, uint32 pc24) {
  uint16_t next = SmModReadRom16(0x840000u | (uint16_t)(cpu->Y + 1));
  for (int k = 0; k < kKinds; ++k)
    if (kMinor[k].instr == next && (g_mute_jingle || MinorBefore(cpu, &kMinor[k])))
      return (pc24 & 0xFF0000u) | 0x8C05u;
  if (g_mute_jingle)
    /* All six Varia/Gravity lists clear charge before the equipment collect. */
    if (next == 0xE29D &&
        SmModReadRom16(0x840000u | (uint16_t)(cpu->Y + 3)) == 0x88F3)
      return (pc24 & 0xFF0000u) | 0x8C05u;
  if (g_mute_jingle)
    for (size_t i = 0; i < sizeof(kMajor) / sizeof(kMajor[0]); ++i)
      if (kMajor[i].instr == next) return (pc24 & 0xFF0000u) | 0x8C05u;
  return 0;
}

/* LDA #$0168 before a collect instruction schedules the room-music restart. */
uint32 SmItemRoomMusicHook(CpuState *cpu, uint32 pc24) {
  for (int k = 0; k < kKinds; ++k) {
    const Minor *m = &kMinor[k];
    if (m->music_lda != (uint16_t)pc24) continue;
    return (g_mute_jingle || MinorAfter(cpu, m)) ? (pc24 & 0xFF0000u) | m->box_lda : 0;
  }
  if (g_mute_jingle)
    for (size_t i = 0; i < sizeof(kMajor) / sizeof(kMajor[0]); ++i)
      if (kMajor[i].music_lda == (uint16_t)pc24)
        return (pc24 & 0xFF0000u) | kMajor[i].box_lda;
  return 0;
}

static unsigned MusicWord(const uint8_t *ram, unsigned at) { return ram[at] | ram[at+1]<<8; }
static void MusicSet(uint8_t *ram, unsigned at, unsigned value) {
  ram[at]=(uint8_t)value;ram[at+1]=(uint8_t)(value>>8);
}
static bool DelayedFanfareReturn(const uint8_t *ram) {
  unsigned state=MusicWord(ram,kGameState);
  if (!g_pickup_live || !g_no_freeze || state<9 || state>11 || MusicWord(ram,0x63d) ||
      MusicWord(ram,0x63f)<=8 || ram[0x64c]!=2) return false;
  unsigned read=MusicWord(ram,kMusicReadPos),write=MusicWord(ram,kMusicWritePos);
  if ((read & ~14u) || (write & ~14u) || read == write ||
      MusicWord(ram,0x619+read) || MusicWord(ram,0x629+read)!=360) return false;
  return true;
}
bool SmItemPlanDoorMusic(uint8_t ram[0x20000]) {
  if (!DelayedFanfareReturn(ram)) return false;
  unsigned read=MusicWord(ram,kMusicReadPos),write=MusicWord(ram,kMusicWritePos);
  unsigned data=MusicWord(ram,0x7f3),track=0,delay=8;
  /* Zero-valued room fields inherit the last requested room music, which
   * may still be behind the fanfare. A later bank replaces earlier tracks. */
  for (unsigned p=(read+2)&14;p!=write;p=(p+2)&14) {
    unsigned entry=MusicWord(ram,0x619+p),wait=MusicWord(ram,0x629+p);
    if (!wait) continue;
    if (wait!=6 && wait!=8) return false; /* preserve other scripted cues */
    if (entry&0x8000) { data=entry&255;track=0; }
    else if (entry<0x80) { track=entry;delay=wait; }
    else return false;
  }
  unsigned room_data=MusicWord(ram,0x7cb),room_track=MusicWord(ram,0x7c9);
  if (room_data>255 || room_track>=0x80) return false;
  if (room_data) {
    if (data!=room_data && !room_track) track=0;
    data=room_data;
  }
  if (room_track) { track=room_track;delay=6; }
  /* The native ring has eight slots and treats read==write as empty. Keep
   * the active silence/return marker and its live timer; replace obsolete
   * future room changes with at most one bank and one track. */
  for (unsigned p=0;p<16;p+=2) if (p!=read) {
    MusicSet(ram,0x619+p,0);MusicSet(ram,0x629+p,0);
  }
  unsigned next=(read+2)&14;
  if (data!=MusicWord(ram,0x7f3)) {
    MusicSet(ram,0x619+next,0xff00|data);MusicSet(ram,0x629+next,8);next=(next+2)&14;
  }
  if (track) {
    MusicSet(ram,0x619+next,track);MusicSet(ram,0x629+next,delay);next=(next+2)&14;
  }
  MusicSet(ram,kMusicWritePos,next);
  return true;
}
uint32 SmItemLoadRoomMusicHook(CpuState *cpu, uint32 pc24) {
  return SmItemPlanDoorMusic(cpu->ram) ? (pc24&0xff0000u)|0xe09au : 0;
}
uint32 SmItemLoadRoomTrackHook(CpuState *cpu, uint32 pc24) {
  return SmItemPlanDoorMusic(cpu->ram) ? (pc24&0xff0000u)|0xe112u : 0;
}
/* BCS after HasQueuedMusic. Only the active fanfare return can continue
 * behind doorway travel; an in-progress bank upload retains its wait. */
uint32 SmItemDoorMusicHook(CpuState *cpu, uint32 pc24) {
  if (!cpu->_flag_C || !SmItemPlanDoorMusic(cpu->ram)) return 0;
  cpu->_flag_C=0;
  return (pc24 & 0xff0000u) | 0xe66au;
}

/* JSL DisplayMessageBox in a collect instruction (no-freeze). */
uint32 SmItemMessageHook(CpuState *cpu, uint32 pc24) {
  if (!g_pickup_live) return 0;
  if (g_short_jingle && !g_mute_jingle)
    for (int k = 0; k < kKinds; ++k)
      if (kMinor[k].box_jsl == (uint16_t)pc24 && MinorAfter(cpu, &kMinor[k]))
        QueueSfx2(cpu, kMinor[k].sfx);
  for (size_t i = 0; i < sizeof(kBoxCalls) / sizeof(kBoxCalls[0]); ++i)
    if (kBoxCalls[i].jsl == (uint16_t)pc24)
      return (pc24 & 0xFF0000u) | kBoxCalls[i].after;
  return 0;
}

/* $85:84A0 DEX of HandleMessageBoxInteraction's minimum wait (X = frames
 * left, 16-bit). */
uint32 SmMessageBoxWaitHook(CpuState *cpu, uint32 pc24) {
  (void)pc24;
  if (!g_pickup_live) return 0;
  uint16_t box = RAM16(cpu, kMessageBoxIndex) & 0xFF;
  if (g_short_jingle && !g_mute_jingle && cpu->X == 0x168 &&
      RAM16(cpu, kMusicReadPos) == RAM16(cpu, kMusicWritePos)) {
    for (int k = 0; k < kKinds; ++k)
      if (kMinor[k].box_index == box) QueueSfx2(cpu, kMinor[k].sfx);
  }
  if (g_skip_message && g_snes) {
    uint16_t pad = (uint16_t)(snes_readReg(g_snes, 0x4218) |
                              snes_readReg(g_snes, 0x4219) << 8);
    if (pad & ~RAM16(cpu, kJoypad1Held)) cpu->X = 1;
  }
  return 0;
}

static void SmItemPickupActivate(void) {
  g_skip_message = SmModOptionBool(PACKAGE, FEATURE, "skip-message", true);
  g_no_freeze = SmModOptionBool(PACKAGE, FEATURE, "no-freeze", false);
  g_short_jingle = SmModOptionBool(PACKAGE, FEATURE, "short-jingle", true);
  g_mute_jingle = SmModOptionBool(PACKAGE, FEATURE, "mute-jingle", false);
  uint32_t hooks[32];
  size_t n = 0;
  if (g_skip_message || (g_short_jingle && !g_mute_jingle)) hooks[n++] = 0x8584A0;
  if (g_short_jingle || g_mute_jingle) {
    hooks[n++] = 0x848BDD;
    for (int k = 0; k < kKinds; ++k) hooks[n++] = 0x840000u | kMinor[k].music_lda;
  }
  if (g_mute_jingle)
    for (size_t i = 0; i < sizeof(kMajor) / sizeof(kMajor[0]); ++i)
      hooks[n++] = 0x840000u | kMajor[i].music_lda;
  if (g_no_freeze) {
    hooks[n++] = 0x82E071;hooks[n++] = 0x82E0D5;hooks[n++] = 0x82E668;
  }
  if (g_no_freeze)
    for (size_t i = 0; i < sizeof(kBoxCalls) / sizeof(kBoxCalls[0]); ++i)
      hooks[n++] = 0x840000u | kBoxCalls[i].jsl;
  /* QueueSfx2 mirrors QueueSfx2_Max6 ($80:90CB); the fanfare hook recognises
   * the collect instructions (and ClearChargeBeamCounter) by address. */
  static const uint32_t kRoutines[] = {0x8090CB, 0x848968, 0x848986, 0x8489A9, 0x8489D2,
      0x8489FB, 0x8488B0, 0x8488F3, 0x84891A, 0x848941, 0x84E29D};
  SmModUnit unit = {.name = "item-pickup", .hooks = hooks, .hook_count = n,
      .routines = kRoutines, .routine_count = sizeof(kRoutines) / sizeof(kRoutines[0]),
      .live = &g_pickup_live};
  SmModArmUnit(&unit);
  SmModSummary("item-pickup", "%s%s%s%s", g_skip_message ? "skip message " : "",
               g_no_freeze ? "no freeze " : "", g_short_jingle ? "short jingle " : "",
               g_mute_jingle ? "mute jingle" : "");
}

static void SmItemPickupReset(void) {
  g_skip_message=g_no_freeze=g_short_jingle=g_mute_jingle=g_pickup_live=false;
}
SNES_MOD_CONSTRUCTOR(sm_register_item_pickup_plugin) {
  snes_mod_register_reset_callback(SmItemPickupReset);
  snes_mod_register_activation_plugin("super-metroid.pacing.item-pickup",
                                      SmItemPickupActivate);
}
