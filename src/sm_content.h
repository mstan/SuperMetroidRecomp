#pragma once
/* What this executable plays. Each executable built from this program links
 * exactly one definition of g_sm_content:
 *
 *   SuperMetroidSNESRecomp   src/sm_content_original.c   the original game
 *
 * A derived title (a repository that includes this one and adds its own
 * target with sm_add_title, CMakeLists.txt) supplies its own definition: for
 * instance a game the engine builds in memory at boot from the player's
 * verified ROM and the player's patch (title.json "fixed_content").
 *
 * Nothing is chosen at run time: an executable is one game with its own
 * settings, saves and mod catalog (title.json "data_dir"). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The host features this title offers. One not offered does not exist in the
 * executable: no setting, never requested, whatever a settings file says. An
 * offered one still runs only while its feature unit's checks hold on the
 * loaded image (sm_host_units.h). */
typedef struct SmContentFeatures {
  bool widescreen;          /* wider views; the custom renderer draws them */
  bool high_fps;            /* presentation above 60 Hz (custom renderer) */
  bool connected_rooms;     /* neighbouring rooms drawn and run (custom renderer) */
  bool seamless_doors;      /* walking through them (needs connected rooms) */
  bool offscreen_activity;  /* the game's own activation widened with the view */
  bool pause_options;       /* the pause menu's Options tab */
  bool hd_mode7;            /* high-resolution Mode 7 (custom renderer) */
  bool diagnostics;         /* the gameplay-recording switch */
} SmContentFeatures;

struct SmWorldProfile;   /* mods/sm_world.h */
struct SmRoomArt;        /* sm_room_art.h */

typedef struct SmContent {
  /* Savestate/rollback guard prefix (<= 4 characters): a state never loads
   * in the other executable. */
  const char *snapshot_prefix;
  SmContentFeatures offers;
  /* Where this content keeps its rooms and doors, and its room recipes. NULL:
   * the original's. Content with other rooms under the original's numbers
   * must give its own recipes, or an empty table. */
  const struct SmWorldProfile *world;
  const struct SmRoomArt *room_art;
  /* SnesDesktopHostGame.prepare_rom_with_reason for the image the engine
   * built (NULL: the verified ROM runs unchanged). */
  int (*prepare_rom)(uint8_t **rom, size_t *size, const char *path,
                     char *reason, size_t reason_cap);
  /* After the machine exists, before the feature units are decided: the
   * content's RAM claims (snes_mod_group_set_content_ram). */
  void (*machine_ready)(void);
  /* Battery persistence for content whose save code is not the original's
   * (the original's checksum observer in main.c otherwise). */
  void (*save_before_frame)(void);
  void (*save_after_frame)(void);
} SmContent;

extern const SmContent g_sm_content;

/* Does this title use the custom renderer at all? */
static inline bool SmContentRenderer(void) {
  return g_sm_content.offers.widescreen || g_sm_content.offers.high_fps ||
         g_sm_content.offers.connected_rooms;
}
