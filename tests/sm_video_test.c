#include "presentation_settings.h"
#include "sm_content.h"
#include "host_clock.h"
#include "mod_provider_compose.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const RecompLauncherCModProvider *PresentationProvider(SmVideoSettings *settings, const char *path) {
  const RecompLauncherCModProvider *game = SmPresentationSettings(settings, path);
  return snes_mod_provider_compose(SnesWidescreenModProvider(SmWidescreenDeclaration()), game);
}

static void geometry(void) {
  SmVideoSettings s;
  SmVideoDefaults(&s);
  assert(s.enhanced && !s.fps_enabled && s.hud_anchored && s.aspect == SM_ASPECT_FIT);
  assert(s.neighboring_logic && s.seamless && !s.connected_rooms);
  assert(SmCalculateViewport(&s, 5120, 1440).width == 682);
  s.enhanced = false;
  assert(SmCalculateViewport(&s, 5120, 1440).width == 256);
  s.enhanced = true;
  const int widths[] = {256,342,448,682};
  for (int i = 0; i < 4; ++i) {
    s.aspect = (SmAspect)i;
    SmViewport v = SmCalculateViewport(&s, 800, 600);
    assert(v.width == widths[i] && v.width == 256 + 2*v.extra);
    assert(SmHudAnchorX(v, 16, -1) == 16);
    assert(SmHudAnchorX(v, 240, 1) == v.width - 16);
    assert(SmHudAnchorX(v, 128, 0) == v.width / 2);
  }
  s.aspect = SM_ASPECT_FIT;
  assert(SmCalculateViewport(&s, 1920,1080).width == 342);
  assert(SmCalculateViewport(&s, 3440,1440).width == 458);
  assert(SmCalculateViewport(&s, 5120,1440).width == 682);
  assert(SmCalculateViewport(&s, INT_MAX,1).width == 682);
  assert(SmCalculateViewport(&s, 1,INT_MAX).width == 256);
  /* No drawable yet: the 16:9 view the simulation starts with. */
  assert(SmCalculateViewport(&s, 0,0).width == 342);
  s.aspect = SM_ASPECT_16_9;
  SmRect r = SmDestination(SmCalculateViewport(&s, 800,600),800,600);
  assert(r.x == 0 && r.y == 75 && r.w == 800 && r.h == 450);
}

static void clock_invariance(void) {
  /* The framework clock, parameterized by this title's simulation rate. The
   * cases are the ones SmClock carried before it moved up. */
  const unsigned rates[] = {60,90,120,144,165,240,360};
  for (unsigned r=0;r<sizeof(rates)/sizeof(rates[0]);++r) {
    SnesHostClock clock;
    snes_host_clock_reset(&clock,0,SM_SIMULATION_HZ,rates[r]);
    for (int ms=0;ms<=10000;++ms) {
      double now=ms/1000.0;
      while (snes_host_clock_simulation_due(&clock,now)) snes_host_clock_simulation_done(&clock,now,false,1);
      if (snes_host_clock_presentation_due(&clock,now)) snes_host_clock_presentation_done(&clock,now);
      double alpha=snes_host_clock_alpha(&clock,now);
      assert(alpha >= 0 && alpha <= 1);
    }
    assert(clock.simulation_frames == 601);
    assert(clock.presentations >= rates[r]*10-1 && clock.presentations <= rates[r]*10+1);
  }
  SnesHostClock stalled;
  snes_host_clock_reset(&stalled,0,SM_SIMULATION_HZ,144);
  snes_host_clock_presentation_done(&stalled,5);
  assert(stalled.simulation_frames == 0 && snes_host_clock_simulation_due(&stalled,5));
  while(snes_host_clock_simulation_due(&stalled,5)) snes_host_clock_simulation_done(&stalled,5,false,1);
  assert(stalled.simulation_frames == 1); /* Realtime play must discard stalled wall-time debt. */
  SnesHostClock loading;
  snes_host_clock_reset(&loading,0,SM_SIMULATION_HZ,144);
  while(snes_host_clock_simulation_due(&loading,5)) snes_host_clock_simulation_done(&loading,5,true,1);
  assert(loading.simulation_frames == 301); /* Door loading deliberately repays its audio debt. */
  /* A loader that executed 18 hardware periods already generated their
   * audio. Waiting those periods must not trigger 17 extra game iterations. */
  SnesHostClock extended;
  snes_host_clock_reset(&extended,0,SM_SIMULATION_HZ,165);
  snes_host_clock_simulation_done(&extended,0.23,true,18);
  assert(fabs(extended.next_simulation - 18 / SM_SIMULATION_HZ) < 1e-9);
  assert(!snes_host_clock_simulation_due(&extended,0.29));
  snes_host_clock_simulation_done(&extended,18 / SM_SIMULATION_HZ,false,1);
  assert(fabs(extended.next_simulation - 19 / SM_SIMULATION_HZ) < 1e-9);
  assert(SmPresentationHz(0,165) == 165);
  assert(SmPresentationHz(0,1000) == 360);
  assert(SmPresentationHz(0,NAN) == 60);
}

static void mods_and_persistence(const char *path) {
  SmVideoSettings s, loaded;
  SmVideoDefaults(&s);
  const RecompLauncherCModProvider *p=PresentationProvider(&s,path);
  assert(p->feature_count(p->ctx) == 4);
  assert(p->package_count(p->ctx) == 4);
  RecompLauncherCModFeature initial;
  assert(p->feature_get(p->ctx,0,&initial) && initial.enabled);
  assert(p->feature_enable(p->ctx,"sm-widescreen","widescreen",0));
  assert(!strcmp(p->archive_extension, ".snesmod"));
  for (int index = 0; index < 4; ++index) {
    RecompLauncherCModPackage package;
    RecompLauncherCModFeature feature;
    assert(p->package_get(p->ctx, index, &package));
    assert(p->feature_get(p->ctx, index, &feature));
    assert(!strcmp(package.id, feature.package_id));
    assert(feature.author[0] && feature.source_name[0]);
    assert(!strcmp(feature.source_url, index ? "https://github.com/mstan/SuperMetroidRecomp" : "https://github.com/RetroPortingToolKit/snesrecomp"));
    assert(!strcmp(package.source_url, feature.source_url));
    assert(package.enabled == (index == 3) && feature.enabled == (index == 3));
    assert(feature.option_count == (index == 3 ? 0 : index == 1 ? 1 : 2));
    for (int option_index = 0; option_index < feature.option_count; ++option_index) {
      RecompLauncherCModOption option;
      assert(p->feature_option_get(p->ctx, package.id, feature.id, option_index, &option));
      assert(option.type == RECOMP_MOD_OPTION_CHOICE);
      if (!strcmp(option.id, "door-fade")) {
        assert(!strcmp(option.value, "lighting") && !strcmp(option.default_value, "lighting"));
        assert(option.choice_count == SM_DOOR_PRESENT_COUNT);
      }
      bool found_default = false;
      for (int choice_index = 0; choice_index < option.choice_count; ++choice_index) {
        RecompLauncherCModChoice choice;
        assert(p->feature_choice_get(p->ctx, package.id, feature.id, option.id, choice_index, &choice));
        if (!strcmp(choice.value, option.default_value)) found_default = true;
        assert(p->feature_set_option(p->ctx, package.id, feature.id, option.id, choice.value));
        RecompLauncherCModOption selected;
        assert(p->feature_option_get(p->ctx, package.id, feature.id, option_index, &selected));
        assert(!strcmp(selected.value, choice.value));
        assert(!s.enhanced && !s.fps_enabled);
      }
      assert(found_default);
      RecompLauncherCModChoice invalid;
      assert(!p->feature_choice_get(p->ctx, package.id, feature.id, option.id, option.choice_count, &invalid));
      assert(p->feature_set_option(p->ctx, package.id, feature.id, option.id, option.default_value));
    }
    RecompLauncherCModOption invalid;
    assert(!p->feature_option_get(p->ctx, package.id, feature.id, feature.option_count, &invalid));
  }
  assert(p->feature_set_option(p->ctx,"sm-widescreen","widescreen","aspect","32:9"));
  assert(!s.enhanced); /* Editing a disabled mod must not activate it. */
  assert(!p->feature_set_option(p->ctx,"sm-widescreen","widescreen","aspect","garbage"));
  assert(!p->feature_enable(p->ctx,"wrong","widescreen",1));
  assert(p->feature_enable(p->ctx,"sm-widescreen","widescreen",1));
  assert(p->feature_set_option(p->ctx,"sm-widescreen","widescreen","hud","Center"));
  assert(p->feature_enable(p->ctx,"sm-presentation-fps","presentation-fps",1));
  assert(p->feature_set_option(p->ctx,"sm-presentation-fps","presentation-fps","fps","165"));
  assert(p->feature_set_option(p->ctx,"sm-continuous-rooms","continuous-rooms","neighbor-logic","Off"));
  /* Room travel has no separate door setting: the rooms bring it. */
  assert(!p->feature_set_option(p->ctx,"sm-continuous-rooms","continuous-rooms","transitions","Native"));
  assert(p->feature_set_option(p->ctx,"sm-continuous-rooms","continuous-rooms","door-fade","shadow"));
  assert(!p->feature_set_option(p->ctx,"sm-continuous-rooms","continuous-rooms","door-fade","invalid"));
  assert(p->feature_enable(p->ctx,"sm-continuous-rooms","continuous-rooms",0));
  /* Room gameplay can be disabled without losing the chosen wider viewport. */
  assert(s.enhanced && !s.connected_rooms && SmCalculateViewport(&s,5120,1440).width==682);
  g_sm_video=s;
  assert(!SmConnectedRoomsEnabled());
  g_sm_video.connected_rooms=true;
  assert(SmConnectedRoomsEnabled());
  g_sm_video.enhanced=false;
  assert(SmConnectedRoomsEnabled()); /* Continuous Rooms also works at4:3. */
  assert(!p->feature_set_option(p->ctx,"sm-presentation-fps","presentation-fps","fps","165junk"));
  assert(!p->feature_set_option(p->ctx,"sm-presentation-fps","presentation-fps","fps","100"));
  assert(p->commit(p->ctx,NULL));
  assert(SmVideoLoad(&loaded,path));
  assert(loaded.enhanced && loaded.fps_enabled && loaded.fps==165);
  assert(loaded.aspect==SM_ASPECT_32_9 && !loaded.hud_anchored);
  assert(!loaded.neighboring_logic && loaded.seamless && !loaded.connected_rooms);
  assert(loaded.door_presentation == SM_DOOR_PRESENT_SHADOW);
  assert(loaded.replay_recording);
  assert(p->feature_enable(p->ctx,"sm-widescreen","widescreen",0));
  assert(s.fps_enabled && s.aspect==SM_ASPECT_32_9);
  assert(p->feature_enable(p->ctx,"sm-presentation-fps","presentation-fps",0));
  assert(!s.enhanced && !s.fps_enabled);
  /* A failed commit reports an error without damaging the saved settings.
   * The valid config is a file, so it cannot also be a parent directory. */
  char bad_path[1024];
  assert(snprintf(bad_path,sizeof(bad_path),"%s/invalid-child.ini",path) < (int)sizeof(bad_path));
  p=PresentationProvider(&s,bad_path);
  assert(!p->commit(p->ctx,NULL));
  assert(p->last_error(p->ctx) && p->last_error(p->ctx)[0]);
  assert(SmVideoLoad(&loaded,path));
  assert(loaded.enhanced && loaded.fps_enabled && loaded.fps==165);
  p=PresentationProvider(&s,path);
  assert(p->feature_enable(p->ctx,"sm-diagnostics","replay-recording",0));
  assert(!s.replay_recording && !s.enhanced && !s.fps_enabled);
  assert(p->commit(p->ctx,NULL));
  assert(!p->last_error(p->ctx)[0]);
  assert(SmVideoLoad(&loaded,path));
  assert(!loaded.enhanced && !loaded.fps_enabled && !loaded.replay_recording);
  assert(remove(path)==0);
  FILE *legacy=fopen(path,"w"); assert(legacy);
  fputs("[SuperMetroidVideo]\nEnhancedRenderer=0\nAspect=21:9\n",legacy); assert(!fclose(legacy));
  assert(SmVideoLoad(&loaded,path));
  assert(!loaded.enhanced && loaded.aspect==SM_ASPECT_21_9 && loaded.neighboring_logic && loaded.seamless && !loaded.connected_rooms);
  assert(loaded.door_presentation == SM_DOOR_PRESENT_LIGHTING);
  assert(loaded.replay_recording);
  assert(!remove(path));
  /* Migrate the effective legacy choice without enabling latent 4:3 settings. */
  legacy=fopen(path,"w");assert(legacy);
  fputs("[SuperMetroidVideo]\nEnhancedRenderer=0\nConnectedRooms=1\n",legacy);assert(!fclose(legacy));
  assert(SmVideoLoad(&loaded,path) && !loaded.enhanced && !loaded.connected_rooms);
  assert(!remove(path));
  legacy=fopen(path,"w");assert(legacy);
  fputs("[SuperMetroidVideo]\nConnectedRooms=1\nEnhancedRenderer=1\n",legacy);assert(!fclose(legacy));
  assert(SmVideoLoad(&loaded,path) && loaded.enhanced && loaded.connected_rooms);
  assert(!remove(path));
  /* The independent setting takes precedence over the legacy key in any order. */
  legacy=fopen(path,"w");assert(legacy);
  fputs("[SuperMetroidVideo]\nContinuousRoomsEnabled=1\nEnhancedRenderer=0\nConnectedRooms=0\n",legacy);assert(!fclose(legacy));
  assert(SmVideoLoad(&loaded,path) && !loaded.enhanced && loaded.connected_rooms);
  assert(!remove(path));
  SmVideoDefaults(&s);p=PresentationProvider(&s,path);
  for (int wide=0;wide<2;++wide) for(int rooms=0;rooms<2;++rooms) {
    assert(p->feature_enable(p->ctx,"sm-widescreen","widescreen",wide));
    assert(p->feature_enable(p->ctx,"sm-continuous-rooms","continuous-rooms",rooms));
    assert(s.enhanced==!!wide && s.connected_rooms==!!rooms);
    assert((SmCalculateViewport(&s,1920,1080).width>256)==!!wide);
    g_sm_video=s;assert(SmConnectedRoomsEnabled()==!!rooms);
    assert(p->commit(p->ctx,NULL) && SmVideoLoad(&loaded,path));
    assert(loaded.enhanced==!!wide && loaded.connected_rooms==!!rooms);
  }
  assert(!remove(path));
}
#if defined(SM_TEST_WIDESCREEN_ONLY)
/* A title that offers widescreen and the recording switch: the settings of
 * the other features do not exist, and each kept one still reaches its own
 * value although it is no longer in the same place. */
const SmContent g_sm_content = {.snapshot_prefix = "tst-", .offers = {.widescreen = true, .diagnostics = true}};
static void widescreen_only(const char *path) {
  SmVideoSettings s, loaded;
  SmVideoDefaults(&s);
  s.fps_enabled=s.connected_rooms=true;
  SmPresentationLimit(&s);
  assert(s.enhanced && s.hud_anchored && s.replay_recording);
  assert(!s.fps_enabled && !s.connected_rooms && !s.seamless && !s.neighboring_logic);
  const RecompLauncherCModProvider *p=PresentationProvider(&s,path);
  assert(p->feature_count(p->ctx)==2);
  RecompLauncherCModFeature f;
  assert(p->feature_get(p->ctx,0,&f) && !strcmp(f.id,"widescreen") && f.enabled);
  assert(p->feature_get(p->ctx,1,&f) && !strcmp(f.id,"replay-recording") && f.enabled);
  assert(!p->feature_enable(p->ctx,"sm-presentation-fps","presentation-fps",1));
  assert(!p->feature_enable(p->ctx,"sm-continuous-rooms","continuous-rooms",1));
  assert(p->feature_enable(p->ctx,"sm-diagnostics","replay-recording",0));
  assert(!s.replay_recording && !s.fps_enabled && !s.connected_rooms && s.enhanced);
  assert(p->feature_set_option(p->ctx,"sm-widescreen","widescreen","aspect","21:9"));
  assert(p->commit(p->ctx,NULL) && SmVideoLoad(&loaded,path));
  assert(loaded.enhanced && loaded.aspect==SM_ASPECT_21_9 && !loaded.replay_recording);
  assert(!remove(path));
}
#endif
int main(int argc,char **argv) {
  assert(argc==2);
#if defined(SM_TEST_WIDESCREEN_ONLY)
  widescreen_only(argv[1]);
  puts("settings of a title that offers only widescreen passed");
  return 0;
#endif
  geometry(); clock_invariance(); mods_and_persistence(argv[1]);
  puts("Super Metroid video geometry, cadence and Mods checks passed.");
  return 0;
}
