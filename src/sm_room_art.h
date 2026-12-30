#pragma once
/* Presentation recipes that name rooms: which authored blocks continue past a
 * room's edge, which doorways show the room beyond them, which rooms stage a
 * scene the original view only just frames. Coordinates are 16-pixel blocks
 * of that room; all artwork comes from the loaded cartridge and no recipe
 * alters the level, collision, scroll cells or PLMs.
 *
 * A room number means nothing outside the game it was read from. A title that
 * plays other content replaces the table with one for its own rooms, or with
 * an empty one (sm_content.h `room_art`): every room is then drawn from its
 * level data and tiles alone. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Vertical loading can leave a cap in the streamed tilemap after its scroll
 * origin changes: blocks [left,left+4) x [top,bottom) read the live level
 * instead, on both sides of the hatch. */
typedef struct SmRoomHatch { uint16_t room, left, top, bottom; } SmRoomHatch;
/* The block whose texture continues the room's solid padding, from row `top`. */
typedef struct SmRockPattern { uint16_t room, x, y, expected, top; } SmRockPattern;
/* The palette entry the rock of a tile set recedes into. */
typedef struct SmTilesetMatte { uint8_t tileset, colour; } SmTilesetMatte;
/* A tunnel (door header and direction) without a bubble of its own whose
 * paired entrance has a hatch: arrival and clearance use that one. */
typedef struct SmTunnelDoor { uint16_t door, direction; } SmTunnelDoor;
/* A widened doorway that shows the static room beyond it. */
typedef struct SmSceneryPortal {
  uint16_t room, door, destination;
  bool surroundings;
} SmSceneryPortal;
/* Solid blocks drawn with the texture of (source_x,source_y). With `run`,
 * column n of the fill follows source_x+n, and each piece appears only while
 * its source block is `expected`: the original's own producer owns it. */
typedef struct SmRockFill {
  uint16_t room, left, top, right, bottom, source_x, source_y, expected;
  bool run;
} SmRockFill;
/* A hidden reverse cap inside a filled pocket ((x,y), four blocks down) and
 * the column of the cap players see: the native opening animation must not
 * punch a hole in the fill. */
typedef struct SmRockBackCap { uint16_t room, x, y, front_x; } SmRockBackCap;
/* The layout the fills were drawn for: size in blocks and FNV-1a of the
 * decompressed level's block words. Another layout gets no fill. */
typedef struct SmRockLayoutId { uint16_t room, width, height; uint32_t hash; } SmRockLayoutId;

/* What a room is, where the code draws or runs it specially. The last three
 * name a room's state header instead, which no room header shares an address with. */
typedef enum SmRoomRole {
  SM_ROLE_METAL_SIDES = 1u << 0,      /* solid side padding continues the shaft wall */
  SM_ROLE_WALL_PIRATES = 1u << 1,     /* wall pirates keep moving one jump off screen */
  SM_ROLE_CLIMB_MIST = 1u << 2,       /* shares its screen-space mist with the other such room */
  SM_ROLE_LANDING_SHIP = 1u << 3,     /* the ship descends from above the room */
  SM_ROLE_CAVE_RECESS = 1u << 4,      /* matte is the cave background's blue-black shade */
  SM_ROLE_NEUTRAL_LIGHT = 1u << 5,    /* dry interior: seen from outside without that room's fixed colour */
  SM_ROLE_PHANTOON = 1u << 6,         /* unpowered: neutral light; the boss dissolves */
  SM_ROLE_OPEN_WATER = 1u << 7,       /* preview shares the room's additive water */
  SM_ROLE_OCEAN_SKY = 1u << 8,        /* streams its own sky rows */
  SM_ROLE_MOTHER_BRAIN = 1u << 9,     /* the beam's HDMA windows widen */
  SM_ROLE_TORIZO_LOCK = 1u << 10,     /* the encounter owns its door lock */
  SM_ROLE_CERES_SHAFT = 1u << 11,     /* Mode 7 elevator shaft */
  SM_ROLE_CERES_CORRIDOR = 1u << 12,  /* first corridor beyond the shaft */
  SM_ROLE_CERES_STAIRS = 1u << 13,    /* first column shakes with the escape */
  SM_ROLE_CERES_LAB = 1u << 14,       /* composed reveal; evacuation notice */
  SM_ROLE_BARE_LEFT = 1u << 15,       /* nothing continues past its left edge */
  SM_ROLE_SPIKE_WALL = 1u << 16,      /* a destructible spike column hides the blind side */
  SM_ROLE_QUAKE_SOURCE = 1u << 17,    /* its pickup starts the escape quake ... */
  SM_ROLE_QUAKE_PATH = 1u << 18,      /* ... which goes on in this room */
  SM_ROLE_ROOF_CRAWLER = 1u << 19,    /* its crawler keeps patrolling through its turn off screen */
  SM_ROLE_DRAYGON = 1u << 20,         /* BG2 is the boss's body, wherever it is */
  SM_ROLE_REPEAT_BACKDROP = 1u << 21, /* its one screen of BG2 continues beside it */
  SM_ROLE_WALL_COURSES = 1u << 22,    /* each course of the side wall continues */
  SM_ROLE_PIPE_TRIGGER = 1u << 23,    /* a door trigger in the left wall is drawn as rock */
  SM_ROLE_STATUE_SIDE = 1u << 24,     /* a statue stands in the left wall's second column */
  SM_ROLE_CUTOUT_ROCK = 1u << 25,     /* roof and floor are filled with a repeating cutout */
  SM_ROLE_SPORE_HUSK = 1u << 26,      /* state: the dead Spore Spawn still sets up its room */
  SM_ROLE_CLEARED_BG2 = 1u << 27,     /* state: the defeated boss's BG2 is cleared word by word */
  SM_ROLE_NARROW_BG2 = 1u << 28,      /* state: BG2 is one page wide */
  SM_ROLE_DIG_APPROACH = 1u << 29,   /* one way into the excavation, alternate return */
  SM_ROLE_INNER_HATCH = 1u << 30,    /* back-to-back hatches in a single allocation */
} SmRoomRole;
typedef struct SmRoomRoles { uint16_t room; uint32_t roles; } SmRoomRoles;   /* room or state header */

typedef struct SmRoomArt {
  const SmRoomHatch *hatches; unsigned hatch_count;
  const SmRockPattern *patterns; unsigned pattern_count;
  const SmSceneryPortal *portals; unsigned portal_count;
  const SmRockFill *fills; unsigned fill_count;
  const SmRockBackCap *back_caps; unsigned back_cap_count;
  const SmRockLayoutId *layouts; unsigned layout_count;
  const SmRoomRoles *rooms; unsigned room_count;
  const SmTilesetMatte *mattes; unsigned matte_count;
  const SmTunnelDoor *tunnels; unsigned tunnel_count;
} SmRoomArt;

/* The original game's recipes, and the table in use (the original's until a
 * title sets its own, before its first frame). NULL restores the original's. */
extern const SmRoomArt kSmRoomArtOriginal;
extern const SmRoomArt *g_sm_room_art;
void SmRoomArtSet(const SmRoomArt *art);

static inline uint32_t SmRoomRolesOf(unsigned room) {
  const SmRoomArt *art = g_sm_room_art;
  for (unsigned i = 0; i < art->room_count; ++i)
    if (art->rooms[i].room == room) return art->rooms[i].roles;
  return 0;
}
static inline bool SmRoomIs(unsigned room, SmRoomRole role) { return (SmRoomRolesOf(room) & role) != 0; }
static inline bool SmRoomTunnelDoor(unsigned door, unsigned direction) {
  const SmRoomArt *art = g_sm_room_art;
  for (unsigned i = 0; i < art->tunnel_count; ++i)
    if (art->tunnels[i].door == door && art->tunnels[i].direction == direction) return true;
  return false;
}
