#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sm_room_scene.h"
#include "mods/sm_world.h"

/* Immutable ROM-derived scenery. Coordinates are relative to the active
 * room; none of these operations execute guest code or modify guest RAM. */
void SmRoomPreviewSetRom(const uint8_t *rom, size_t size);
void SmRoomPreviewPrepare(const uint8_t ram[0x20000], int left, int top,
                           int right, int bottom);
bool SmRoomPreviewPixel(int x, int y, uint16_t *color);
bool SmRoomPreviewPixelAt(int x, int y, int camera_x, int camera_y, uint16_t *color);
/* A scenery-only doorway sample. Mirror the active cap's actual animation
 * into its paired arrival face; no resident simulation or guest writes. */
bool SmRoomPreviewDoorPixelAt(unsigned index,int x,int y,int camera_x,int camera_y,
    const uint16_t cap[4],const uint8_t ram[0x20000],uint16_t *color,unsigned *priority);
/* Water shared by the two Crateria doorway scenes: original FX header,
 * palette and tide, with the active water animation's tile data. */
bool SmRoomPreviewWaterPixelAt(unsigned index,int x,int y,const uint8_t ram[0x20000],
    const uint16_t vram[0x8000],uint16_t *color);
unsigned SmRoomPreviewCount(void);
bool SmRoomPreviewPlacement(unsigned index, SmRoomPlacement *placement);
const SmWorldRoom *SmRoomPreviewRoom(uint16_t header);
const SmWorldDoor *SmRoomPreviewDoors(uint16_t room, unsigned *count);
void SmRoomPreviewArrivalHatch(const SmWorldDoor *door, unsigned *x, unsigned *y);
void SmRoomArrivalCap(unsigned definition, unsigned *x, unsigned *y);
const uint8_t *SmRoomPreviewVram(unsigned index);
bool SmRoomSceneSample(const SmRoomImage *room, int x, int y,
    int camera_x, int camera_y, uint16_t layers[3], const uint16_t *shared_vram);
