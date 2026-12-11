/* Original menu sprites and their placement tables, read from the player's
 * Super Metroid cartridge. They form a label layer above cells/doors and
 * below live item/player markers; no donor cartridge is required. */
static unsigned MapWord(SmWorldRead read,void *context,uint32_t at) {
  return read(context,at)|(unsigned)read(context,at+1)<<8;
}
static void MapSprite(Canvas c,SmWorldRead read,void *context,unsigned id,
    int x,int y,unsigned colouring) {
  if (id>0x62) return;
  unsigned map=MapWord(read,context,0x82c569+id*2);
  if (map<0x8000 || map>0xfffd) return;
  unsigned count=MapWord(read,context,0x820000|map);
  if (!count || count>128 || map+2+count*5>0x10000) return;
  for (unsigned i=0;i<count;++i) {
    uint32_t at=0x820000+map+2+i*5;
    unsigned offset=MapWord(read,context,at),attr=(MapWord(read,context,at+3)&0xf1ff)|colouring;
    int dx=(int)(offset&511);if (dx&256) dx-=512;
    int dy=(int8_t)read(context,at+2),size=offset&0x8000 ? 16 : 8;
    for (int py=0;py<size;++py) for (int px=0;px<size;++px) {
      int tx=attr&0x4000 ? size-1-px : px,ty=attr&0x8000 ? size-1-py : py;
      unsigned tile=((((attr&255)/16+ty/8)&15)*16)+(((attr&15)+tx/8)&15);
      if (attr&256) continue; /* These declared menu families use page zero. */
      uint32_t graphics=0xb6c000+tile*32+(ty&7)*2;
      unsigned index=0;
      for (unsigned plane=0;plane<4;++plane)
        index|=((read(context,graphics+(plane/2)*16+plane%2)>>(7-(tx&7)))&1)<<plane;
      if (!index) continue;
      unsigned palette=128+((attr>>9)&7)*16+index;
      unsigned colour=MapWord(read,context,0xb6f000+palette*2);
      unsigned red=colour&31,green=(colour>>5)&31,blue=(colour>>10)&31;
      uint32_t rgb=0xff000000u|((red<<3|red>>2)<<16)|((green<<3|green>>2)<<8)|(blue<<3|blue>>2);
      int left=x+(dx+px)*c.v.cell/8,top=y+(dy+py)*c.v.cell/8;
      int right=x+(dx+px+1)*c.v.cell/8,bottom=y+(dy+py+1)*c.v.cell/8;
      Rect(c,left,top,right-left,bottom-top,rgb);
    }
  }
}
static bool LandmarkPosition(Canvas c,const SmWorld *world,
    const int16_t layout[SM_WORLD_ROOMS][2],unsigned area,int px,int py,int *x,int *y) {
  int gx=px*2,gy=py*2;
  if (c.v.area<0) {
    const SmWorldRoom *owner=SmWorldCellRoom(world,area,px/8,py/8);
    /* A destination name lies beside an elevator, often outside its cell.
     * Attach it to the nearest room in that area's authored map, keeping its
     * original offset when the connected atlas moves that room. */
    if (!owner) {
      unsigned best=~0u;
      for (unsigned i=0;i<world->room_count;++i) {
        const SmWorldRoom *r=&world->rooms[i];if (r->area!=area) continue;
        int dx=px/8-r->x,dy=py/8-r->y;
        if (dx<0) dx=-dx;else if (dx<r->width) dx=0;else dx-=r->width-1;
        if (dy<0) dy=-dy;else if (dy<r->height) dy=0;else dy-=r->height-1;
        if ((unsigned)(dx+dy)<best) { best=(unsigned)(dx+dy);owner=r; }
      }
    }
    if (!owner) return false;
    unsigned i=(unsigned)(owner-world->rooms);
    gx+=(layout[i][0]-owner->x)*16;gy+=(layout[i][1]-owner->y)*16;
  }
  *x=X(c,gx);*y=Y(c,gy);return true;
}
static void LandmarkLabels(Canvas c,const SmWorld *world,
    const int16_t layout[SM_WORLD_ROOMS][2],SmWorldRead read,void *context,const uint8_t *ram) {
  for (unsigned area=0;area<SM_WORLD_AREAS;++area) {
    if (c.v.area>=0 && c.v.area!=(int)area) continue;
    bool map=ram[0xd908+area]!=0 || c.v.reveal;
    unsigned pointer=MapWord(read,context,0x82c7cb+area*2),bosses=ram[0xd828+area];
    if (pointer>=0x8000) for (unsigned i=0;i<8 && pointer+4*i+4<=0x10000;++i) {
      unsigned px=MapWord(read,context,0x820000+pointer+i*4);
      unsigned py=MapWord(read,context,0x820000+pointer+i*4+2);
      if (px==0xffff) break;
      bool defeated=(bosses&1)!=0;bosses>>=1;
      int x,y;
      if (px==0xfffe || (!defeated && !map) ||
          !LandmarkPosition(c,world,layout,area,(int)px,(int)py,&x,&y)) continue;
      MapSprite(c,read,context,9,x,y,defeated ? 0xc00 : 0xe00);
      if (defeated) MapSprite(c,read,context,0x62,x,y,0xe00);
    }
    if (!map) continue;
    pointer=MapWord(read,context,0x82c74d+area*2);
    if (pointer<0x8000) continue;
    for (unsigned i=0;i<16 && pointer+6*i+6<=0x10000;++i) {
      unsigned px=MapWord(read,context,0x820000+pointer+i*6);
      if (px==0xffff) break;
      unsigned py=MapWord(read,context,0x820000+pointer+i*6+2);
      unsigned sprite=MapWord(read,context,0x820000+pointer+i*6+4);
      int x,y;
      if (LandmarkPosition(c,world,layout,area,(int)px,(int)py,&x,&y))
        MapSprite(c,read,context,sprite,x,y,0);
    }
  }
}
