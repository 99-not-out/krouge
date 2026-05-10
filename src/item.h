#ifndef KROUGE_ITEM_H
#define KROUGE_ITEM_H

#include "types.h"

typedef enum {
    KT_NONE = 0,
    KT_BROKER_RESTART,    /* p, c, H, T — admin's secret weapon */
    KT_PHASING,           /* Z (Migration scroll) */
    KT_APPLY_MEETING,     /* A (Compliance scroll) */
    KT_PRODUCERS,         /* all p (Schema Registry wand) */
    KT_IMMOBILE,          /* H + T (Tier Storage wand) */
} KillTargets;

typedef struct {
    const char *name;
    ItemKind    kind;
    char        glyph;
    int         power;                /* dmg for weapons, HP heal for potions */
    int         caffeine_restore;     /* caffeine gained on quaff */
    int         defense;              /* dmg reduction when worn (armor) */
    int         thorns;               /* dmg reflected to attacker (armor) */
    bool        weapon_aoe;           /* Whiteboard Marker — splashes adjacent */
    bool        auto_revive;          /* Runbook Binder — once-per-life save */
    int         cursed_meeting_chance;/* Pager — adds /1000 per turn worn */
    KillTargets quaff_kills;          /* kind-targeted quaff kills */
    bool        kills_room_on_quaff;  /* Runbook scroll */
    bool        kills_adjacent_on_quaff; /* Throttling */
    bool        kills_one_on_quaff;   /* Kill -9 — instakill nearest non-boss */
    bool        clears_meeting_on_quaff; /* Decline Meeting */
} ItemDef;

/* Populated at startup by params_apply(). Treat as read-only after that. */
extern ItemDef ITEM_DEFS[IT_DEF_COUNT];

#endif
