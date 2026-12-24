/* Tests of host code that consults host feature units (sm_host_units.h):
 * every unit holds, as on the original game. The units' own decision runs on
 * the engine's feature groups (sm_mod_units_test, snesrecomp test_mod_groups). */
#include "sm_host_units.h"
#include <stddef.h>
void SmHostUnitsSync(void) {}
bool SmHostUnitLive(SmHostUnit unit) { return (unsigned)unit < SM_HOST_UNIT_COUNT; }
const char *SmHostUnitOffReason(SmHostUnit unit) { (void)unit; return NULL; }
const char *SmHostUnitName(SmHostUnit unit) { (void)unit; return ""; }
#if defined(SM_HOST_UNITS_LIVE_VIDEO)
#include "sm_video.h"
bool SmConnectedRoomsEnabled(void) { return g_sm_video.connected_rooms; }
bool SmSeamlessEnabled(void) { return g_sm_video.connected_rooms && g_sm_video.seamless; }
SmVideoSettings SmVideoPresented(void) { return g_sm_video; }   /* the renderer holds */
#endif
