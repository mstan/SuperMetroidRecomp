/* The pause menu's Options tab with host feature units off on the loaded
 * image (sm_host_units.h): the real panel (src/sm_pause_options.c, compiled
 * into this test so its text output can be read back) on the harness of
 * tests/sm_pause_options_test.c.
 *
 *   - rows whose setting is on but whose unit is off show N/A, dimmed; the
 *     selected one names the unit's reason on the bottom line; rows come
 *     back with their values when the units hold again;
 *   - the tab's own unit going off while the panel is up closes it at the
 *     next guest tick (a plain close) and draws nothing more; a host fade
 *     in flight still finishes, so the screen returns to full brightness;
 *   - the tab does not open while its unit is off.
 * The golden-pixel layout is sm_pause_options_test's job; nothing here
 * depends on its hashes. */
#include <stdio.h>
#include <string.h>
#include "snes_overlay_draw.h"

/* Every text the panel draws, in order. */
static char g_texts[64][96];
static unsigned g_text_count;
static uint32_t g_text_col[64];
static void RecordText(uint32_t *dst, int stride, int h_max, int x, int y, const char *s,
                       uint32_t col, int scale) {
  if (g_text_count < 64) {
    snprintf(g_texts[g_text_count], sizeof(g_texts[0]), "%s", s);
    g_text_col[g_text_count++] = col;
  }
  snes_ovl_draw_text(dst, stride, h_max, x, y, s, col, scale);
}
#define snes_ovl_draw_text RecordText
#include "../src/sm_pause_options.c"
#undef snes_ovl_draw_text

#define main sm_pause_options_golden_main
#include "sm_pause_options_test.c"
#undef main

/* Host feature units under the test's control. */
static bool g_live[SM_HOST_UNIT_COUNT] = {true, true, true, true, true};
static const char *g_reason[SM_HOST_UNIT_COUNT];
void SmHostUnitsSync(void) {}
bool SmHostUnitLive(SmHostUnit unit) { return (unsigned)unit < SM_HOST_UNIT_COUNT && g_live[unit]; }
const char *SmHostUnitOffReason(SmHostUnit unit) {
  return (unsigned)unit < SM_HOST_UNIT_COUNT && !g_live[unit] ? g_reason[unit] : NULL;
}
const char *SmHostUnitName(SmHostUnit unit) { (void)unit; return ""; }

static unsigned Count(const char *text) {
  unsigned n = 0;
  for (unsigned i = 0; i < g_text_count; ++i) n += !strcmp(g_texts[i], text);
  return n;
}
static bool Has(const char *text) { return Count(text) > 0; }
static bool HasPrefix(const char *prefix) {
  for (unsigned i = 0; i < g_text_count; ++i)
    if (!strncmp(g_texts[i], prefix, strlen(prefix))) return true;
  return false;
}
static const char *CursorKey(void) {
  RecompRuntimeUiRowView row;
  return recomp_runtime_ui_view_row(g_ui, SmPauseOptions_Cursor(), &row) && row.item ? row.item->key : "";
}
static void Draw(void) { g_text_count = 0; (void)RenderHash(256); }

static void OpenSettled(void) {
  OnMap();
  ResetFadeInputs();
  Frame(kButton_L, 0);
  assert(SmPauseOptions_IsActive());
  for (unsigned f = 1; f <= 47; ++f) Frame(0, 0);
  assert(inidisp_byte == 0x0F && SmPauseOptions_Visible());
}

int main(void) {
  init_fake_rom();
  SmVideoDefaults(&g_sm_video);
  g_sm_video.enhanced = true;
  g_sm_video.fps_enabled = true;
  g_sm_video.connected_rooms = true;
  game_state_byte = 0x0F;
  inidisp_byte = 0x0F;
  SeedHud();

  /* ---- N/A rows and the reason line -------------------------------------- */
  g_live[SM_HOST_RENDERER] = false;
  g_reason[SM_HOST_RENDERER] = "routine $8884B9 changed in the loaded image";
  g_live[SM_HOST_ROOMS] = false;
  g_reason[SM_HOST_ROOMS] = "WRAM $7E:F600-$7E:F7FF overlaps RAM Test Content's manifest claims";
  OpenSettled();
  Draw();
  assert(Has("Widescreen") && Has("Presentation FPS") && Has("Continuous Rooms"));
  assert(Count("N/A") == 3);            /* widescreen, presentation FPS, continuous rooms */
  assert(!strcmp(CursorKey(), "widescreen"));
  assert(HasPrefix("routine $8884B9 changed in th"));   /* the selected row's reason, one line */
  for (unsigned i = 0; i < g_text_count; ++i)
    if (!strcmp(g_texts[i], "N/A")) assert(g_text_col[i] == COL_DIM);
  /* Selecting Continuous Rooms names its own reason. */
  for (int i = 0; i < 12 && strcmp(CursorKey(), "connected_rooms"); ++i) Frame(kButton_Down, 0);
  assert(!strcmp(CursorKey(), "connected_rooms"));
  Draw();
  assert(HasPrefix("WRAM $7E:F600-$7E:F7FF overlaps"));
  assert(!HasPrefix("routine $8884B9 changed in th"));
  /* Settings that are off are not N/A: nothing is asked of their unit. */
  g_sm_video.fps_enabled = false;
  Draw();
  assert(Count("N/A") == 2);
  g_sm_video.fps_enabled = true;
  /* The units hold again: values come back, no reason line. */
  g_live[SM_HOST_RENDERER] = g_live[SM_HOST_ROOMS] = true;
  Draw();
  assert(Count("N/A") == 0 && !HasPrefix("WRAM $7E:F600-$7E:F7FF overlaps"));

  /* ---- the tab's own unit goes off while the panel is up ----------------- */
  g_live[SM_HOST_PAUSE_TAB] = false;
  g_reason[SM_HOST_PAUSE_TAB] = "ROM data $B68000+32768 read by this feature differs from the original";
  Draw();
  assert(g_text_count == 0);            /* nothing drawn from changed tiles */
  Frame(0, 0);
  assert(!SmPauseOptions_IsActive() && !SmPauseOptions_Visible());
  assert(menu_index == 0 && inidisp_byte == 0x0F);   /* the guest's own Map screen */
  /* It does not open while off. */
  Frame(kButton_L, 0);
  assert(!SmPauseOptions_IsActive());
  /* Off in the middle of the enter fade: the panel closes, the fade finishes. */
  g_live[SM_HOST_PAUSE_TAB] = true;
  for (int f = 0; f < 8; ++f) Frame(0, 0);
  OnMap();
  ResetFadeInputs();
  Frame(kButton_L, 0);
  for (unsigned f = 1; f <= 8; ++f) Frame(0, 0);
  assert(SmPauseOptions_IsActive() && inidisp_byte == EnterInidisp(8));
  g_live[SM_HOST_PAUSE_TAB] = false;
  Frame(0, 0);
  assert(!SmPauseOptions_IsActive());
  for (unsigned f = 0; f < 64 && inidisp_byte != 0x0F; ++f) Frame(0, 0);
  assert(inidisp_byte == 0x0F && screen_fade_delay == 0 && screen_fade_counter == 0);
  puts("pause tab with units off: N/A rows, reasons, close on unit off");
  return 0;
}
