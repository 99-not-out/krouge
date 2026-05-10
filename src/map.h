#ifndef KROUGE_MAP_H
#define KROUGE_MAP_H

#include "types.h"

void map_generate(Level *lvl);
void map_generate_boss(Level *lvl);   /* hand-laid F10 arena */
void map_mark_walls(Level *lvl);
bool tile_walkable(Tile t);
void room_center(const Room *r, int *cx, int *cy);

#endif
