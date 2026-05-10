#ifndef KROUGE_MOB_H
#define KROUGE_MOB_H

#include "types.h"

typedef enum {
    MF_NONE          = 0,
    MF_IMMOBILE      = 1 << 0,
    MF_BURNS_ADJ     = 1 << 1,
    MF_LAG_ACCUM     = 1 << 2,
    MF_MUTATES       = 1 << 3,
    MF_NOATK         = 1 << 4,
    MF_INVULN        = 1 << 5,
    MF_AOE           = 1 << 6,    /* attack hits player + adjacent mobs */
    MF_PHASING       = 1 << 7,    /* movement ignores walls */
    MF_INSTAKILL     = 1 << 8,    /* attack drops player to 0 HP */
    MF_REGEN         = 1 << 9,    /* heals .regen HP every turn */
    MF_APPLY_MEETING = 1 << 10,   /* attack also locks player in a meeting */
    MF_BOSS          = 1 << 11,   /* kill = win the game; summons minions */
} MobFlags;

typedef struct {
    const char *name;
    char        glyph;
    int         hp;
    int         atk;
    int         dmg_var;
    int         miss_pct;
    int         xp;
    int         flags;
    int         crash_at;
    int         mutate_at;
    MobKind     mutate_to;
    int         regen;            /* HP regenerated per turn (MF_REGEN) */
    int         meeting_turns;    /* MF_APPLY_MEETING: lockout duration */
    int         min_floor;
    int         max_floor;
    int         hp_per_floor;     /* HP added per (floor-1), scaled by mode */
    int         atk_per_floor;    /* atk added per (floor-1), scaled by mode */
} MobDef;

extern MobDef MOB_DEFS[M_KIND_COUNT];

void mob_init(Mob *m, MobKind kind, int x, int y);

/* Like mob_init but bumps hp / atk according to floor depth and the
 * active spawn.depth_scale_pct in g_params. */
void mob_init_at(Mob *m, MobKind kind, int x, int y, int floor);

/* Run one mob's turn (movement, attack, special behaviors). */
void mob_step(Mob *m, Player *p, const Level *lvl, Mob *all, int n_mobs);

#endif
