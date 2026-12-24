#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { SM_HEIGHT = 224, SM_STOCK_WIDTH = 256, SM_MAX_WIDTH = 684 };
#define SM_SIMULATION_HZ 60.098811862

typedef enum SmAspect {
  SM_ASPECT_STOCK,
  SM_ASPECT_16_9,
  SM_ASPECT_21_9,
  SM_ASPECT_32_9,
  SM_ASPECT_FIT,
  SM_ASPECT_COUNT
} SmAspect;

typedef enum SmDoorPresentation {
  SM_DOOR_PRESENT_REFERENCE,
  SM_DOOR_PRESENT_SHADOW,
  SM_DOOR_PRESENT_LIGHTING,
  SM_DOOR_PRESENT_COUNT,
  SM_DOOR_PRESENT_DEFAULT = SM_DOOR_PRESENT_LIGHTING
} SmDoorPresentation;

typedef struct SmVideoSettings {
  bool enhanced;
  SmAspect aspect;
  unsigned fps; /* 0 = display refresh (Auto). */
  bool fps_enabled;
  bool hud_anchored; /* Anchor energy left and minimap right. */
  bool neighboring_logic;
  bool seamless;
  SmDoorPresentation door_presentation;
  bool connected_rooms;
  bool replay_recording;
} SmVideoSettings;

extern SmVideoSettings g_sm_video;

/* Room simulation/traversal is independent of presentation width. The
 * setting asks for connected rooms; they run only while their feature unit
 * holds on the loaded image (sm_host_units.h). The setting itself is never
 * changed by that decision. */
bool SmConnectedRoomsEnabled(void);
/* Seamless doors: connected rooms plus the seamless setting and unit. */
bool SmSeamlessEnabled(void);
/* The video settings as presented this frame: the player's settings with the
 * custom renderer's own features (widescreen width, presentation fps) cleared
 * while the custom renderer unit is off -- e.g. on an image whose code
 * differs where the renderer hooks in. The ONE accessor for everything that sizes or
 * captures the picture (viewport, frame width, line capture, interpolation,
 * netplay view profile); g_sm_video stays the player's saved choice. */
SmVideoSettings SmVideoPresented(void);

/* Where g_sm_video lives beside the executable. The launcher's Mods page and
 * the pause menu's Options tab both write it. */
#define SM_VIDEO_CONFIG_FILE "sm-video.ini"

typedef struct SmViewport {
  int width, extra;
  double aspect;
  bool enhanced;
} SmViewport;

typedef struct SmRect { int x, y, w, h; } SmRect;

/* The viewport the host presents this frame (sm_host_units.c): from
 * SmVideoPresented(), then the netplay activity and replay views, and never
 * wider than stock while the custom renderer unit is off -- with the
 * renderer off the host is handed the PPU's 256-pixel field, and a wider
 * frame width would be read at the wrong stride. */
SmViewport SmPresentedViewport(int drawable_w, int drawable_h);

void SmVideoDefaults(SmVideoSettings *settings);
const char *SmAspectName(SmAspect aspect);
bool SmParseAspect(const char *text, SmAspect *aspect);
const char *SmDoorPresentationKey(SmDoorPresentation style);
const char *SmDoorPresentationLabel(SmDoorPresentation style);
bool SmParseDoorPresentation(const char *text, SmDoorPresentation *style);
bool SmValidFps(unsigned fps);
double SmPresentationHz(unsigned fps, double refresh);
SmViewport SmCalculateViewport(const SmVideoSettings *settings,
                                     int drawable_width, int drawable_height);
SmRect SmDestination(SmViewport viewport, int width, int height);
int SmHudAnchorX(SmViewport viewport, int x, int anchor);
bool SmVideoLoad(SmVideoSettings *settings, const char *path);
bool SmVideoSave(const SmVideoSettings *settings, const char *path);

/* The presentation clock itself is the framework's (snesrecomp
 * runner/src/desktop/host_clock.h); it used to be SmClock here. These two
 * validate the fps Mod option against the rates that clock supports. */
