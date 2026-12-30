/* Follow the live cinematic producers and their actual VRAM/palettes. Only
 * star fields repeat; the station, planet, nebula and ship remain singular. */
static bool cinematic_star_map(unsigned map) {
  return map==0x975e || map==0x979c || map==0x97bc || map==0x97d2;
}
static bool cinematic_asteroid_map(unsigned map) {
  return map==0x909d || map==0x94f7 || map==0x9150 || map==0x90fe;
}
static bool cinematic_space_scene(const uint8_t *ram) {
  /* The flash starts before the first sprite has a map. */
  if (read16(ram,0x998)==30 && read16(ram,0x1f51)==0xbfda) return true;
  for (unsigned i=0;i<16;++i) {
    unsigned map=read16(ram,0x1a5d+i*2);
    if (cinematic_star_map(map) || cinematic_asteroid_map(map) ||
        map==0x9478 || map==0x8fe7 || map==0x93d1) return true;
  }
  return false;
}
static void cinematic_objects(const SmSourceFrame *f,const SmRasterLine *line,
    const SnesRenderRegisters *p,int y,SmViewport view,uint16_t *objects) {
  unsigned state=read16(f->ram,0x998),phase=read16(f->ram,0x1f51);
  if (!view.extra || (state!=30 && state!=34 && state!=37)) return;
  uint16_t scenery[SM_MAX_WIDTH]={0};
  const uint8_t *ram=f->object_state_valid && read16(f->object_ram,0x998)==state &&
      read16(f->object_ram,0x1f51)==phase ? f->object_ram : f->ram;
  for (unsigned i=0;i<16;++i) {
    unsigned map=read16(ram,0x1a5d+i*2);
    bool stars=cinematic_star_map(map) || map==0x9478;
    bool nebula=map==0x8fe7 || map==0x93d1;
    bool asteroids=cinematic_asteroid_map(map);
    if (!stars && !nebula && !asteroids) continue;
    uint16_t producer[SM_MAX_WIDTH]={0};
    int x=(int16_t)read16(ram,0x1a7d+i*2)-(int16_t)read16(ram,0x911);
    int sy=(int16_t)read16(ram,0x1a9d+i*2)-(int16_t)read16(ram,0x915);
    unsigned palette=read16(ram,0x1abd+i*2);
    if (stars || nebula) {
      /* On approach to Ceres, $9478 and the nebula are different halves
       * of a single field, 256 pixels apart. Repeating each half every
       * 256 draws the wrong stars just before they cross the native edge.
       * The later escape and Zebes shots have a single 256-pixel field. */
      int period=state==30 && (nebula || map==0x9478) ? 512 : 256;
      for (int repeat=-(view.extra/256+2);repeat<=view.extra/256+2;++repeat)
        enemy_map_tile_range_pixels(line,p,0x8c,map,x+repeat*period,sy,palette,0,y,view,producer,false,NULL,
            nebula ? 0x1e8 : 0,nebula ? 0x1ec : 511);
      if (nebula)
        enemy_map_pixels(line,p,0x8c,map,x,sy,palette,0,y,view,producer,false,NULL);
    } else {
      /* These three asteroid producers wrap their X positions at $200.
       * Rebuild their signed pieces instead of interpreting hidden OAM as
       * new objects. This continues each real rock beyond the native edge. */
      for (int wrap=-(view.extra/512+2);wrap<=view.extra/512+2;++wrap)
        enemy_map_pixels(line,p,0x8c,map,x+wrap*512,sy,palette,0,y,view,producer,false,NULL);
    }
    /* Preserve OBJ priority between producers before composing the field.
     * Later low-depth stars must not erase a recovered foreground rock. */
    for (int sx=0;sx<view.width;++sx)
      if (producer[sx] && (producer[sx]>>12)>=(scenery[sx]>>12)) scenery[sx]=producer[sx];
  }
  for (int x=0;x<view.width;++x)
    if (scenery[x] && (!objects[x] || (scenery[x]>>12)>(objects[x]>>12))) objects[x]=scenery[x];
}
/* A second depth plane supplies the empty sky behind the evacuation
 * and approach. Only small stars from the scene's own active maps belong
 * here. No palette-zero tests on the finished image: even a black pixel
 * of the planet or ship must occlude this layer. */
static void cinematic_sky(const SmSourceFrame *f,const SmRasterLine *line,
    const SnesRenderRegisters *p,int y,SmViewport view,uint16_t *sky) {
  unsigned phase=read16(f->ram,0x1f51);
  bool station=phase>=0xc2e4 && phase<=0xc627;
  bool planet=phase==0xa38f || (phase>=0xc9f9 && phase<=0xcade);
  if (!station && !planet) return;
  for (unsigned i=0;i<16;++i) {
    unsigned map=read16(f->ram,0x1a5d+2*i);
    if (station ? (map!=0x8fe7 && map!=0x93d1) : !cinematic_star_map(map)) continue;
    int ox=(int16_t)read16(f->ram,0x1a7d+2*i)-(int16_t)read16(f->ram,0x911)+61;
    int oy=(int16_t)read16(f->ram,0x1a9d+2*i)-(int16_t)read16(f->ram,0x915);
    unsigned palette=read16(f->ram,0x1abd+2*i);
    for (int x=ox%256-256-view.extra/256*256;x<view.width+256;x+=256)
      enemy_map_tile_range_pixels(line,p,0x8c,map,x,oy+(station ? 31 : 94),palette,0,
          y,view,sky,true,NULL,station ? 0x1e8 : 8,station ? 0x1ec : 9);
  }
}
static void cinematic_picture_sides(uint32_t *row,const uint8_t *ram,SmViewport view) {
  unsigned phase=read16(ram,0x1f51);
  if (read16(ram,0x998)!=34 || (phase!=0xc79c && phase!=0xc7ca)) return;
  /* This picture has 48 star-only columns at either side of Zebes. Alternate
   * the two strips so the planet in the middle is never repeated. Copying
   * native pixels also retains the exact palette fade and mosaic phase. */
  for (int x=-view.extra;x<256+view.extra;++x) {
    if (x>=0 && x<256) continue;
    int at=x>=256 ? (x-256)%96 : ((x%96)+96)%96;
    int source=at<48 ? at : 208+at-48;
    row[x+view.extra]=row[source+view.extra];
  }
}
/* Keep all interactive content on its original pixel grid. Only extend
 * the menu star field and the map backdrop.
 * Using the live row keeps title flicker and palette fades in phase. */
static void menu_sides(uint32_t *row,SmViewport view,const uint8_t *ram,int y,
                       const SnesRenderRegisters *p) {
  unsigned state=read16(ram,0x998);
  if (!view.extra || state<2 || state>5 || (p->inidisp&128) || !(p->inidisp&15)) return;
  bool planet=state==5 && !read16(ram,0x79b);
  const uint32_t *center=row+view.extra;
  for (int side=0;side<2;++side) {
    for (int i=0;i<view.extra;++i) {
      int x=side ? view.extra+256+i : view.extra-1-i;
      if (planet) {
        /* Follow the moving, clipped hex cells through the map zoom.
         * The first room is loaded before the area panel appears. Do
         * not mirror that panel's border, map icons or cursor. */
        int col=i%32;
        if (col>=16) col=31-col;
        uint32_t edge=center[side ? 255-col : col];
        /* Only dark terrain touches the edge. Never continue the
         * bright area labels, moving cursor or the file-map frame. */
        if ((edge&0xffffffu) && y>=24 && !(edge&0x808080u)) {
          row[x]=edge;
          continue;
        }
      }
      /* Fixed coordinates keep stars stationary during window resizing.
       * Sparse violet glints accompany the planet without duplicating
       * the file cursor, text or planet itself. */
      unsigned seed=(unsigned)(i+1+side*521)*0x9e3779b9u+(unsigned)y*0x85ebca6bu;
      seed=(seed^(seed>>16))*0x7feb352du;
      seed^=seed>>15;
      if (seed&1023) continue;
      unsigned intensity=(49+16*((seed>>12)&3))*(p->inidisp&15)/15;
      row[x]=(intensity<<16)|intensity;
    }
  }
}
static bool scenery_native_frame(const uint8_t *ram) {
  /* Flashbacks have staged actors just offscreen. The Ceres encounter is a
   * composed reveal; save rooms and ordinary small rooms retain widescreen. */
  return (read16(ram,0x998)==30 && !cinematic_space_scene(ram)) ||
      (SmRoomIs(read16(ram,0x79b),SM_ROLE_CERES_LAB) && read16(ram,0x93f)<2 && foreground_room_visible(ram));
}
static void scenery_frame_row(uint32_t *row,SmViewport view) {
  memset(row,0,(size_t)view.extra*sizeof(*row));
  memset(row+view.extra+256,0,(size_t)view.extra*sizeof(*row));
}
