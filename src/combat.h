#ifndef KROUGE_COMBAT_H
#define KROUGE_COMBAT_H

#include "types.h"

void combat_player_hits_mob(Player *p, Mob *m);
void combat_mob_hits_player(Mob *m, Player *p);

/* Apply player's worn armor and subtract dmg from p->hp. Returns the
 * actual damage taken (after armor reduction). */
int  player_take_dmg(Player *p, int dmg);

/* Reflect (thorns) damage from worn armor back at the attacker. Caller
 * should kill the mob if its hp drops <= 0. Returns the damage dealt. */
int  player_thorns_hit(const Player *p, Mob *attacker);

#endif
