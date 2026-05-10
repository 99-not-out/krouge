#ifndef KROUGE_TYPES_H
#define KROUGE_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#define MAP_W 80
#define MAP_H 22
#define MAX_ROOMS 12
#define MAX_MOBS  64
#define MAX_ITEMS 16
#define INV_SLOTS 26

typedef enum {
    T_VOID = 0,
    T_FLOOR,
    T_CORRIDOR,
    T_WALL,
    T_DOOR,
    T_STAIRS_DOWN,
} Tile;

typedef struct {
    int x, y, w, h;
} Room;

typedef enum {
    IT_NONE = 0,
    IT_TERMINAL,
    IT_COFFEE,
    IT_HOODIE,
    IT_ENERGY_DRINK,
    IT_BACKPRESSURE,
    IT_RUNBOOK,
    IT_MUG_SHIELD,
    IT_ENERGY_BAR,
    IT_WHITEBOARD_MARKER,
    IT_PAGER,
    IT_ADR_STACK,
    IT_RUNBOOK_BINDER,
    IT_THROTTLING,
    IT_KILL_9,
    IT_MIGRATION,
    IT_DECLINE_MEETING,
    IT_COMPLIANCE,
    IT_SCHEMA_REGISTRY,
    IT_TIER_STORAGE,
    IT_DEF_COUNT,
} ItemDefId;

typedef enum {
    IK_WEAPON = 0,
    IK_POTION,
    IK_ARMOR,
    IK_KIND_COUNT,
} ItemKind;

typedef struct {
    ItemDefId id;
    int       x, y;
    bool      taken;
} GroundItem;

typedef struct {
    Tile        tiles[MAP_H][MAP_W];
    Room        rooms[MAX_ROOMS];
    int         n_rooms;
    GroundItem  items[MAX_ITEMS];
    int         n_items;
} Level;

typedef enum {
    M_PRODUCER = 0,
    M_CONSUMER,
    M_HOT_PARTITION,
    M_PRODUCT_TEAM,
    M_INCIDENT,
    M_STAKEHOLDER,
    M_REBALANCE_STORM,    /* R: AoE — hits player + adjacent mobs */
    M_ZOOKEEPER,          /* Z: phases through walls */
    M_OOMKILLER,          /* O: instakill on hit */
    M_TECH_DEBT,          /* T: immobile, regens HP */
    M_AUDITOR,            /* A: applies IN_MEETING on hit */
    M_TOPIC_BOSS,         /* *: F10 boss — kill to win */
    M_KIND_COUNT,
} MobKind;

typedef struct {
    MobKind kind;
    char    glyph;
    int     x, y;
    int     hp, hp_max;
    int     atk;         /* copied from def at spawn — depth-scalable */
    bool    alive;
    int     counter;     /* generic per-mob state — lag for c, unanswered for ? */
} Mob;

typedef enum {
    SS_NONE = 0,
    SS_IN_MEETING,
    SS_BURNED_OUT,
    SS_COUNT,
} Status;

typedef struct {
    int       x, y;
    int       hp, hp_max;
    int       atk;        /* base melee damage with bare hands */
    int       tickets;    /* XP equivalent */
    int       floor;
    bool      dead;

    int       caffeine;
    int       caffeine_max;
    Status    status;
    int       status_turns;

    int       lag;          /* per-floor lag counter — drives consumer-lag spawns */
    int       lag_thresh;   /* next threshold at which a "lagged" mob spawns */

    int       runbooks;          /* bitmask of active RunbookFlags */
    bool      first_kill_used;   /* exactly-once flag: redeemed this floor */
    bool      leader_election_used; /* one-shot ressurect for the run */

    ItemDefId inv[INV_SLOTS]; /* IT_NONE = empty slot */
    int       weapon;         /* slot index 0..25, or -1 for bare hands */
    int       armor;          /* slot index 0..25, or -1 for unarmored */
} Player;

#endif
