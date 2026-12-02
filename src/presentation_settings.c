#include "presentation_settings.h"
#include "sm_activity.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Game settings, ids and application hooks; the engine builds the Mods UI. */
static SmVideoSettings *video;
static const char *path;
static char error[128];
static SnesSettingChoice door_choices[SM_DOOR_PRESENT_COUNT];
static const SnesSettingChoice on_off[] = {{"On", "On"}, {"Off", "Off"}};
static const SnesSettingChoice transitions[] = {{"Continuous", "Continuous"}, {"Native", "Native"}};
static const SnesSettingOption fps_options[] = {
  {"fps", "Presentation FPS", "Auto follows display refresh, up to 360 FPS.", "Auto", kSnesPresentationRates, 8},
};
static SnesSettingOption room_options[] = {
  {"neighbor-logic", "Neighboring room logic", "Run enemies and gameplay actors in neighboring rooms. Off keeps animated scenery and doors. Applies when a room loads.", "On", on_off, 2},
  {"transitions", "Room transitions", "Continuous keeps the world and camera connected across doors. Native uses the original transition animation.", "Continuous", transitions, 2},
  {"door-fade", "Doorway fade", "Choose the visual effect for seamless doorway crossings.", NULL, door_choices, SM_DOOR_PRESENT_COUNT},
};
static const SnesSettingFeature features[] = {
  {"sm-presentation-fps", "presentation-fps", "Higher FPS", "2",
   "Smooth object and camera motion at your display rate while keeping game timing unchanged.", fps_options, 1, "Presentation"},
  {"sm-continuous-rooms", "continuous-rooms", "Continuous Rooms (Experimental)", "1",
   "Experimental: show adjoining rooms, scenery and optional gameplay across doors. Some scripted encounters and effects may have issues. Works at any aspect ratio.", room_options, 3, "Gameplay"},
  {"sm-diagnostics", "replay-recording", "Gameplay Diagnostics", "1",
   "Record gameplay inputs and replay checkpoints locally so you can reproduce a gameplay issue.", NULL, 0, "Diagnostics"},
};
static int fail_geometry(void) {
  snprintf(error, sizeof(error), "The initial host view stays fixed during this netplay match.");
  return 0;
}
static int enabled(void *ctx, int index) {
  (void)ctx;
  return index == 0 ? video->fps_enabled : index == 1 ? video->connected_rooms : video->replay_recording;
}
static int enable(void *ctx, int index, int on) {
  (void)ctx;
  if (index == 0) video->fps_enabled = on != 0;
  else if (index == 1) {
    if (!SmActivityGeometryMutable()) return fail_geometry();
    video->connected_rooms = on != 0;
  } else video->replay_recording = on != 0;
  return 1;
}
static int read_option(void *ctx, int index, const char *key, char *out, size_t size) {
  (void)ctx;
  if (index == 0 && video->fps) return snprintf(out, size, "%u", video->fps) < (int)size;
  const char *value = index == 0 ? "Auto" : !strcmp(key, "neighbor-logic")
      ? (video->neighboring_logic ? "On" : "Off") : !strcmp(key, "transitions")
      ? (video->seamless ? "Continuous" : "Native") : SmDoorPresentationKey(video->door_presentation);
  return snprintf(out, size, "%s", value) < (int)size;
}
static int write_option(void *ctx, int index, const char *key, const char *value) {
  (void)ctx;
  if (index == 0) { video->fps = !strcmp(value, "Auto") ? 0 : (unsigned)atoi(value); return 1; }
  if (!strcmp(key, "door-fade")) return SmParseDoorPresentation(value, &video->door_presentation);
  if (!SmActivityGeometryMutable()) return fail_geometry();
  if (!strcmp(key, "neighbor-logic")) video->neighboring_logic = !strcmp(value, "On");
  else if (!strcmp(key, "transitions")) video->seamless = !strcmp(value, "Continuous");
  else return 0;
  return 1;
}
static int save(void *ctx) {
  (void)ctx; error[0] = 0;
  if (SmVideoSave(video, path)) return 1;
  snprintf(error, sizeof(error), "Unable to save sm-video.ini"); return 0;
}
static const char *last_error(void *ctx) { (void)ctx; return error; }
static void widescreen_get(void *ctx, SnesWidescreenSettings *out) {
  (void)ctx;
  out->enabled = video->enhanced && video->aspect != SM_ASPECT_STOCK;
  out->aspect = video->aspect == SM_ASPECT_FIT || video->aspect == SM_ASPECT_STOCK
      ? SNES_WIDESCREEN_FIT : (int)video->aspect;
  out->hud_anchored = video->hud_anchored;
}
static int widescreen_apply(void *ctx, const SnesWidescreenSettings *settings) {
  (void)ctx;
  SmAspect aspect = settings->aspect == SNES_WIDESCREEN_FIT ? SM_ASPECT_FIT : (SmAspect)settings->aspect;
  if ((video->enhanced != (settings->enabled != 0) || video->aspect != aspect) &&
      !SmActivityGeometryMutable()) return fail_geometry();
  video->enhanced = settings->enabled != 0; video->aspect = aspect;
  video->hud_anchored = settings->hud_anchored != 0;
  return 1;
}
const SnesWidescreenMod *SmWidescreenDeclaration(void) {
  static const SnesWidescreenMod mod = {
    .package_id = "sm-widescreen", .feature_id = "widescreen", .hud_option = 1,
    .get = widescreen_get, .apply = widescreen_apply, .save = save, .last_error = last_error,
  };
  return &mod;
}
const struct RecompLauncherCModProvider *SmPresentationSettings(SmVideoSettings *settings, const char *config_path) {
  static SnesSettingsMod mod = {
    .features = features, .feature_count = 3, .author = "SuperMetroidRecomp contributors",
    .source_name = "SuperMetroidRecomp built-in mods", .source_url = "https://github.com/mstan/SuperMetroidRecomp",
    .enabled = enabled, .enable = enable, .read = read_option, .write = write_option, .save = save, .error = last_error,
  };
  const SmDoorPresentation order[] = {SM_DOOR_PRESENT_LIGHTING, SM_DOOR_PRESENT_SHADOW, SM_DOOR_PRESENT_REFERENCE};
  for (int i = 0; i < SM_DOOR_PRESENT_COUNT; ++i)
    door_choices[i] = (SnesSettingChoice){SmDoorPresentationKey(order[i]), SmDoorPresentationLabel(order[i])};
  room_options[2].default_value = SmDoorPresentationKey(SM_DOOR_PRESENT_DEFAULT);
  video = settings; path = config_path; error[0] = 0;
  return SnesSettingsModProvider(&mod);
}
