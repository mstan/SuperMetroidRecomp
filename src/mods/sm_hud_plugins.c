/* super-metroid.map-hud: host-drawn readouts (presentation only; they read
 * guest WRAM and never write it).
 *
 * pause-stats: the pause screens show play time and item percentage, as in
 * Super Metroid Redux (counters by PHOSPHOTiDYL). The percentage is the
 * game's own ending formula, CalcItemPercentageCount ($8B:E627): energy and
 * reserve capacity / 100, missile/super/power-bomb capacity / 5, plus one per
 * collected item and beam bit in its tables ($8B:E721, $8B:E737).
 *
 * Optional maximum missile, super missile and power bomb capacity,
 * on the pause screens. Gameplay already has native ammo counters.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "mod_runtime.h"
#include "sm_mod_overlay.h"
#include "sm_mod_support.h"
#include "sm_map_plugin.h"
#include "snes_overlay_draw.h"

#define PACKAGE "super-metroid.map-hud"

enum {
  kInidisp = 0x0051, kGameState = 0x0998,
  kCollectedItems = 0x09A4, kCollectedBeams = 0x09A8,
  kEnergyMax = 0x09C4, kMissiles = 0x09C6, kMissilesMax = 0x09C8,
  kSupers = 0x09CA, kSupersMax = 0x09CC, kPowerBombs = 0x09CE, kPowerBombsMax = 0x09D0,
  kReserveMax = 0x09D4,
  kTimeSeconds = 0x09DC, kTimeMinutes = 0x09DE, kTimeHours = 0x09E0,
  kStatePaused = 0x0F,
};

static uint16_t Word(const uint8_t *wram, uint16_t addr) {
  return (uint16_t)(wram[addr] | wram[addr + 1] << 8);
}

/* Fully faded in: not forced blank and at full brightness. */
static bool ScreenUp(const uint8_t *wram) {
  return !(wram[kInidisp] & 0x80) && (wram[kInidisp] & 0x0F) == 0x0F;
}
static bool Paused(const uint8_t *wram) {
  return Word(wram, kGameState) == kStatePaused && ScreenUp(wram);
}

static int PopCount(uint16_t v) {
  int n = 0;
  for (; v; v &= (uint16_t)(v - 1)) ++n;
  return n;
}

int SmModItemPercent(const uint8_t *wram) {
  static const uint16_t kCapacity[5][2] = {
    {kEnergyMax, 100}, {kReserveMax, 100}, {kMissilesMax, 5}, {kSupersMax, 5}, {kPowerBombsMax, 5},
  };
  static const uint16_t kItemBits = 0x1 | 0x20 | 0x4 | 0x1000 | 0x2 | 0x8 | 0x100 | 0x200 |
                                    0x2000 | 0x4000 | 0x8000;
  static const uint16_t kBeamBits = 0x1 | 0x2 | 0x4 | 0x8 | 0x1000;
  int count = 0;
  for (int i = 0; i < 5; ++i) count += Word(wram, kCapacity[i][0]) / kCapacity[i][1];
  count += PopCount(Word(wram, kCollectedItems) & kItemBits);
  count += PopCount(Word(wram, kCollectedBeams) & kBeamBits);
  return count;
}

static bool show_time,show_ammo,first_right;
/* Live states (sm_mod_support.h). pause-stats mirrors CalcItemPercentageCount
 * and its item/beam tables; weapon-colors recolours the HUD item icons the
 * original HUD tilemap handler draws, by their original palette colours. */
static bool stats_live,colors_live;

static void Panel(uint32_t *pixels,int stride,int height,int left,int right,int y,
                  bool align_right,const char *text) {
  int w=(int)strlen(text)*8+4;
  if (w>(right-left)/2-2) return;
  int x=align_right ? right-w : left;
  snes_ovl_fill_rect(pixels,stride,height,x,y,w,10,0xff08102cu);
  snes_ovl_draw_text(pixels,stride,height,x+2,y+1,text,0xffaeefffu,1);
}

static void SmPauseStatsDraw(uint32_t *pixels, int stride, int width, int height,
                             int stage_x, const uint8_t *wram) {
  if (!stats_live || !Paused(wram)) return;
  /* The full world map has a legend at the top and a free footer.
   * The native pages have a 256px frame even on a wide display. */
  bool world=SmMapFullScreen(wram);
  int left=world ? 8 : stage_x+12,right=world ? width-8 : stage_x+244;
  int y=world ? height-12 : 49;
  char text[48];
  if (show_time) {
    snprintf(text,sizeof(text),"%02u:%02u:%02u %d%%",
             (unsigned)Word(wram,kTimeHours),(unsigned)Word(wram,kTimeMinutes),
             (unsigned)Word(wram,kTimeSeconds),SmModItemPercent(wram));
    Panel(pixels,stride,height,left,right,y,first_right,text);
  }
  if (show_ammo) {
    snprintf(text,sizeof(text),"MAX %u/%u/%u",(unsigned)Word(wram,kMissilesMax),
             (unsigned)Word(wram,kSupersMax),(unsigned)Word(wram,kPowerBombsMax));
    Panel(pixels,stride,height,left,right,y,show_time ? !first_right : first_right,text);
  }
}

static void SmPauseStatsActivate(void) {
  SmModValue option;
  const char *mode=SmModOption(&option,PACKAGE,"pause-stats","readouts","both");
  show_time=strcmp(mode,"ammo")!=0;
  show_ammo=strcmp(mode,"time")!=0;
  first_right=!strcmp(SmModOption(&option,PACKAGE,"pause-stats","side","left"),"right");
  static const uint32_t routines[]={0x8BE627};
  /* The item/beam tables it counts with, and the native page layout its
   * readouts sit in: rows 6-7 (y 48-63, just under the area-name bar) of the
   * map page frame ($B6:E000, to VRAM $3800 by LoadPauseScreenBaseTilemaps)
   * and of the equipment page ($B6:E800, to $7E:3800). */
  static const SnesModDataRange data[]={{0x8BE721,22},{0x8BE737,10},{0xB6E180,0x80},{0xB6E980,0x80}};
  SmModUnit unit={.name="pause-stats",.routines=routines,.routine_count=1,
                  .data=data,.data_count=4,.live=&stats_live};
  SmModArmUnit(&unit);
  SmModOverlayRegisterPriority(SmPauseStatsDraw,20);
}

static uint32_t HudShade(uint32_t rgb,unsigned level) {
  return ((rgb>>16)*level/15<<16) | (((rgb>>8)&255)*level/15<<8) | ((rgb&255)*level/15);
}
/* Native scanout rounds to five bits before expanding to RGB. The
 * enhanced renderer scales expanded channels instead. Match either. */
static bool HudMatch(uint32_t rgb,uint32_t color,unsigned level) {
  if (rgb==HudShade(color,level)) return true;
  uint32_t native=0;
  for (int shift=0;shift<=16;shift+=8) {
    unsigned c=(((color>>shift)&255)>>3);
    c=(c*level+7)/15;
    native|=((c<<3)|(c>>2))<<shift;
  }
  return native==rgb;
}
/* Both native palettes retain the original icon silhouettes. Use the
 * palette on the scanout, including fades and the selected animation. */
static void WeaponColorsDraw(uint32_t *pixels,int stride,int width,int height,
                             int stage_x,const uint8_t *wram) {
  unsigned state=Word(wram,kGameState);
  /* The same slots remain on screen during pause and both fades. */
  if (!colors_live || state<7 || state>19 || height<23 ||
      stage_x<0 || stage_x+200>width) return;
  static const struct { int x, width; uint32_t dark, fill, light; } slots[] = {
    { 80,24,0x481820,0xc03840,0xff8880}, /* missiles */
    /* Green and yellow hatches, BG palette entries $13..11 and $03..01.
     * Keep the full-brightness ramps here so pause and fade frames use the
     * same colours even while the room palette is being replaced. */
    {112,16,0x295200,0x4aad39,0x8cef10}, /* supers */
    {136,16,0x632900,0xbd7300,0xffb500}, /* power bombs */
    {160,16,0x102858,0x3878d8,0x90d8ff}, /* grapple */
    {184,16,0x383848,0xb8c0d0,0xffffff}, /* X-ray */
  };
  uint32_t normal[3]={0x312129,0x734a52,0x9c6b7b};
  uint32_t selected[3]={0x295200,0x4aad39,0x8cef10};
  for (unsigned i=0;i<sizeof(slots)/sizeof(slots[0]);++i) {
    /* A fade advances INIDISP for the next frame before the overlay.
     * Measure this frame from the light edge of the original slot. */
    uint32_t edge=pixels[7*stride+stage_x+slots[i].x+3]&0xffffffu;
    unsigned level=15;
    while (level && !HudMatch(edge,normal[2],level) && !HudMatch(edge,selected[2],level)) --level;
    if (!level) continue;
    for (int y=7;y<23;++y) {
      uint32_t *row=pixels+y*stride+stage_x+slots[i].x;
      for (int x=0;x<slots[i].width;++x) {
        uint32_t rgb=row[x]&0xffffffu;
        unsigned shade=0;
        while (shade<3 && !HudMatch(rgb,selected[shade],level) && !HudMatch(rgb,normal[shade],level)) ++shade;
        if (shade==3 || !rgb) continue;
        bool active=HudMatch(rgb,selected[shade],level);
        /* Keep the pink and gray rim, with a tank-like glint along the
         * lit edge and a shaded return. Preserve the icon and its cutouts. */
        if (active && (x==0 || x==slots[i].width-1 || y==7 || y==22))
          rgb=y==7 || (x==0 && y<16) ? 0xffb5de : y==22 ? 0xbd397b : 0xff60ad;
        else if (active && (x==1 || x==slots[i].width-2 || y==8 || y==21))
          rgb=y==8 || (x==1 && y<14) ? 0xffffff : 0x9c9c9c;
        else if (shade==0) rgb=slots[i].dark;
        else if (shade==1) rgb=slots[i].fill;
        else rgb=slots[i].light;
        row[x]=(row[x]&0xff000000u)|HudShade(rgb,level);
      }
    }
  }
}

static void WeaponColorsActivate(void) {
  static const uint32_t routines[]={0x809B44};       /* HandleHudTilemap */
  /* HUD tiles and tilemap, and the three icon colours it recolours by:
   * BG palette 2 colours 8-10 of the initial palette ($9A:8050, copied to
   * CGRAM by $82:82CE) -- 0x312129 / 0x734a52 / 0x9c6b7b above. The selected
   * icon's colours come from each room's own compressed palette: they are
   * matched by value, and an icon in any other colour is left as it is. */
  static const SnesModDataRange data[]={{0x9AB200,0x2000},{0x80988B,0x100},{0x9A8050,6}};
  SmModUnit unit={.name="weapon-colors",.routines=routines,.routine_count=1,
                  .data=data,.data_count=3,.live=&colors_live};
  SmModArmUnit(&unit);
  SmModOverlayRegister(WeaponColorsDraw);
}

SNES_MOD_CONSTRUCTOR(sm_register_hud_plugins) {
  snes_mod_register_presentation_plugin("super-metroid.map-hud.weapon-colors",WeaponColorsActivate);
  snes_mod_register_presentation_plugin("super-metroid.map-hud.pause-stats",SmPauseStatsActivate);
}
