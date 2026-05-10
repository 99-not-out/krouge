#ifndef KROUGE_PARAMS_H
#define KROUGE_PARAMS_H

#include "item.h"
#include "mob.h"
#include "types.h"

typedef struct {
    int hp_max;
    int atk;
    int caffeine_max;
} PlayerParams;

typedef struct {
    int  n_mobs_base;        /* mob cap = base + floor */
    int  depth_scale_pct;    /* 100 = baseline; 0 = no per-floor mob scaling */
    bool restore_on_descend; /* full-tooled: HP+caf top up at every descent */
} SpawnParams;

typedef struct {
    int meeting_chance_per_1000;  /* per turn */
    int meeting_min_turns;
    int meeting_max_turns;
    int burnout_turns;
    int burnout_caffeine_after;   /* caffeine restored after burnout ends */
    int caffeine_warn_at;         /* "getting tired" message threshold */
    int caffeine_low_at;          /* "exhausted" threshold */
} StatusParams;

typedef struct {
    PlayerParams player;
    SpawnParams  spawn;
    StatusParams status;
    MobDef       mobs[M_KIND_COUNT];
    ItemDef      items[IT_DEF_COUNT];
} GameParams;

/* The active params, populated by params_apply(). Game code reads from
 * here for everything it doesn't already pick up via MOB_DEFS / ITEM_DEFS
 * (which are a copy of the per-kind tables for fast indexed access). */
extern GameParams g_params;

void params_defaults(GameParams *gp);

/* Copies into g_params, MOB_DEFS, ITEM_DEFS. Safe to call multiple times. */
void params_apply(const GameParams *gp);

/* Parse an INI file and override fields on gp. Returns true on success.
 * Unknown sections / keys are silently ignored so older configs keep
 * working. */
bool params_load(GameParams *gp, const char *path);

/* Resolve "--difficulty <name>" to a path. Looks in ./params/<name>.ini.
 * Returns a static buffer; not thread-safe (we're single-threaded). */
const char *params_difficulty_path(const char *name);

#endif
