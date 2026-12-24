/* Map views share read-only cartridge facts. The optional offline
 * minimap pause uses a guest hook; it skips the gameplay step at its normal
 * entry/epilogue and leaves interrupts/audio servicing to the stock runner. */
#include "sm_map_plugin.h"
#include "sm_map_view.h"
#include "sm_mod_overlay.h"
#include "sm_mod_support.h"
#include "../sm_pause_options.h"
#include "mod_hook.h"
#include "mod_runtime.h"
#include "common_rtl.h"
#include "netplay/snes_netplay.h"
#include "snes_overlay_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PACKAGE "super-metroid.map-hud"
static SmWorld world;
static SmMapArt map_art;
static int16_t layout[SM_WORLD_ROOMS][2];
static bool ready,failed,area_enabled,world_enabled,mini_enabled;
static bool world_open,world_closing,mini_open,mini_pause,registered;
static uint16_t previous;
static bool contrast,extra_scroll,native_scroll,compare;
typedef struct { int origin,offset,held; } EdgePan;
static EdgePan pan_x,pan_y;
static void ResetPan(void) {
  pan_x=(EdgePan){0}; pan_y=(EdgePan){0}; compare=false;
}
/* Follow the native scroll while it moves. At a stop the view may pan a
 * further eight pixels. Consume that distance first on the return trip. */
static uint16_t PanAxis(EdgePan *p,int origin,uint16_t buttons,unsigned low,unsigned high) {
  int step=!!(buttons&high)-!!(buttons&low);
  if (!step || p->origin!=origin || step*p->held<0) p->held=0;
  p->origin=origin;
  if (!step) return buttons;
  if (step*p->offset<0) {
    p->offset+=2*step;
    p->held=0;
    return (uint16_t)(buttons&~(low|high));
  }
  if (step*p->held<10) p->held+=step;
  else if (step*p->offset<8) p->offset+=2*step;
  return buttons;
}
static unsigned pan_tick,zoom=1;
static int center_x16,center_y16,mini_width=128;
static uint32_t *backdrop;
static size_t backdrop_count;
static int backdrop_width,backdrop_height;
static uint64_t timeline;
static const int scales[]={2,3,4,6,8,12,16};
static uint16_t W(const uint8_t *p,unsigned a) { return (uint16_t)(p[a]|p[a+1]<<8); }
static uint8_t Read(void *context,uint32_t at) {
  (void)context;
  /* The word helper requires both bytes to be mapped. For a bank's final
   * byte, read the preceding word so an unmapped $0000 cannot hide $FFFF. */
  return (at&0xffff)==0xffff ? (uint8_t)(SmModReadRom16(at-1)>>8) : (uint8_t)SmModReadRom16(at);
}
static bool Ensure(void) {
  if (ready || failed) return ready;
  if (!SmWorldLoad(&world,Read,NULL)) {
    failed=true; fprintf(stderr,"[mods] map model unavailable: %s\n",world.error); return false;
  }
  unsigned bends=SmWorldLayout(&world,layout); ready=true;
  fprintf(stderr,"[mods] map model: %u rooms, %u doors, %u states, %u markers; %u atlas connectors\n",
    world.room_count,world.door_count,world.state_count,world.marker_count,bends);
  if (world.dropped) fprintf(stderr,"[mods] map model: %u room(s) left out: %s\n",world.dropped,world.error);
  return true;
}
static bool MapPage(const uint8_t *ram) {
  return W(ram,0x998)==15 && W(ram,0x727)==0 && !SmPauseOptions_Visible();
}
/* Controls require the settled map page, but its replacement must also cover
 * the native fade-in/out and tab fades. pause_screen_mode follows the actual
 * loaded screen, including when menu_index already names the next phase. */
static bool MapPresentation(const uint8_t *ram) {
  unsigned state=W(ram,0x998);
  return state>=14 && state<=16 && W(ram,0x763)==0 && !SmPauseOptions_Visible();
}
static void FadeMap(uint32_t *pixels,int stride,int canvas_width,int height,int x,int y,int width,int rows,const uint8_t *ram) {
  unsigned display=ram[0x51],level=(display&0x80) ? 0 : display&15;
  if (level==15) return;
  int right=x+width,bottom=y+rows;
  if (x<0) x=0;
  if (y<0) y=0;
  if (right>canvas_width) right=canvas_width;
  if (bottom>height) bottom=height;
  for (; y<bottom; ++y) for (int i=x; i<right; ++i) {
    uint32_t *p=pixels+(size_t)y*stride+i,c=*p;
    unsigned r=((c>>16)&255)*level/15,g=((c>>8)&255)*level/15,b=(c&255)*level/15;
    *p=(c&0xff000000u)|(r<<16)|(g<<8)|b;
  }
}
static void SyncTimeline(void) {
  uint64_t current=RtlStateGeneration();
  if (timeline==current) return;
  timeline=current; ResetPan(); world_open=world_closing=mini_open=false; previous=0; backdrop_width=backdrop_height=0;
}
bool SmMapFullScreen(const uint8_t *ram) { SyncTimeline(); return world_open && MapPage(ram); }
static bool Frozen(const uint8_t *ram) {
  SyncTimeline();
  return mini_enabled && mini_open && mini_pause && !snes_netplay_active() && W(ram,0x998)==8 && !W(ram,0xa78);
}
static void AtlasCenter(void) {
  int left=32767,top=32767,right=-32768,bottom=-32768;
  for (unsigned i=0; i<world.room_count; ++i) {
    const SmWorldRoom *r=&world.rooms[i];
    if (r->area>=SM_WORLD_AREAS) continue;
    if (layout[i][0]<left) left=layout[i][0];
    if (layout[i][1]<top) top=layout[i][1];
    if (layout[i][0]+r->width>right) right=layout[i][0]+r->width;
    if (layout[i][1]+r->height>bottom) bottom=layout[i][1]+r->height;
  }
  center_x16=(left+right)*8; center_y16=(top+bottom)*8;
}
static uint16_t Input(uint16_t buttons,const SnesModInputContext *context) {
  if (context->player || !context->wram) return buttons;
  SyncTimeline();
  const uint8_t *ram=context->wram; uint16_t pressed=(uint16_t)(buttons&~previous);
  bool chord=(buttons&(SNES_PAD_SELECT|SNES_PAD_START))==(SNES_PAD_SELECT|SNES_PAD_START);
  bool old_chord=(previous&(SNES_PAD_SELECT|SNES_PAD_START))==(SNES_PAD_SELECT|SNES_PAD_START);
  previous=buttons;
  if (!MapPresentation(ram)) world_closing=false;
  if (W(ram,0x998)==8 && !W(ram,0xa78) && mini_enabled) {
    world_open=false;
    if (chord && !old_chord && Ensure()) mini_open=!mini_open;
    if (mini_open && mini_pause && !snes_netplay_active()) return 0;
    return chord ? (uint16_t)(buttons&~(SNES_PAD_SELECT|SNES_PAD_START)) : buttons;
  }
  mini_open=false;
  if (!MapPresentation(ram) || world_open) ResetPan();
  if (area_enabled && MapPage(ram) && !world_open) {
    compare=(buttons&SNES_PAD_SELECT)!=0;
    if (extra_scroll && !native_scroll && !compare) {
      buttons=PanAxis(&pan_x,W(ram,0xb1),buttons,SNES_PAD_LEFT,SNES_PAD_RIGHT);
      buttons=PanAxis(&pan_y,W(ram,0xb3),buttons,SNES_PAD_UP,SNES_PAD_DOWN);
    }
  }
  if (!MapPage(ram) || !world_enabled) { world_open=false; return buttons; }
  if ((pressed&SNES_PAD_X) && Ensure()) {
    world_open=!world_open;
    if (world_open) { world_closing=false; zoom=1; pan_tick=0; AtlasCenter(); }
    buttons=(uint16_t)(buttons&~SNES_PAD_X);
  }
  if (!world_open) return buttons;
  if (pressed&(SNES_PAD_B|SNES_PAD_START)) {
    world_closing=(pressed&SNES_PAD_START)!=0;
    world_open=false; return (uint16_t)(buttons&~SNES_PAD_B);
  }
  if ((pressed&SNES_PAD_L) && zoom) --zoom;
  if ((pressed&SNES_PAD_R) && zoom+1<sizeof(scales)/sizeof(scales[0])) ++zoom;
  if (pressed&SNES_PAD_Y) SmMapPlayerPoint(&world,layout,ram,true,&center_x16,&center_y16);
  if (++pan_tick%3==0 || (pressed&(SNES_PAD_UP|SNES_PAD_DOWN|SNES_PAD_LEFT|SNES_PAD_RIGHT))) {
    if (buttons&SNES_PAD_LEFT) center_x16-=16;
    if (buttons&SNES_PAD_RIGHT) center_x16+=16;
    if (buttons&SNES_PAD_UP) center_y16-=16;
    if (buttons&SNES_PAD_DOWN) center_y16+=16;
    if (center_x16 < -512) center_x16=-512;
    if (center_x16>2048) center_x16=2048;
    if (center_y16 < -512) center_y16=-512;
    if (center_y16>2048) center_y16=2048;
  }
  return (uint16_t)(buttons&~(SNES_PAD_X|SNES_PAD_Y|SNES_PAD_B|SNES_PAD_SELECT|
    SNES_PAD_L|SNES_PAD_R|SNES_PAD_UP|SNES_PAD_DOWN|SNES_PAD_LEFT|SNES_PAD_RIGHT));
}
/* Reveal-map is a gameplay mod; query its committed plan without changing
 * discovery bits. Empty values mean the reveal feature is disabled. */
static void Visibility(bool *reveal,bool *secrets) {
  *reveal=snes_mod_runtime_feature_enabled_c(PACKAGE,"reveal-map")!=0;
  SmModValue value; const char *choice=SmModOption(&value,PACKAGE,"reveal-map","secrets","hidden");
  *secrets=*reveal && !strcmp(choice,"shown");
}
static void Text(uint32_t *p,int stride,int height,int x,int y,const char *text,uint32_t color) {
  snes_ovl_draw_text(p,stride,height,x,y,text,color,1);
}
static void Backdrop(uint32_t *pixels,int stride,int width,int height,bool freeze) {
  size_t count=(size_t)width*(size_t)height;
  if (!freeze) {
    if (backdrop_count<count) {
      uint32_t *p=realloc(backdrop,count*sizeof(*p));
      if (!p) return;
      backdrop=p; backdrop_count=count;
    }
    for (int y=0; y<height; ++y) memcpy(backdrop+(size_t)y*width,pixels+(size_t)y*stride,(size_t)width*sizeof(*pixels));
    backdrop_width=width; backdrop_height=height;
  } else if (backdrop) {
    int copy_width=width<backdrop_width ? width : backdrop_width;
    int copy_height=height<backdrop_height ? height : backdrop_height;
    int old_x=(backdrop_width-copy_width)/2,new_x=(width-copy_width)/2;
    for (int y=0; y<copy_height; ++y)
      memcpy(pixels+(size_t)y*stride+new_x,backdrop+(size_t)y*backdrop_width+old_x,(size_t)copy_width*sizeof(*pixels));
  }
}
static void Draw(uint32_t *pixels,int stride,int width,int height,int stage_x,const uint8_t *ram) {
  SyncTimeline();
  if (mini_enabled && W(ram,0x998)==8) Backdrop(pixels,stride,width,height,Frozen(ram));
  bool map=MapPresentation(ram);
  if (!(map && (area_enabled||world_enabled)) && !(mini_enabled && mini_open && W(ram,0x998)==8)) return;
  if (!Ensure()) return;
  bool reveal,secrets; Visibility(&reveal,&secrets);
  if (mini_enabled && mini_open && W(ram,0x998)==8) {
    int x,y; SmMapPlayerPoint(&world,layout,ram,false,&x,&y);
    SmMapView v={stage_x+248-mini_width,54,mini_width,88,6,x,y,W(ram,0x79f),reveal,secrets,true,&map_art,false};
    SmMapViewDraw(pixels,stride,height,&world,layout,Read,NULL,ram,v);
    snes_ovl_stroke_rect(pixels,stride,height,v.x,v.y,v.width,v.height,0xff58758d);
    Text(pixels,stride,height,v.x+4,v.y+4,Frozen(ram)?"MAP - PAUSED":"MAP - LIVE",0xfff1e6ad);
    Text(pixels,stride,height,v.x+4,v.y+v.height-10,"SEL+START CLOSE",0xffc3d2df);
    return;
  }
  if (world_open || world_closing) {
    snes_ovl_fill_rect(pixels,stride,height,0,0,width,height,0xff080f1e);
    SmMapView v={4,40,width-8,height-80,scales[zoom],center_x16,center_y16,-1,reveal,secrets,false,&map_art,false};
    SmMapViewDraw(pixels,stride,height,&world,layout,Read,NULL,ram,v);
    Text(pixels,stride,height,8,4,"ZEBES",0xfff0e2b2);
    const char *area=SmMapAreaName(W(ram,0x79f));
    Text(pixels,stride,height,width-8-(int)strlen(area)*8,4,area,SmMapAreaColor(W(ram,0x79f)));
    const unsigned legend[]={0,3,5,1,4,2};
    const int columns[]={8,88,192};
    for (unsigned i=0; i<6; ++i)
      Text(pixels,stride,height,columns[i%3],16+(int)(i/3)*10,SmMapAreaName(legend[i]),SmMapAreaColor(legend[i]));
    Text(pixels,stride,height,8,height-34,"L/R ZOOM  D-PAD PAN",0xffcbd5e1);
    Text(pixels,stride,height,8,height-24,"X/B BACK  Y SAMUS",0xffcbd5e1);
    FadeMap(pixels,stride,width,height,0,0,width,height,ram);
  } else if (area_enabled) {
    if (compare) return;
    int sx=(int16_t)W(ram,0xb1)+pan_x.offset,sy=(int16_t)W(ram,0xb3)+pan_y.offset;
    snes_ovl_fill_rect(pixels,stride,height,stage_x,0,256,36,0xff080f1e);
    Text(pixels,stride,height,stage_x+8,8,SmMapAreaName(W(ram,0x79f)),0xfff0e2b2);
    if (world_enabled) Text(pixels,stride,height,stage_x+184,8,"X WORLD",0xffa9c7e8);
    Text(pixels,stride,height,stage_x+8,24,"M",0xffff65b8);
    Text(pixels,stride,height,stage_x+32,24,"S",0xff7dff50);
    Text(pixels,stride,height,stage_x+56,24,"PB",0xffffe64c);
    Text(pixels,stride,height,stage_x+96,24,"> ONE-WAY",0xffd2dce6);
    SmMapView v={stage_x+8,38,240,156,8,(128+sx)*2,(116+sy)*2,W(ram,0x79f),reveal,secrets,false,contrast ? NULL : &map_art,contrast};
    SmMapViewDraw(pixels,stride,height,&world,layout,Read,NULL,ram,v);
    /* Only our opaque rectangles: native borders/footer are already faded. */
    FadeMap(pixels,stride,width,height,stage_x,0,256,36,ram);
    FadeMap(pixels,stride,width,height,stage_x+8,38,240,156,ram);
  } else {
    snes_ovl_fill_rect(pixels,stride,height,stage_x+176,24,72,12,0xff080f1e);
    Text(pixels,stride,height,stage_x+184,26,"X WORLD",0xffa9c7e8);
  }
}
/* $82:9F42 follows the last of four freshly measured extents. Extend
 * both ends equally so centering, arrows, icons and panning all use the
 * native coordinates. The file-select map also measures these bounds. */
uint32 SmMapBoundsHook(CpuState *cpu,uint32 pc24) {
  (void)pc24;
  unsigned state=W(cpu->ram,0x998);
  if (!native_scroll || state<12 || state>15) return 0;
  for (unsigned i=0x5ac;i<=0x5b2;i+=2) {
    uint16_t limit=(uint16_t)(W(cpu->ram,i)+((i&2) ? 8 : -8));
    cpu->ram[i]=(uint8_t)limit;
    cpu->ram[i+1]=(uint8_t)(limit>>8);
  }
  return 0;
}
static void ScrollActivate(void) {
  static const uint32_t pc[]={0x829f42};
  SmModArmHooksLive("larger-map-scroll",pc,1,&native_scroll);
}
uint32 SmMapPauseHook(CpuState *cpu,uint32 pc24) {
  return Frozen(cpu->ram) ? (pc24&0xff0000u)|0x8bb7 : 0;
}
static void Register(void) {
  if (registered) return;
  registered=true; snes_mod_register_input_transform(Input); SmModOverlayRegisterPriority(Draw,10);
}
static void LoadArt(const char *feature) {
  char path[4096];
  if (map_art.ready) { SmModSummary(feature,"Zero Mission map art"); return; }
  if (!snes_mod_runtime_resource_path_c(PACKAGE,feature,"zero-mission",path,sizeof(path))) return;
  if (SmMapArtLoad(&map_art,path)) SmModSummary(feature,"Zero Mission map art");
  else fprintf(stderr,"[mods] Zero Mission map donor unavailable; using standard map symbols\n");
}
/* Each map feature is a unit (sm_mod_support.h): the parsed world model
 * assumes the title's own layout (SmWorldLayoutRanges); the pause and world maps
 * also read the area map tiles ($82:964A) and their bit tables ($82:9717).
 * The flags area_enabled/world_enabled/mini_enabled are the units' live
 * states. A unit coming on (again) re-parses the image it now holds. */
static void MapUnitChanged(bool live,const char *reason) {
  (void)reason;
  if (live) ready=failed=false;
}
/* The pause map also draws inside the native map page's frame (its title
 * band and the map window, $B6:E000 to VRAM $3800 by
 * LoadPauseScreenBaseTilemaps), leaving the frame's borders and footer. */
static void ArmMapUnit(const char *name,bool *live,bool tiles,bool frame,const uint32_t *hooks,size_t hook_count) {
  static const uint32_t routines[]={SM_WORLD_LAYOUT_ROUTINES,0x82943D /* LoadPauseMenuMapTilemap */};
  SnesModDataRange data[SM_WORLD_LAYOUT_RANGES+3]={0};
  SmWorldRange layout_data[SM_WORLD_LAYOUT_RANGES];SmWorldLayoutRanges(layout_data);
  for (unsigned i=0;i<SM_WORLD_LAYOUT_RANGES;++i) data[i]=(SnesModDataRange){layout_data[i].pc24,layout_data[i].length};
  data[SM_WORLD_LAYOUT_RANGES]=(SnesModDataRange){0x82964A,24};
  data[SM_WORLD_LAYOUT_RANGES+1]=(SnesModDataRange){0x829717,16};
  data[SM_WORLD_LAYOUT_RANGES+2]=(SnesModDataRange){0xB6E000,0x800};
  size_t routine_count=sizeof(routines)/sizeof(*routines),data_count=sizeof(data)/sizeof(*data);
  SmModUnit unit={.name=name,.hooks=hooks,.hook_count=hook_count,
      .routines=routines,.routine_count=tiles ? routine_count : routine_count-1,
      .data=data,.data_count=data_count-(frame ? 0 : 1)-(tiles ? 0 : 2),.live=live,.on_change=MapUnitChanged};
  SmModArmUnit(&unit);
}
static void AreaActivate(void) {
  SmModValue value;
  ArmMapUnit("pause-map",&area_enabled,true,true,NULL,0);
  contrast=!strcmp(SmModOption(&value,PACKAGE,"pause-map","style","detailed"),"contrast");
  extra_scroll=!strcmp(SmModOption(&value,PACKAGE,"pause-map","scroll","normal"),"extra");
  if (!contrast) LoadArt("pause-map");
  Register();
}
static void WorldActivate(void) {
  ArmMapUnit("world-map",&world_enabled,true,false,NULL,0); LoadArt("world-map"); Register();
}
static void MiniActivate(void) {
  SmModValue value;
  mini_pause=!strcmp(SmModOption(&value,PACKAGE,"minimap","background","live"),"paused");
  mini_width=!strcmp(SmModOption(&value,PACKAGE,"minimap","size","small"),"large") ? 160 : 128;
  static const uint32_t pc[]={0x828b47};
  ArmMapUnit("minimap",&mini_enabled,false,false,pc,mini_pause ? 1 : 0);
  Register();
}
static void Reset(void) {
  ready=failed=area_enabled=world_enabled=mini_enabled=world_open=world_closing=mini_open=mini_pause=registered=false;
  ResetPan(); contrast=extra_scroll=native_scroll=false;
  previous=0; pan_tick=0; zoom=1; free(backdrop); backdrop=NULL; backdrop_count=0; backdrop_width=backdrop_height=0;
  memset(&map_art,0,sizeof(map_art));
  timeline=RtlStateGeneration();
}
SNES_MOD_CONSTRUCTOR(sm_register_map_plugins) {
  snes_mod_register_reset_callback(Reset);
  snes_mod_register_activation_plugin("super-metroid.map-hud.larger-map-scroll",ScrollActivate);
  snes_mod_register_activation_plugin("super-metroid.map-hud.pause-map",AreaActivate);
  snes_mod_register_activation_plugin("super-metroid.map-hud.world-map",WorldActivate);
  snes_mod_register_activation_plugin("super-metroid.map-hud.minimap",MiniActivate);
}
