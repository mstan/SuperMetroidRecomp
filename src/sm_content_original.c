/* SuperMetroidSNESRecomp: the original game (sm_content.h). */
#include "sm_content.h"

const SmContent g_sm_content = {
  .snapshot_prefix = "sm2-",
  .offers = {
    .widescreen = true, .high_fps = true, .connected_rooms = true, .seamless_doors = true,
    .offscreen_activity = true, .pause_options = true, .hd_mode7 = true, .diagnostics = true,
  },
};
