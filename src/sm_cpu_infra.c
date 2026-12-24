#include "common_cpu_infra.h"
#include "sm_rtl.h"
#include "sm_post_mortem.h"
#include "sm_replay.h"
#include "sm_video.h"
#include "sm_renderer.h"
#include "sm_display.h"
#include "sm_activity.h"
#include "sm_rooms.h"
#include "sm_seamless.h"
#include "sm_room_collision.h"
#include "mods/sm_mod_overlay.h"
#include "sm_direct_missile.h"
#include "mods/sm_global_controls_plugin.h"
#include "sm_host_units.h"

static void FollowSettings(void) {
  SmRoomCollisionSuspend();
  SmHostUnitsSync();
  SmHostUnitsLeaveOff();
  SmRoomCollisionResume();
}

static bool SmFrameBegin(uint32_t *inputs) {
  if (!SmActivityFrameBegin()) return false;
  /* Host feature units follow the live settings (sm_host_units.h). Image
   * edits are re-decided by the engine before guest code resumes. */
  FollowSettings();
  if (!SnesReplaySessionBegin(inputs)) return false;
  /* Playback has just set the recorded view: its units run from this very
   * frame, as they did while recording. */
  if (SnesReplaySessionPlaying()) FollowSettings();
  SmDirectMissileFrame(inputs);
  SmGlobalControlsApply(g_ram);
  SmRoomCollisionSuspend();
  bool rooms=SmConnectedRoomsEnabled(),seamless=SmSeamlessEnabled();
  if (seamless) SmSeamlessDoor(inputs);
  SmDisplay_SyncCaptureGeneration();
  /* A problem with a neighbouring room never holds up the game: the room is
   * left out, and without a scene the renderer shows none. */
  SmRoomsNativeFrame(g_ram,g_ppu->vram,rooms);
  (void)SmRoomsFrame(g_ram,rooms,SmActivityExtra(),g_sm_video.neighboring_logic,seamless);
  if (!SmRendererLatchRooms(SmRoomsScene())) (void)SmRendererLatchRooms(NULL);
  SmRoomCollisionResume();
  /* Playback may restore a checkpoint and change presentation at this exact
   * boundary, so latch objects after those changes. */
  if (SmHostUnitLive(SM_HOST_RENDERER) || rooms || SmModOverlayActive())
    SmRendererLatchObjectState(g_ram);
  return true;
}

/* Called by the framework from SnesInit, once the machine exists. */
static void SmInitialize(void) {
  /* Resident rooms are carried by both the file-state extension and the
   * rollback execution state. Reserve both chunks before pools can grow. */
  RtlSetStateExtraBound(SmExecStateBound);
  SmActivityInitialize();
  SmRoomsSetDoorEvent(SmActiveDoorEvent);
  SmRoomsSetEnemyReaction(SmActiveEnemyBlock);
  /* Add Super Metroid's object to the crash/exit report. Registered through
   * the framework hook rather than by forking post_mortem.c, which is how
   * this port previously carried its own 833-line copy of that file. */
  SmPostMortemRegister();
}

/* Game registration consumed by RtlRegisterGame() in main.c. The
 * `.title` / `.save_name_prefix` strings drive the save-file naming
 * (saves/save<N>.sav). run_frame / draw_ppu_frame are the per-frame
 * host hooks implemented in sm_rtl.c. */
const RtlGameInfo kSuperMetroidGameInfo = {
  .title = "sm",
  .initialize = &SmInitialize,
  .hardware_reset = &SmHardwareReset,
  .run_frame = &RunOneFrameOfGame,
  .frame_begin = &SmFrameBegin,
  .frame_end = &SnesReplaySessionEnd,
  .draw_ppu_frame = &SmDrawPpuFrame,
  .save_name_prefix = "save",
  .state_save_extra = &SmStateSaveExtra,
  .state_load_extra = &SmStateLoadExtra,
  .on_state_loaded = &SmOnStateLoaded,
  .snapshot_guard_identity = &SmSnapshotIdentity,
  .snapshot_preflight = &SmSnapshotPreflight,
  /* Rollback restores the guest scheduler continuation alongside RAM. */
  .exec_state_bound = &SmExecStateBound,
  .exec_state_save  = &SmExecStateSave,
  .exec_state_load  = &SmExecStateLoad,
};
