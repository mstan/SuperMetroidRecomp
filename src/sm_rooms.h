#pragma once
#include "sm_room_scene.h"
#include "sm_eproj_view.h"
#include "sm_enemy_view.h"
#include <stdbool.h>
void SmRoomsSetRom(const uint8_t *rom, size_t bytes);
void SmRoomsReset(void);
typedef bool (*SmRoomDoorEvent)(unsigned x, unsigned y, unsigned orientation, bool closing);
void SmRoomsSetDoorEvent(SmRoomDoorEvent event);
typedef int (*SmRoomEnemyReaction)(uint8_t source[0x20000],int offset_x,int offset_y,
    int block_x,int block_y,bool horizontal);
void SmRoomsSetEnemyReaction(SmRoomEnemyReaction reaction);
/* -1 keeps the native reaction; 0/1 is the answer (solid when a neighbour's
 * own routines failed). */
int SmRoomsEnemyBlock(uint8_t active[0x20000],uint8_t source[0x20000],int origin_x,int origin_y,
    bool horizontal,uint16_t *index);
/* A neighbour that cannot be built or whose routines fail is left out of the
 * scene until the player enters another room; the game itself never waits for
 * it. False when a new problem was met this frame (reported once each). */
bool SmRoomsFrame(uint8_t active[0x20000], bool enabled, unsigned extra,
                    bool requested_logic, bool requested_seamless);
void SmRoomsNativeFrame(const uint8_t active[0x20000],const uint16_t vram[0x8000],bool enabled);
const SmRoomScene *SmRoomsScene(void);
bool SmRoomsDoor(uint16_t definition, SmRoomPlacement *destination);
/* Immediate handoff requires a verified reciprocal screen-edge link. A
 * cached destination alone may still require the cartridge's transition. */
bool SmRoomsPlanarDoor(uint16_t definition, SmRoomPlacement *destination);
/* Why SmRoomsPlanarDoor refuses this door of the active room. */
const char *SmRoomsNativeReason(uint16_t definition);
/* Blocks beyond the plane of this planar door would stop the body, so the
 * cartridge's own transition has to take it. */
bool SmRoomsDoorwayBlocked(const uint8_t active[0x20000], uint16_t definition);
unsigned SmRoomsDoorPhase(uint16_t definition);
/* Native collision keeps its own slope/solid responses. These queries only
 * replace samples belonging to an adjoining room at a planar doorway. */
int SmRoomsCollisionBlock(const uint8_t active[0x20000], int block_x, int block_y);
/* The same, telling a sloped or half block (type 1) from a full one: its own
 * byte and its column in the active room's cells, extension blocks followed.
 * SmRoomsCollisionBlock answers 16 (solid) for it. */
enum { SM_COLLISION_SLOPE=1 };
typedef struct SmRoomsSlope { int column; uint8_t bts; } SmRoomsSlope;
int SmRoomsCollisionCell(const uint8_t active[0x20000], int block_x, int block_y, SmRoomsSlope *slope);
void SmRoomsSetInstantDoorCollision(bool enabled);
bool SmRoomsEntryFrameAir(const uint8_t active[0x20000], unsigned slot);
bool SmRoomsShotsActive(const uint8_t active[0x20000]);
bool SmRoomsShotDoorAir(const uint8_t ram[0x20000],int origin_x,int origin_y,unsigned block);
/* -1 retains the active native response (with a corrected byte index).
 * 0/1 is an adjoining-room native reaction (solid when it failed). */
int SmRoomsShotBlock(uint8_t active[0x20000],bool horizontal,uint16_t *index);
bool SmRoomsEprojTile(const uint8_t active[0x20000],const uint8_t source[0x20000],
    int origin_x,int origin_y,int block_x,int block_y,SmEprojTile *tile);
void SmRoomsEntityBorn(const uint8_t active[0x20000],const uint8_t source[0x20000],
    int origin_x,int origin_y,unsigned slot,unsigned phase);
enum { SM_ROOM_SIMULATES=1,SM_ROOM_INTERACTS=2 };
unsigned SmRoomsActiveRules(uint8_t active[0x20000],unsigned slot);
bool SmRoomsFilterActiveQueues(uint8_t active[0x20000]);
/* Only after the native Root scanner found no enemy ($12 == 0). */
bool SmRoomsGrapple(uint8_t active[0x20000],uint16_t *response,uint16_t *definition,uint8_t *flags);
/* -1 keeps the native Root reaction; 0 is an answer (solid when the
 * neighbour's own routine failed). */
int SmRoomsGrappleBlock(uint8_t active[0x20000],SmGrappleResult *result);
/* The terrain cell lent to the enemy projectile reaction in progress; part of
 * the saved state while it is out. */
SmEprojLoan *SmRoomsEprojLoan(void);
/* Captures/finishes one native upward transit; its phase is snapshot-owned. */
bool SmRoomsUpwardDoorCarry(const uint8_t active[0x20000]);
bool SmRoomsCrossing(const uint8_t active[0x20000], uint16_t *definition, SmRoomPlacement *destination);
bool SmRoomsHandoff(const uint8_t previous[0x20000], const uint16_t previous_vram[0x8000],
    uint8_t active[0x20000],uint16_t vram[0x8000],const SmRoomPlacement *destination,unsigned direction,
    bool defer_closure,bool *redraw);
/* Why the last SmRoomsHandoff that returned false did so. */
const char *SmRoomsHandoffProblem(void);
size_t SmRoomsStateBound(void);
size_t SmRoomsSave(void *out, size_t capacity);
bool SmRoomsValidate(const void *in, size_t size);
bool SmRoomsLoad(const void *in, size_t size);
