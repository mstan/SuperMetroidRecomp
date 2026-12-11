/* The four authored Zebes star spritemaps contain stars alone. Repeat their
 * full 320-pixel field, not the planet, nebula, station or finished frame. */
static uint16_t cinematic_star_vram[0x8000];
static bool cinematic_star_graphics(void) {
  if (cinematic_star_source==renderer_rom && renderer_rom) return true;
  uint8_t graphics[0x4000];
  size_t n=SmWorldUnpack(scenery_rom_byte,NULL,0x96ec76,graphics,sizeof(graphics));
  if (n!=sizeof(graphics)) return false;
  memset(cinematic_star_vram,0,sizeof(cinematic_star_vram));
  for (unsigned i=0;i<n/2;++i) cinematic_star_vram[0x6000+i]=read16(graphics,i*2);
  cinematic_star_source=renderer_rom;
  return true;
}
static bool cinematic_star_map(unsigned map) {
  return map==0x975e || map==0x979c || map==0x97bc || map==0x97d2;
}
static void cinematic_stars(const SmSourceFrame *f,const SmRasterLine *line,
    const SnesRenderRegisters *p,int y,SmViewport view,uint16_t *objects) {
  unsigned state=read16(f->ram,0x998),phase=read16(f->ram,0x1f51);
  if (!view.extra || (state!=34 && state!=37)) return;
  bool station=phase>=0xc2e4 && phase<=0xc627;
  uint16_t stars[SM_MAX_WIDTH]={0};
  SmRasterLine source=*line;SnesRenderRegisters registers=*p;
  if (station) {
    if (!cinematic_star_graphics()) return;
    source.vram=cinematic_star_vram;registers.obsel=3;
    const unsigned maps[]={0x975e,0x979c,0x97bc,0x97d2};
    /* Follow the station shot's native quarter-pixel drift, at background
     * depth. The station and vortex remain entirely in their native layers. */
    int dx=(int16_t)read16(f->ram,0x1993)/4,dy=(int16_t)read16(f->ram,0x1997)/4;
    for (unsigned i=0;i<4;++i)
      for (int repeat=-(view.extra/320+2);repeat<=view.extra/320+2;++repeat)
        for (int down=-1;down<=1;++down)
          enemy_map_pixels(&source,&registers,0x8c,maps[i],48+(int)(i&1)*160+repeat*320+dx,
              47+(int)(i>>1)*160+down*320+dy,0x800,0,y,view,stars,false,NULL);
  } else {
    /* Read only the displayed star producers; never reinterpret cinematic
     * RAM as gameplay actors or duplicate an unrecognized sprite object. */
    const uint8_t *ram=f->object_state_valid && read16(f->object_ram,0x998)==state ? f->object_ram : f->ram;
    for (unsigned i=0;i<16;++i) {
      unsigned map=read16(ram,0x1a5d+i*2);
      if (!cinematic_star_map(map)) continue;
      int x=(int16_t)read16(ram,0x1a7d+i*2)-(int16_t)read16(ram,0x911);
      int sy=(int16_t)read16(ram,0x1a9d+i*2)-(int16_t)read16(ram,0x915);
      unsigned palette=read16(ram,0x1abd+i*2);
      for (int repeat=-(view.extra/320+2);repeat<=view.extra/320+2;++repeat)
        enemy_map_pixels(line,p,0x8c,map,x+repeat*320,sy,palette,0,y,view,stars,false,NULL);
    }
  }
  for (int x=0;x<view.width;++x) if (!objects[x] && stars[x]) objects[x]=stars[x];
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
static bool scenery_native_frame(const uint8_t *ram) {
  /* Flashbacks have staged actors just offscreen. The Ceres encounter is a
   * composed reveal; save rooms and ordinary small rooms retain widescreen. */
  return read16(ram,0x998)==30 ||
      (read16(ram,0x79b)==0xe0b5 && foreground_room_visible(ram));
}
static void scenery_frame_row(uint32_t *row,SmViewport view) {
  memset(row,0,(size_t)view.extra*sizeof(*row));
  memset(row+view.extra+256,0,(size_t)view.extra*sizeof(*row));
}
