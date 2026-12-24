/* The original game's room recipes (sm_room_art.h). */
#include "sm_room_art.h"

#define N(a) (unsigned)(sizeof(a) / sizeof((a)[0]))

static const SmRoomHatch kHatches[] = {
  {0x96ba, 22, 0, 6},    /* Climb */
  {0x92fd, 22, 76, 80},  /* Parlor */
  {0x962a, 6, 0, 6},     /* Red Brinstar elevator */
  {0x948c, 22, 44, 48},  /* Crateria Kihunter */
  {0x9d9c, 54, 0, 6}, {0xafce, 54, 0, 6},
  {0x9dc7, 6, 42, 48}, {0xb139, 6, 42, 48},
  {0xab8f, 102, 32, 38}, {0xab07, 6, 74, 80},
  {0xa471, 22, 16, 22}, {0xa4da, 6, 10, 16},      /* Kraid's approach */
  {0xa56b, 28, 22, 26}, {0xa59f, 0, 22, 26},      /* Kraid's eye door and lair */
  {0xcc6f, 76, 6, 10}, {0xcd13, 0, 6, 10},        /* Phantoon's hatch */
};
static const SmRockPattern kPatterns[] = {
  {0x91f8,16,0,0x8111}, /* Landing Site: uninterrupted cave rock. */
  {0x92fd,16,0,0x8111}, /* Parlor. */
  {0x93fe,50,34,0x8111}, /* West Ocean. */
  {0x9461,0,0,0x8111}, /* The other side of the West Ocean hatch. */
  {0x948c,0,0,0x8111}, /* Kihunter shaft. */
  {0xacb3,1,0,0x8164}, /* Bubble Mountain. */
  {0xb07a,1,0,0x8164}, /* Bubble passage to Speed Booster. */
  {0xa471,8,3,0x8131}, /* Kraid approach shaft plating. */
  {0xa4da,17,17,0x8131}, /* Lower passage outside the lair. */
  {0xd340,45,31,0x8210}, /* Plasma Spark: sandstone below the pocket. */
  {0xd387,0,0,0x8210}, /* The other side of the Plasma Spark hatch. */
};
static const SmSceneryPortal kPortals[] = {
  {0x93fe,0x89e2,0x9461,true},{0x9461,0x8a12,0x93fe,true},
  {0xd340,0xa5b8,0xd387,false},{0xd387,0xa5d0,0xd340,false},
};
static const SmRockFill kFills[] = {
  {0x93fe,50,35,78,46,50,34,0x8111,false},
  {0x93fe,48,37,50,43,50,34,0x8111,false},
  {0x93fe,78,37,80,43,50,34,0x8111,false},
  {0xd340,49,0,63,22,45,31,0x8210,false},
  {0xd340,50,22,63,30,45,31,0x8210,false},
  {0xd340,48,21,50,27,45,31,0x8210,false},
  /* Kraid's lair: each new ceiling piece follows one of the existing pieces,
   * so the original rock/destruction producer owns its lifetime, including
   * reloads into the defeated room. No synthetic boss/event flags are needed. */
  {0xa59f,17,18,30,19,2,18,0x8109,true},
};
static const SmRockBackCap kBackCaps[] = {
  {0x93fe,49,38,46},{0x93fe,78,38,81},{0xd340,49,22,46},
};
static const SmRockLayoutId kLayouts[] = {
  {0x93fe,128,96,0x8c4b2363u},{0xd340,64,96,0xeb8d085cu},{0xa59f,32,32,0xe63af215u},
};
static const SmRoomRoles kRooms[] = {
  {0x91f8, SM_ROLE_LANDING_SHIP},
  {0x93fe, SM_ROLE_OPEN_WATER | SM_ROLE_OCEAN_SKY},   /* West Ocean */
  {0x9461, SM_ROLE_OPEN_WATER},
  {0x96ba, SM_ROLE_METAL_SIDES | SM_ROLE_WALL_PIRATES | SM_ROLE_CLIMB_MIST},   /* Climb */
  {0x975c, SM_ROLE_CLIMB_MIST},                       /* Pit */
  {0x9804, SM_ROLE_TORIZO_LOCK},
  {0x9d19, SM_ROLE_CAVE_RECESS}, {0x9d9c, SM_ROLE_CAVE_RECESS},   /* Pink Brinstar */
  {0x9e11, SM_ROLE_CAVE_RECESS}, {0x9e52, SM_ROLE_CAVE_RECESS},
  {0xa107, SM_ROLE_NEUTRAL_LIGHT},                    /* first missile room */
  {0xa253, SM_ROLE_NEUTRAL_LIGHT}, {0xa2ce, SM_ROLE_NEUTRAL_LIGHT},
  {0xa471, SM_ROLE_NEUTRAL_LIGHT}, {0xa4da, SM_ROLE_NEUTRAL_LIGHT},
  {0xa521, SM_ROLE_NEUTRAL_LIGHT}, {0xa56b, SM_ROLE_NEUTRAL_LIGHT},
  {0xa59f, SM_ROLE_NEUTRAL_LIGHT},
  {0xa641, SM_ROLE_NEUTRAL_LIGHT | SM_ROLE_BARE_LEFT},
  {0xa98d, SM_ROLE_SPIKE_WALL},                       /* Crocomire */
  {0xacf0, SM_ROLE_QUAKE_PATH},                       /* Speed Booster Hall */
  {0xad1b, SM_ROLE_QUAKE_SOURCE},                     /* Speed Booster */
  {0xcd13, SM_ROLE_PHANTOON},
  {0xdd58, SM_ROLE_MOTHER_BRAIN},
  {0xdf45, SM_ROLE_CERES_SHAFT},
  {0xdf8d, SM_ROLE_CERES_CORRIDOR},
  {0xe06b, SM_ROLE_CERES_STAIRS},
  {0xe0b5, SM_ROLE_CERES_LAB},
};

const SmRoomArt kSmRoomArtOriginal = {
  kHatches, N(kHatches), kPatterns, N(kPatterns), kPortals, N(kPortals), kFills, N(kFills),
  kBackCaps, N(kBackCaps), kLayouts, N(kLayouts), kRooms, N(kRooms),
};
const SmRoomArt *g_sm_room_art = &kSmRoomArtOriginal;
void SmRoomArtSet(const SmRoomArt *art) { g_sm_room_art = art ? art : &kSmRoomArtOriginal; }
