#pragma once
/* Host features that interpret the original game's code and data -- the
 * custom renderer (widescreen, presentation rate, sight mask), connected
 * rooms, seamless doors, extra off-screen activity and the pause menu's
 * Options tab -- are feature units like any mod (mods/sm_mod_support.h,
 * snesrecomp mod_group.h). Each declares the hooks it needs, the original
 * routines it assumes or mirrors and the original ROM data it reads at fixed
 * addresses; the engine decides on the loaded image and re-decides after
 * image edits. A unit that is off leaves the player's saved settings alone:
 * the feature simply does not run, the reason is printed once and shown in
 * the pause menu, and it comes back by itself when its checks hold again. */
#include <stdbool.h>

typedef enum SmHostUnit {
  SM_HOST_RENDERER,      /* custom renderer: enhanced view, rate, sight mask */
  SM_HOST_ROOMS,         /* connected rooms */
  SM_HOST_SEAMLESS,      /* seamless doors (with connected rooms) */
  SM_HOST_ACTIVITY,      /* extra off-screen activity */
  SM_HOST_PAUSE_TAB,     /* the pause menu's Options tab */
  SM_HOST_UNIT_COUNT
} SmHostUnit;

/* Request or withdraw each unit from what the live settings want. Cheap when
 * nothing changed; call at every frame boundary and when a machine starts. */
void SmHostUnitsSync(void);
/* The first sync of a machine; then the session log says how the picture is
 * drawn (only now is it decided whether the custom renderer runs). */
void SmHostUnitsStart(void);
/* Wanted by the settings AND its checks hold on the loaded image. */
bool SmHostUnitLive(SmHostUnit unit);
/* Wanted by the settings but off: why (else NULL). */
const char *SmHostUnitOffReason(SmHostUnit unit);
const char *SmHostUnitName(SmHostUnit unit);
/* At the frame boundary, before guest code runs (SmFrameBegin, after
 * SmHostUnitsSync): every unit that went off since the last boundary --
 * and every one that is off when a state was restored -- leaves cleanly. The
 * Options tab closes (a plain close; an in-flight host fade still finishes on
 * the guest's own words); connected rooms drops its resident rooms, camera
 * offset and published scene exactly as switching the setting off does, so
 * the next frame runs the original single-room game. */
void SmHostUnitsLeaveOff(void);
