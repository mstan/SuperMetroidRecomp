#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sm_rooms.h"
/* Cartridge direct-page collision workspace, decoded without unsigned
 * coordinate wrapping at a room boundary. Coordinates are tile cells. */
void SmRoomCollisionSample(const uint8_t ram[0x20000],bool horizontal,unsigned original_index,int *x,int *y);
int SmRoomCollisionBody(const uint8_t ram[0x20000],bool horizontal,unsigned original_index,SmRoomsSlope *slope);
/* A slope or half block of the neighbour, answered by the cartridge's own
 * type 1 reaction. That reaction reads one byte at $7F:6402+$0DC4 and takes
 * the block's column from $0DC4, so both are pointed at a scratch byte with
 * the neighbour's value. The byte is put back before the next reaction and at
 * the frame boundary. False: no such cell, treat the block as solid. */
bool SmRoomCollisionLendSlope(uint8_t ram[0x20000],const SmRoomsSlope *slope);
void SmRoomCollisionEndSlope(uint8_t ram[0x20000]);
int SmRoomCollisionInside(const uint8_t ram[0x20000]);
/* Around host work at a frame boundary: the game can be suspended (a lag
 * frame) inside the one routine that borrows a terrain cell. Suspend returns
 * the cell so the work sees the room as it is; resume lends it again unless
 * the room was replaced meanwhile. */
void SmRoomCollisionSuspend(void);
void SmRoomCollisionResume(void);
