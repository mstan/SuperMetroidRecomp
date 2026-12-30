/* sm_host_units.c -- see sm_host_units.h.
 *
 * Declarations. Each list says what the host code assumes; the engine checks
 * it objectively (snesrecomp mod_group.h). Which routines and tables are
 * listed is a reading of the host code -- every address is cited where it is
 * used -- so the lists are judgement; the verdicts are evidence. */
#include "sm_host_units.h"

#include <stdio.h>
#include <string.h>

#include "host_report.h"
#include "mod_group.h"
#include "mod_runtime.h"
#include "mods/sm_world.h"
#include "sm_activity.h"
#include "sm_pause_options.h"
#include "sm_renderer.h"
#include "sm_rooms.h"
#include "mods/sm_site_code.h"
#include "sm_video.h"
#include "sm_replay.h"
#include "sm_content.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

/* The world parser (mods/sm_world.c) and the room preview walk the title's
 * room and door headers (SmWorldLayoutRanges, added to the units marked
 * `world`); every feature built on them is off for an image that edits them
 * beyond what the title has reviewed. */

/* ---- custom renderer (sm_renderer.c, sm_room_preview.c) ---------------- */
static const uint32_t kRendererRoutines[] = {
  0x8884B9,  /* HdmaObjectHandler */
  0x888000,  /* LayerBlendingHandler */
  0x82E783,  /* LoadCRETilesTilesetTilesAndPalette: CRE $B9:8000 */
  0x82E7D3,  /* LoadLevelDataAndOtherThings: CRE $B9:A09D */
  0x82EA73,  /* LoadLevelScrollAndCre */
  0xA0944A,  /* WriteEnemyOams */
  0x8882C1,  /* InitializeSpecialEffectsForNewRoom */
  0xA08D64,  /* ProcessEnemyTilesets */
  0x82DE12, 0x82DE6F, 0x82DEF2,   /* LoadDoorHeader, LoadRoomHeader, LoadStateHeader */
};
static const SnesModDataRange kRendererData[] = {
  {0x8FE7A7, 58},    /* tileset table, 29 sets (sm_room_preview.c) */
  {0x89AA4A, 6},     /* water colours */
  {0x88AEC1, 184},   /* West Ocean HDMA bands, 23 */
  {0x88ADA6, 12},    /* West Ocean sky rows */
  {0xA0B3C3, 512},   /* water wave table */
};
/* Tables the renderer reads from the loaded image as it draws. On the
 * original's image an edit of them is a mod's new artwork or tuning, and is
 * drawn. A title whose image is not the verified ROM (sm_content.h
 * `prepare_rom`) may have put anything there, so there they are checked like
 * the rest. */
/* The door object headers and their instruction lists (sm_door.h): an object's
 * kind is its header's address, its phase the place it has reached in its list. */
#define SM_DOOR_TABLES \
  {0x84BAF4, 6}, {0x84BA4C, 0x33},   /* the Bomb Torizo hatch */ \
  {0x84BE4B, 0xA7F}                  /* unlocking conditions, lists, headers to $84:C8C9 */
static const SnesModDataRange kRendererTables[] = {
  SM_DOOR_TABLES,
  SM_WORLD_COMMON_TILES,   /* the shared tiles' addresses, in the loaders' operands */
  {0xA0B5C3, 128},   /* the sine table's cosine quarter */
  {0x90C791, 20}, {0x90C7DF, 506},   /* arm cannon frames and offsets */
  {0x91B629, 2024},  /* pose parameters, 253 poses */
  {0x92808D, 0x15CA},   /* Samus spritemap and tile-set tables */
  {0x91D2D6, 68},    /* X-ray beam angles */
  {0x84839D, 0x3A},  /* item drawing pointers */
  {0x91C9D4, 512},   /* absolute tangent table */
  {0x889246, 0x1060},   /* Power Bomb explosion shapes */
  {0x899800, 0x1201},   /* Power Bomb window edges */
  {0x88E0D5, 2},     /* final beam origin */
  {0x93A1A1, 0x90},  /* projectile spritemap pointers */
  {0xA993BB, 16},    /* Mother Brain's shake offsets */
  {0x86846B, 144},   /* earthquake offsets */
  {0xA6F610, 6},     /* Ceres shaft script */
};

/* ---- connected rooms (sm_room_runtime.c, sm_rooms.c, hooks) ------------ */
static const uint32_t kRoomsHooks[] = {
  /* entities */ 0xa08fd4, 0xa09168, 0xa0a391, 0x868104, 0x868124, 0x868118, 0x868091, 0x869a6c, 0x869b01,
  0x8680fe, 0xa09419, 0x938070, 0x9381d0,
  /* enemy projectiles */ 0x868886, 0x86889e, 0x86889d, 0x8688b5,
  /* actors */ 0xa0c845, 0xa0c879,
  /* contacts */ 0xa09a5a, 0xa0a143, 0xa09b7f, 0xa0a236, 0xa09d23, 0xa09923, 0xa099f9,
  0x86efea, 0xa0a326, 0x868d5c,
  /* fire geyser (shared with spin hazards) */ 0xa0a07a,
  /* shots */ 0x94a1b5, 0x94a1d6, 0x94a1cd, 0x94a1ee, 0x94a2a8, 0x94a337, 0x94a3bb,
  0x94a3c3, 0x94a3cd, 0x94a44d, 0x94a455, 0x94a45f, 0x94a4c6, 0x94a530,
};
/* Original routines the resident rooms run or mirror (sm_room_runtime.c). */
static const uint32_t kRoomsRoutines[] = {
  0x82DEF2, 0x84846A, 0x8484E7, 0x8485B4, 0x868000, 0x868104, 0x878064, 0x8884B9,
  0x8DC527, 0x94A1B5, 0x94A1D6, 0xA08A1E, 0xA08A9E, 0xA08EB6, 0xA08FD4, 0xA09894,
  0xA0996C, 0xA09A5A, 0xA09B7F, 0xA09D23, 0xA0A07A, 0xA0A143, 0xA0A236, 0xA0A306,
  0xB4BC82, 0x8483D7 /* SpawnHardcodedPlm, the escape door */,
  0x89AB82 /* LoadFXHeader */, 0x94A91F /* grapple block reaction */,
  0xA09E9A /* grapple against enemies */,
  0xA5E91C /* the dead Spore Spawn's palette */,
};
static const SnesModDataRange kRoomsData[] = {
  {0xa7c168, 18}, {0xa786c7, 32}, {0xa7a716, 512}, /* cleared lair */
  {0x869a6c, 7}, {0x869b01, 7}, /* horizontal ring bounds */
  {0x949EA6, 0x90},  /* block PLMs by BTS incl. door caps $40+ (sm_room_runtime.c:607/668) */
};

/* Objects and routines the room runtime knows by address, and the common art it
 * loads as the original's loaders do (sm_room_runtime.c, sm_rooms.c). Checked
 * like kRendererTables. */
static const SnesModDataRange kRoomsTables[] = {
  SM_DOOR_TABLES,
  {0x8487CD, 16},      /* PLM tile transfers */
  {0x84D0D8, 20},      /* grapple blocks */
  {0x84DA8C, 16},      /* the sandpit setup */
  {0x84EED7, 252},     /* items */
  {0x86E64B, 56},      /* the four fixed enemy projectiles */
  {0x8FC97B, 19},      /* a scenic room setup, mirrored */
  {0x9BC4F0, 16},      /* the grapple beam's idle routine */
  {0x9A8000, 0x200}, {0x9AB200, 0x2000}, {0x9AD200, 0x2E00},   /* common sprite art */
  {0xA0DAFF, 64}, {0xA0E1FF, 128}, {0xA0E2FF, 0x1C0}, {0xA0F353, 64},   /* enemies */
};

/* ---- seamless doors (sm_seamless.c, body/inside/solid hooks) ----------- */
static const uint32_t kSeamlessHooks[] = {
  0x949527, 0x94953e,             /* body dispatch (shared with shot blocks, doors) */
  0x949b9e, 0x949bd3, 0x949c18,   /* inside */
  0xa0a9e1,                       /* solid entry */
};
static const uint32_t kSeamlessRoutines[] = {
  0x8091EE, 0x80A176, 0x80A2F9, 0x80A33A, 0x80A37B, 0x82DDF1, 0x82DE12, 0x82DE6F,
  0x82DEF2, 0x82DFC7, 0x82E071, 0x82E0D5, 0x82E139, 0x82E783, 0x82E7D3, 0x82E8EB,
  0x8483C3, 0x84846A, 0x8484E7, 0x8485B4, 0x868016, 0x878016, 0x8882AC, 0x8882C1,
  0x88851C, 0x88D865, 0x8DC4D8, 0x90AC8D, 0x91DEE6, 0xA0884D, 0xA08A1E, 0xA08A9E,
  0x90AD22,  /* ResetProjectileData */
  0x89AB82, 0x82E97C,   /* LoadFXHeader, library background */
  0x8085C6, 0x80858C,   /* the explored map, saved and loaded on an area change */
  0xA5E91C,             /* the dead Spore Spawn's palette */
};
static const SnesModDataRange kSeamlessData[] = {
  {0x949EA6, 0x90},
};

static const SnesModDataRange kSeamlessTables[] = {
  SM_DOOR_TABLES,
  {0x88D939, 16},   /* the Ceres shaft's HDMA list */
};

/* ---- extra off-screen activity (viewport hooks) ------------------------ */
static const uint32_t kActivityHooks[] = {0xa0ad79, 0xa0ad85, 0xa0adf5, 0xa0ae05,
    0x8187bd, 0x818871, 0x818a68, 0x818acb, 0x818b35, 0x818ba9, 0x818c1e, 0x818c93};

/* ---- pause menu Options tab (sm_pause_options.c, sm_rom_glyphs.c) ------ */
static const uint32_t kPauseRoutines[] = {
  0x80894D, 0x808924, 0x809B44, 0x82A50C, 0x82A92B, 0x82A5B7, 0x829156, 0x829186,
  0x809049, 0x808146,
};
static const SnesModDataRange kPauseData[] = {
  {0xB68000, 0x8000},  /* pause tiles, font $B6:C000, tilemap $B6:E000, palette $B6:F000 */
  {0x9AB200, 0x2000},  /* HUD tiles */
  {0x80988B, 0x100},   /* HUD tilemap entries (sm_rom_glyphs.c:406) */
};

/* Requirements (mod_group.h `needs`): connected rooms run in the custom
 * renderer's room pipeline; seamless doors are crossings between connected
 * rooms. */
static const char *const kNeedsRenderer[] = {"custom renderer"};
static const char *const kNeedsRooms[] = {"connected rooms"};

typedef struct HostUnit {
  const char *name;
  const uint32_t *hooks; size_t hook_count;
  const uint32_t *routines; size_t routine_count;
  const SnesModDataRange *data; size_t data_count;
  const char *const *needs; size_t need_count;
  bool world;   /* also relies on the title's room and door headers */
  const SnesModDataRange *tables; size_t table_count;   /* see kRendererTables */
  bool wanted, live;
  bool left;   /* went off, or was restored while off, since the last frame boundary */
} HostUnit;

static HostUnit s_units[SM_HOST_UNIT_COUNT] = {
  [SM_HOST_RENDERER] = {"custom renderer", NULL, 0, kRendererRoutines, N(kRendererRoutines),
                        kRendererData, N(kRendererData), NULL, 0, true,
                        kRendererTables, N(kRendererTables)},
  [SM_HOST_ROOMS] = {"connected rooms", kRoomsHooks, N(kRoomsHooks), kRoomsRoutines,
                     N(kRoomsRoutines), kRoomsData, N(kRoomsData), kNeedsRenderer, 1, true,
                     kRoomsTables, N(kRoomsTables)},
  [SM_HOST_SEAMLESS] = {"seamless doors", kSeamlessHooks, N(kSeamlessHooks), kSeamlessRoutines,
                        N(kSeamlessRoutines), kSeamlessData, N(kSeamlessData), kNeedsRooms, 1, true,
                        kSeamlessTables, N(kSeamlessTables)},
  [SM_HOST_ACTIVITY] = {"extra off-screen activity", kActivityHooks, N(kActivityHooks),
                        NULL, 0, NULL, 0},
  [SM_HOST_PAUSE_TAB] = {"pause menu options tab", NULL, 0, kPauseRoutines, N(kPauseRoutines),
                         kPauseData, N(kPauseData)},
};

static void UnitChanged(void *context, bool live, const char *reason) {
  (void)reason;
  HostUnit *u = context;
  /* The leave itself runs at the next frame boundary (SmHostUnitsLeaveOff):
   * this may run in the middle of an image edit or a state restore. */
  if (!live) u->left = true;
  u->live = live;
}

/* A restore while the unit is off: what it holds across frames leaves again,
 * at the same boundary. */
static void UnitUnwind(void *context) { ((HostUnit *)context)->left = true; }

static void Request(HostUnit *u) {
  /* Original code relied on at sites no certified routine covers. */
  SnesModDataRange code[16];
  size_t code_count = 0;
  if (!SmSiteCodeCollect(u->hooks, u->hook_count, code, &code_count, 16))
    fprintf(stderr, "[mods] %s: more original-code ranges than fit\n", u->name);
  SnesModDataRange data[64];
  size_t data_count = 0;
  _Static_assert(SM_WORLD_LAYOUT_RANGES + N(kRendererData) + N(kRendererTables) <= 64 &&
                 SM_WORLD_LAYOUT_RANGES + N(kRoomsData) + N(kRoomsTables) <= 64 &&
                 SM_WORLD_LAYOUT_RANGES + N(kSeamlessData) + N(kSeamlessTables) <= 64, "data ranges fit");
  if (u->world) {
    SmWorldRange layout[SM_WORLD_LAYOUT_RANGES];
    SmWorldLayoutRanges(layout);
    for (size_t i = 0; i < N(layout); ++i)
      data[data_count++] = (SnesModDataRange){layout[i].pc24, layout[i].length};
  }
  for (size_t i = 0; i < u->data_count; ++i) data[data_count++] = u->data[i];
  for (size_t i = 0; g_sm_content.prepare_rom && i < u->table_count; ++i)
    data[data_count++] = u->tables[i];
  SnesModGroupDecl d = {
    .name = u->name,
    .hooks = u->hooks, .hook_count = (unsigned)u->hook_count,
    .routines = u->routines, .routine_count = (unsigned)u->routine_count,
    .data = data, .data_count = (unsigned)data_count,
    .on_change = UnitChanged, .context = u,
    .code = code, .code_count = (unsigned)code_count,
    .needs = u->needs, .need_count = (unsigned)u->need_count,
    .unwind_restored = UnitUnwind,
  };
  u->live = false;
  (void)snes_mod_group_request(&d);
}

static bool Wanted(SmHostUnit unit) {
  /* A title requests nothing for a feature it does not offer (sm_content.h). */
  const SmContentFeatures *offers = &g_sm_content.offers;
  switch (unit) {
  case SM_HOST_RENDERER:
    return SmContentRenderer() && (g_sm_video.enhanced || g_sm_video.fps_enabled || g_sm_video.connected_rooms ||
           SmActivityNetworkWide() || SmRendererNeedsSightMask());
  case SM_HOST_ROOMS: return offers->connected_rooms && g_sm_video.connected_rooms;
  case SM_HOST_SEAMLESS:
    return offers->connected_rooms && offers->seamless_doors &&
           g_sm_video.connected_rooms && g_sm_video.seamless;
  case SM_HOST_ACTIVITY: return offers->offscreen_activity && SmActivityRequestedExtra() != 0;
  case SM_HOST_PAUSE_TAB: return offers->pause_options;
  default: return false;
  }
}

void SmHostUnitsSync(void) {
  for (unsigned i = 0; i < SM_HOST_UNIT_COUNT; ++i) {
    HostUnit *u = &s_units[i];
    bool want = Wanted((SmHostUnit)i);
    /* A mod-plan reset forgets every group: re-request what is wanted. */
    bool known = snes_mod_group_find(u->name) >= 0;
    if (want && (!u->wanted || !known)) Request(u);
    else if (!want && u->wanted && known) {
      snes_mod_group_withdraw(snes_mod_group_find(u->name));
      u->live = false;   /* the setting's own off path, not a unit transition */
      u->left = false;
    }
    u->wanted = want;
  }
}

void SmHostUnitsStart(void) {
  SmHostUnitsSync();
  host_report_breadcrumb("custom renderer: %d aspect=%s fps=%u hud=%d",
                         SmHostUnitLive(SM_HOST_RENDERER), SmAspectName(g_sm_video.aspect),
                         g_sm_video.fps, g_sm_video.hud_anchored);
}

/* The engine decides requirements with the rest of each unit's checks, so a
 * unit's own verdict is the whole answer. */
bool SmHostUnitLive(SmHostUnit unit) {
  if ((unsigned)unit >= SM_HOST_UNIT_COUNT) return false;
  const HostUnit *u = &s_units[unit];
  return u->wanted && u->live;
}

const char *SmHostUnitOffReason(SmHostUnit unit) {
  if ((unsigned)unit >= SM_HOST_UNIT_COUNT || !s_units[unit].wanted || SmHostUnitLive(unit))
    return NULL;
  const char *r = snes_mod_group_reason(snes_mod_group_find(s_units[unit].name));
  return r && *r ? r : "waiting for the machine";
}

void SmHostUnitsLeaveOff(void) {
  bool rooms_left = false;
  for (unsigned i = 0; i < SM_HOST_UNIT_COUNT; ++i) {
    HostUnit *u = &s_units[i];
    if (!u->left) continue;
    u->left = false;
    if (SmHostUnitLive((SmHostUnit)i)) continue;   /* back on already */
    switch ((SmHostUnit)i) {
    case SM_HOST_PAUSE_TAB:
      if (SmPauseOptions_IsActive()) SmPauseOptions_SetActive(false);
      break;
    case SM_HOST_ROOMS:      /* also when the renderer it requires went off */
      rooms_left = true;
      break;
    default:   /* seamless doors and extra activity hold no state across frames */
      break;
    }
  }
  if (rooms_left && !SmHostUnitLive(SM_HOST_ROOMS)) SmRoomsReset();
}

bool SmConnectedRoomsEnabled(void) { return SmHostUnitLive(SM_HOST_ROOMS); }
SmVideoSettings SmVideoPresented(void) {
  SmVideoSettings presented = g_sm_video;
  if (!SmHostUnitLive(SM_HOST_RENDERER)) {
    presented.enhanced = false;
    presented.fps_enabled = false;
  }
  return presented;
}

SmViewport SmPresentedViewport(int drawable_w, int drawable_h) {
  SmVideoSettings presented = SmVideoPresented();
  SmViewport view = SmCalculateViewport(&presented, drawable_w, drawable_h);
  SmActivityViewport(&view);
  SmReplayViewport(&view);
  if (!SmHostUnitLive(SM_HOST_RENDERER) && view.width != SM_STOCK_WIDTH) {
    /* A netplay activity view or a replay recorded wide: still stock. */
    SmVideoSettings stock = presented;
    stock.enhanced = false;
    view = SmCalculateViewport(&stock, drawable_w, drawable_h);
  }
  return view;
}
bool SmSeamlessEnabled(void) { return SmHostUnitLive(SM_HOST_SEAMLESS); }

const char *SmHostUnitName(SmHostUnit unit) {
  return (unsigned)unit < SM_HOST_UNIT_COUNT ? s_units[unit].name : "";
}

/* A mod-plan reset (snes_mod_group_reset) already called UnitChanged(false)
 * for live units; request the wanted ones again right away. */
static void HostUnitsReset(void) {
  for (unsigned i = 0; i < SM_HOST_UNIT_COUNT; ++i) s_units[i].wanted = false;
  SmHostUnitsSync();
}
SNES_MOD_CONSTRUCTOR(sm_register_host_units) {
  snes_mod_register_reset_callback(HostUnitsReset);
}
