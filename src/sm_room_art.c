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
  {0xa59f, 28, 22, 26}, {0xa6e2, 0, 6, 10},
  {0xcc6f, 76, 6, 10}, {0xcd13, 0, 6, 10},        /* Phantoon's hatch */
  {0xda60, 28, 6, 10}, {0xda60, 0, 22, 26}, {0xd9aa, 12, 6, 10}, {0xd78f, 0, 38, 42},   /* Draygon */
  {0xd48e, 6, 0, 6},
};
static const SmRockPattern kPatterns[] = {
  {0x91f8,16,0,0x8111,0}, /* Landing Site: uninterrupted cave rock. */
  {0x92fd,16,0,0x8111,0}, /* Parlor. */
  {0x92b3,4,2,0x8111,0}, {0x93aa,1,2,0x8111,0},
  {0x94fd,8,66,0x8111,64}, {0x9552,0,0,0x8d11,0}, {0x965b,0,2,0x8911,0},
  {0x93fe,50,34,0x8111,0}, /* West Ocean. */
  {0x9461,0,0,0x8111,0}, /* The other side of the West Ocean hatch. */
  {0x948c,0,0,0x8111,0}, /* Kihunter shaft. */
  {0x95d4,0,4,0x8111,0}, /* Landing Site tunnel. */
  {0x99f9,9,0,0x82e1,0}, /* Crateria super missile shaft. */
  {0x975c,0,1,0x82e2,0}, /* Old Tourian pit. */
  {0xa1d8,1,2,0x805f,0}, /* Blue Brinstar missile pedestal. */
  {0x9f11,1,2,0x81e9,0}, /* Blue Brinstar vertical shaft. */
  {0x9f64,32,2,0x81eb,0}, /* Blue Brinstar climb. */
  {0x9e9f,127,34,0x81e9,0}, /* Morph Ball elevator. */
  {0xd30b,0,33,0x8210,32}, /* Maridia elevator, below the steel shaft. */
  {0xd27e,0,0,0x8210,0}, /* Upper sand passage. */
  {0xacb3,1,0,0x8164,0}, /* Bubble Mountain. */
  {0xb07a,1,0,0x8164,0}, /* Bubble passage to Speed Booster. */
  {0xa253,1,4,0x8104,0}, /* Red Tower. */
  {0xa521,0,2,0x818f,0}, {0xa56b,0,2,0x818f,0},
  {0xb1e5,2,5,0x81ef,0}, {0xb236,5,32,0x81ef,0},
  {0xb283,3,0,0x81ef,0}, {0xb6c1,2,0,0x81ef,0},
  {0xcfc9,0,0,0x811d,0}, {0xd13b,0,0,0x8210,0},
  {0xd1a3,1,1,0x80bb,0}, {0xd2aa,0,0,0x8210,0},
  {0xd5a7,1,0,0x81e1,0}, {0xd617,0,0,0x81e1,0},
  {0xd72a,2,0,0x81e1,0}, {0xd78f,9,0,0x81e1,0},
  {0xd9aa,0,4,0x80be,0}, {0xd9fe,0,0,0x81e1,0},
  {0xda2b,0,0,0x81e1,0},
  {0xa471,8,3,0x8131,0}, /* Kraid approach shaft plating. */
  {0xa4da,17,17,0x8131,0}, /* Lower passage outside the lair. */
  {0xd340,45,31,0x8210,0}, /* Plasma Spark: sandstone below the pocket. */
  {0xd387,0,0,0x8210,0}, /* The other side of the Plasma Spark hatch. */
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
  {0x92fd, SM_ROLE_NEUTRAL_LIGHT},
  {0x96ba, SM_ROLE_NEUTRAL_LIGHT | SM_ROLE_METAL_SIDES | SM_ROLE_WALL_PIRATES | SM_ROLE_CLIMB_MIST},   /* Climb */
  {0x92b3, SM_ROLE_CUTOUT_ROCK}, {0x965b, SM_ROLE_CUTOUT_ROCK},
  {0x94fd, SM_ROLE_CUTOUT_ROCK | SM_ROLE_OPEN_WATER | SM_ROLE_OCEAN_SKY},
  {0x95d4, SM_ROLE_CUTOUT_ROCK},                      /* Landing Site tunnel */
  {0x968f, SM_ROLE_ROOF_CRAWLER},                     /* West Ocean connector */
  {0x975c, SM_ROLE_NEUTRAL_LIGHT | SM_ROLE_CLIMB_MIST},                       /* Pit */
  {0x9804, SM_ROLE_TORIZO_LOCK},
  {0x9ad9, SM_ROLE_INNER_HATCH},
  {0x9d19, SM_ROLE_CAVE_RECESS}, {0x9d9c, SM_ROLE_CAVE_RECESS},   /* Pink Brinstar */
  {0x9e11, SM_ROLE_CAVE_RECESS}, {0x9e52, SM_ROLE_CAVE_RECESS},
  {0x9df3, SM_ROLE_SPORE_HUSK},                       /* $9DC7's cleared state */
  {0x99bd, SM_ROLE_METAL_SIDES},
  {0xd646, SM_ROLE_DIG_APPROACH | SM_ROLE_WALL_COURSES}, {0xd69a, SM_ROLE_WALL_COURSES},
  {0xd8c5, SM_ROLE_WALL_COURSES}, {0xd6d0, SM_ROLE_WALL_COURSES},
  {0x9e9f, SM_ROLE_NEUTRAL_LIGHT}, {0x9f11, SM_ROLE_NEUTRAL_LIGHT},
  {0xa107, SM_ROLE_NEUTRAL_LIGHT},                    /* first missile room */
  {0xa253, SM_ROLE_NEUTRAL_LIGHT}, {0xa2ce, SM_ROLE_NEUTRAL_LIGHT},
  {0xa471, SM_ROLE_NEUTRAL_LIGHT}, {0xa4da, SM_ROLE_NEUTRAL_LIGHT},
  {0xa521, SM_ROLE_NEUTRAL_LIGHT}, {0xa56b, SM_ROLE_NEUTRAL_LIGHT},
  {0xa59f, SM_ROLE_NEUTRAL_LIGHT},
  {0xa5cb, SM_ROLE_NARROW_BG2},                       /* $A59F's cleared state: Kraid */
  {0xa641, SM_ROLE_NEUTRAL_LIGHT | SM_ROLE_BARE_LEFT},
  {0xa98d, SM_ROLE_SPIKE_WALL},                       /* Crocomire */
  {0xacf0, SM_ROLE_QUAKE_PATH},                       /* Speed Booster Hall */
  {0xad1b, SM_ROLE_QUAKE_SOURCE},                     /* Speed Booster */
  {0xcc27, SM_ROLE_STATUE_SIDE},                      /* Gravity Suit */
  {0xcd13, SM_ROLE_PHANTOON},
  {0xcd3f, SM_ROLE_CLEARED_BG2},                      /* its cleared state */
  {0xd340, SM_ROLE_PIPE_TRIGGER},                     /* Plasma Spark */
  {0xd408, SM_ROLE_WALL_COURSES | SM_ROLE_REPEAT_BACKDROP},   /* the pipe's gallery */
  {0xd48e, SM_ROLE_WALL_COURSES},
  {0xda60, SM_ROLE_DRAYGON},
  {0xda8c, SM_ROLE_CLEARED_BG2},                      /* its cleared state */
  {0xdd58, SM_ROLE_MOTHER_BRAIN},
  {0xdf45, SM_ROLE_CERES_SHAFT},
  {0xdf8d, SM_ROLE_CERES_CORRIDOR},
  {0xe06b, SM_ROLE_CERES_STAIRS},
  {0xe0b5, SM_ROLE_CERES_LAB},
};
/* Big Pink's hidden tunnel: the hopper room's entrance has a gray
 * kill-quota hatch at (30,6). */
static const SmTunnelDoor kTunnels[] = {{0x8e02, 1}};

const SmRoomArt kSmRoomArtOriginal = {
  kHatches, N(kHatches), kPatterns, N(kPatterns), kPortals, N(kPortals), kFills, N(kFills),
  kBackCaps, N(kBackCaps), kLayouts, N(kLayouts), kRooms, N(kRooms),
  0, 0, /* Recessed tunnels follow the live backdrop, including fades. */
  kTunnels, N(kTunnels),
};
const SmRoomArt *g_sm_room_art = &kSmRoomArtOriginal;
void SmRoomArtSet(const SmRoomArt *art) { g_sm_room_art = art ? art : &kSmRoomArtOriginal; }
