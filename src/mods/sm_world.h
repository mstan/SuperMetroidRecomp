/* Read-only semantic map of the supported stock cartridge. No generated ROM
 * bytes are embedded in the program and no guest memory is changed. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { SM_WORLD_AREAS = 6, SM_WORLD_ROOMS = 512, SM_WORLD_DOORS = 2048,
       SM_WORLD_MARKERS = 4096, SM_WORLD_STATES = 2048 };
typedef uint8_t (*SmWorldRead)(void *context, uint32_t address);

/* Where the content keeps its rooms and doors. The original's is built in; a
 * title that plays other content in the same formats supplies its own
 * (sm_content.h `world`). */
typedef struct SmWorldProfile {
  uint32_t image_size;             /* the whole loaded image, bytes */
  uint16_t room_first, room_end;   /* room headers and states, bank $8F: [first,end) */
  uint16_t door_first, door_end;   /* door headers, bank $83: [first,end) */
  /* Rooms known to be unusable (a broken level nobody can enter, say): left
   * out without a word. A room the parser finds unusable by itself is left
   * out too, and named in SmWorld.error. */
  const uint16_t *skip; unsigned skip_count;
} SmWorldProfile;
extern const SmWorldProfile kSmWorldOriginal;
/* Process-wide, set before anything is parsed; NULL is the original's. */
void SmWorldSetProfile(const SmWorldProfile *profile);
const SmWorldProfile *SmWorldProfileNow(void);
/* Can `pointer` be a door header of this content (bank $83)? */
bool SmWorldDoorHeader(unsigned pointer);

/* The fixed addresses this parser reads, for feature-unit declarations
 * (sm_mod_support.h, snesrecomp mod_group.h): the profile's room and door
 * headers, the BTS->PLM tables ($94:9139, per-area $94:92E9) and the escape
 * door call at $A9:B333. A loaded image that edits any of it is outside what
 * the parser describes. */
typedef struct SmWorldRange { uint32_t pc24, length; } SmWorldRange;
enum { SM_WORLD_LAYOUT_RANGES = 5 };
void SmWorldLayoutRanges(SmWorldRange out[SM_WORLD_LAYOUT_RANGES]);
/* The room elements every tileset shares: compressed block definitions
 * (0..255) and tiles, read from the operands of the game's own loaders. False
 * when those are not the instructions expected there. For unit declarations,
 * SM_WORLD_COMMON_TILES lists the operand sites as {address, length}. */
bool SmWorldCommonTiles(SmWorldRead read, void *context, uint32_t *blocks, uint32_t *tiles);
#define SM_WORLD_COMMON_TILES {0x82E795, 10}, {0x82E83B, 10}, {0x82EAEB, 10}
/* Original routines that define those formats: LoadDoorHeader, LoadRoomHeader,
 * LoadStateHeader, SpawnHardcodedPlm. */
#define SM_WORLD_LAYOUT_ROUTINES 0x82DE12, 0x82DE6F, 0x82DEF2, 0x8483D7
typedef enum SmWorldMarkerKind {
  SM_MAP_ITEM, SM_MAP_SAVE, SM_MAP_MAP, SM_MAP_ENERGY, SM_MAP_AMMO,
  SM_MAP_CAP, SM_MAP_GATE, SM_MAP_DROP
} SmWorldMarkerKind;
typedef enum SmWorldCap {
  SM_CAP_BLUE, SM_CAP_MISSILE, SM_CAP_SUPER, SM_CAP_POWER_BOMB, SM_CAP_GREY, SM_CAP_EYE
} SmWorldCap;
typedef struct SmWorldRoom {
  uint16_t header, default_state, first_door, door_count;
  uint8_t area, x, y, width, height; /* map y includes the stock +1 row */
} SmWorldRoom;
typedef struct SmWorldDoor {
  uint16_t definition, source, destination, index;
  int16_t block_x, block_y; /* physical/scripted source blocks; -1 for header-only records */
  uint8_t direction, flags, arrival_x, arrival_y, arrival_screen_x, arrival_screen_y;
  bool reciprocal;
} SmWorldDoor;
typedef struct SmWorldMarker {
  uint16_t room, state, plm, argument;
  uint8_t x, y, kind, detail, direction; /* room block coordinates */
} SmWorldMarker;
typedef struct SmWorld {
  SmWorldRoom rooms[SM_WORLD_ROOMS];
  SmWorldDoor doors[SM_WORLD_DOORS];
  SmWorldMarker markers[SM_WORLD_MARKERS];
  uint16_t states[SM_WORLD_STATES], state_rooms[SM_WORLD_STATES];
  uint16_t room_count, door_count, marker_count, state_count;
  uint16_t tiles[SM_WORLD_AREAS][2048];
  uint8_t station_map[SM_WORLD_AREAS][256];
  uint16_t room_at[SM_WORLD_AREAS][2048]; /* index + 1, zero if unmapped */
  uint16_t dropped;   /* unusable rooms left out, besides the profile's own */
  bool full;          /* loading failed because one of these tables is full */
  char error[256];    /* why loading failed; else the first rooms left out */
} SmWorld;

/* False when there is no world to speak of (`error`). One unusable room does
 * not matter to the others: it is left out, with its doors. A door that leads
 * there stays, and finds no room. */
bool SmWorldLoad(SmWorld *world, SmWorldRead read, void *context);
/* Bounded cartridge decoder shared by the map and room preview renderer. */
size_t SmWorldUnpack(SmWorldRead read, void *context, uint32_t source,
                     uint8_t *destination, size_t capacity);
const SmWorldRoom *SmWorldFindRoom(const SmWorld *world, uint16_t header);
/* Connected scenery/cap mirroring uses the unique physical return hatch in
 * the native arrival screen when an authored cap names another screen.
 * Preserve its within-screen cap offset. Never edits cartridge metadata or
 * selects a different native transition. False leaves authored coordinates. */
bool SmWorldDoorHatch(const SmWorld *world, const SmWorldDoor *door,
                       unsigned *x, unsigned *y);
uint16_t SmWorldRoomState(const SmWorldRoom *room, SmWorldRead read,
                          void *context, const uint8_t *wram);
uint16_t SmWorldRoomStateForDoor(const SmWorldRoom *room, SmWorldRead read,
    void *context, const uint8_t *wram, uint16_t incoming_door);
bool SmWorldExplored(const uint8_t *wram, unsigned area, int x, int y);
bool SmWorldKnown(const SmWorld *world, const uint8_t *wram,
                  unsigned area, int x, int y, bool reveal, bool secrets);
bool SmWorldItemCollected(const uint8_t *wram, const SmWorldMarker *marker);
uint16_t SmWorldTile(const SmWorld *world, unsigned area, int x, int y);
const SmWorldRoom *SmWorldCellRoom(const SmWorld *world, unsigned area, int x, int y);
/* Geometric room atlas from actual exits/arrivals. Returns the number of
 * inconsistent directed constraints (warps/non-aligned passages); views may
 * draw connectors for those rather than claiming a planar embedding. */
unsigned SmWorldLayout(const SmWorld *world, int16_t xy[SM_WORLD_ROOMS][2]);
