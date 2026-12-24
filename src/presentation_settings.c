#include "presentation_settings.h"
#include "sm_activity.h"
#include "sm_content.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Game settings, ids and application hooks; the engine builds the Mods UI. */
static SmVideoSettings *video;
static const char *path;
static char error[128];
static SnesSettingChoice door_choices[SM_DOOR_PRESENT_COUNT];
static const SnesSettingChoice on_off[] = {{"On", "On"}, {"Off", "Off"}};
static const SnesSettingOption fps_options[] = {
  {"fps", "Presentation FPS", "Auto follows display refresh, up to 360 FPS.", "Auto", kSnesPresentationRates, 8},
};
static SnesSettingOption room_options[] = {
  {"neighbor-logic", "Neighboring room logic", "Run enemies and gameplay actors in neighboring rooms. Off keeps animated scenery and doors. Applies when a room loads.", "On", on_off, 2},
  {"door-fade", "Doorway fade", "Choose the visual effect for seamless doorway crossings.", NULL, door_choices, SM_DOOR_PRESENT_COUNT},
};
enum { FEATURE_FPS, FEATURE_ROOMS, FEATURE_DIAGNOSTICS, FEATURE_COUNT };
static const SnesSettingFeature features[FEATURE_COUNT] = {
  {"sm-presentation-fps", "presentation-fps", "Higher FPS", "2",
   "Smooth object and camera motion at your display rate while keeping game timing unchanged.", fps_options, 1, "Presentation"},
  {"sm-continuous-rooms", "continuous-rooms", "Continuous Rooms (Experimental)", "1",
   "Connect adjoining rooms with continuous travel, scenery and optional neighboring gameplay. Off keeps the original door transitions. Works with or without Widescreen; scripted encounters and effects remain experimental.", room_options, 2, "Gameplay"},
  {"sm-diagnostics", "replay-recording", "Gameplay Diagnostics", "1",
   "Record gameplay inputs and replay checkpoints locally so you can reproduce a gameplay issue.", NULL, 0, "Diagnostics"},
};
/* What this title offers of them (sm_content.h): the engine's index into
 * `offered` and the feature it names. */
static SnesSettingFeature offered[FEATURE_COUNT];
static int offered_index[FEATURE_COUNT];
static int offer_features(void) {
  const SmContentFeatures *offers = &g_sm_content.offers;
  const bool has[FEATURE_COUNT] = {offers->high_fps, offers->connected_rooms, offers->diagnostics};
  int count = 0;
  for (int i = 0; i < FEATURE_COUNT; ++i)
    if (has[i]) { offered[count] = features[i]; offered_index[count++] = i; }
  return count;
}
void SmPresentationLimit(SmVideoSettings *s) {
  const SmContentFeatures *offers = &g_sm_content.offers;
  if (!offers->widescreen) s->enhanced = false;
  if (!offers->high_fps) s->fps_enabled = false;
  if (!offers->connected_rooms) s->connected_rooms = s->neighboring_logic = false;
  if (!offers->connected_rooms || !offers->seamless_doors) s->seamless = false;
  if (!offers->diagnostics) {   /* recording runs as it does without a switch */
    SmVideoSettings defaults;
    SmVideoDefaults(&defaults);
    s->replay_recording = defaults.replay_recording;
  }
}

static int fail_geometry(void) {
  snprintf(error, sizeof(error), "The initial host view stays fixed during this netplay match.");
  return 0;
}
static int enabled(void *ctx, int index) {
  (void)ctx; index = offered_index[index];
  return index == FEATURE_FPS ? video->fps_enabled : index == FEATURE_ROOMS ? video->connected_rooms : video->replay_recording;
}
static int enable(void *ctx, int index, int on) {
  (void)ctx; index = offered_index[index];
  if (index == FEATURE_FPS) video->fps_enabled = on != 0;
  else if (index == FEATURE_ROOMS) {
    if (!SmActivityGeometryMutable()) return fail_geometry();
    video->connected_rooms = on != 0;
    video->seamless = g_sm_content.offers.seamless_doors;
  } else video->replay_recording = on != 0;
  return 1;
}
static int read_option(void *ctx, int index, const char *key, char *out, size_t size) {
  (void)ctx; index = offered_index[index];
  if (index == FEATURE_FPS && video->fps) return snprintf(out, size, "%u", video->fps) < (int)size;
  const char *value = index == FEATURE_FPS ? "Auto" : !strcmp(key, "neighbor-logic")
      ? (video->neighboring_logic ? "On" : "Off") : !strcmp(key, "door-fade")
      ? SmDoorPresentationKey(video->door_presentation) : NULL;
  if (!value) return 0;
  return snprintf(out, size, "%s", value) < (int)size;
}
static int write_option(void *ctx, int index, const char *key, const char *value) {
  (void)ctx; index = offered_index[index];
  if (index == FEATURE_FPS) { video->fps = !strcmp(value, "Auto") ? 0 : (unsigned)atoi(value); return 1; }
  if (!strcmp(key, "door-fade")) return SmParseDoorPresentation(value, &video->door_presentation);
  if (!SmActivityGeometryMutable()) return fail_geometry();
  if (!strcmp(key, "neighbor-logic")) video->neighboring_logic = !strcmp(value, "On");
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
    .features = offered, .author = "SuperMetroidRecomp contributors",
    .source_name = "SuperMetroidRecomp built-in mods", .source_url = "https://github.com/mstan/SuperMetroidRecomp",
    .enabled = enabled, .enable = enable, .read = read_option, .write = write_option, .save = save, .error = last_error,
  };
  const SmDoorPresentation order[] = {SM_DOOR_PRESENT_LIGHTING, SM_DOOR_PRESENT_SHADOW, SM_DOOR_PRESENT_REFERENCE};
  for (int i = 0; i < SM_DOOR_PRESENT_COUNT; ++i)
    door_choices[i] = (SnesSettingChoice){SmDoorPresentationKey(order[i]), SmDoorPresentationLabel(order[i])};
  room_options[1].default_value = SmDoorPresentationKey(SM_DOOR_PRESENT_DEFAULT);
  video = settings; path = config_path; error[0] = 0;
  mod.feature_count = offer_features();
  if (!mod.feature_count) return NULL;
  return SnesSettingsModProvider(&mod);
}
