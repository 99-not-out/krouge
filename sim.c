/* krouge — game-faithful balance simulator
 *
 * The sim now uses the *real* combat and mob_step code from combat.c /
 * mob.c, so any change to mob behavior (new flag, new mob kind, new
 * mutation) is reflected automatically. Player-side stats (HP, atk)
 * remain overridable via CLI for "what if" tuning. Per-mob stats and
 * miss / variance numbers are read from MOB_DEFS — to tune those, edit
 * mob.c and rerun.
 *
 * Modes:
 *   --analytical-only : scripted 1v1 + 1v2 sequential encounters with
 *                       producers (legacy sanity check)
 *   --full-only       : real BSP map, real mob.c chase + flag behaviors,
 *                       heuristic AI plays to death-or-clear
 *   default           : run the full block at floors 1, 3, 5, 7 to
 *                       expose the difficulty curve.
 */

#include "src/combat.h"
#include "src/item.h"
#include "src/log.h"
#include "src/map.h"
#include "src/mob.h"
#include "src/params.h"
#include "src/rng.h"
#include "src/types.h"

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Sim parameters (player overrides; mob/item stats come from defs)   */
/* ------------------------------------------------------------------ */

typedef struct {
    int  player_hp_override;     /* 0 = use g_params */
    int  player_atk_override;

    bool ai_retreat_when_surrounded;
    bool ai_avoid_hot_partition;

    int  n_games;
    int  turn_limit;
    int  analytical_runs;

    int  fixed_floor;
    bool run_analytical;
    bool run_full;

    const char *debug_log_path;   /* --debug-log <path>: trace every event */
} SimParams;

static SimParams default_params(void) {
    SimParams sp;
    sp.player_hp_override  = 0;
    sp.player_atk_override = 0;
    sp.ai_retreat_when_surrounded = true;
    sp.ai_avoid_hot_partition     = true;
    sp.n_games          = 2000;
    sp.turn_limit       = 600;
    sp.analytical_runs  = 10000;
    sp.fixed_floor      = 0;
    sp.run_analytical   = false;
    sp.run_full         = true;
    sp.debug_log_path   = NULL;
    return sp;
}

/* Refresh the trace context with the player's live stats. Called at
 * the top of each turn so subsequent log_push lines (mob/dev/sys) are
 * tagged with current HP / caffeine / lag. */
static void trace_ctx_update(uint64_t seed, const Player *p, int floor, int turn) {
    char buf[160];
    snprintf(buf, sizeof(buf),
             "s=%llu f=%d t=%d hp=%d/%d caf=%d lag=%d",
             (unsigned long long)seed, floor, turn,
             p->hp, p->hp_max, p->caffeine, p->lag);
    log_set_trace_context(buf);
}

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static int chebyshev(int x1, int y1, int x2, int y2) {
    int dx = x1 - x2, dy = y1 - y2;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    return dx > dy ? dx : dy;
}

static int cmp_int(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static void start_player(Player *p, bool terminal) {
    memset(p, 0, sizeof(*p));
    p->hp_max       = g_params.player.hp_max;
    p->hp           = g_params.player.hp_max;
    p->atk          = g_params.player.atk;
    p->caffeine_max = g_params.player.caffeine_max;
    p->caffeine     = g_params.player.caffeine_max;
    p->status       = SS_NONE;
    p->weapon       = -1;
    p->armor        = -1;
    if (terminal) {
        p->inv[0] = IT_TERMINAL;
        p->weapon = 0;
    }
}

/* ------------------------------------------------------------------ */
/*  Analytical scenarios (producers only — sanity check)               */
/* ------------------------------------------------------------------ */

typedef struct {
    int         n_encounters;
    int         mobs_per_encounter;
    bool        terminal;
    bool        coffee;
    const char *label;
} AnalyticScenario;

typedef struct { int killed, hp_end; bool survived; } EncResult;

static EncResult run_encounters(const AnalyticScenario *sc, const SimParams *sp) {
    (void)sp;
    Player p;
    start_player(&p, sc->terminal);
    bool coffee_left = sc->coffee;
    int  killed = 0;

    for (int e = 0; e < sc->n_encounters && !p.dead; e++) {
        Mob mobs[2];
        int n = sc->mobs_per_encounter;
        if (n > 2) n = 2;
        for (int j = 0; j < n; j++) mob_init(&mobs[j], M_PRODUCER, 0, 0);

        while (!p.dead) {
            int target = -1;
            for (int j = 0; j < n; j++)
                if (mobs[j].alive) { target = j; break; }
            if (target < 0) break;

            int hp_before = mobs[target].hp;
            combat_player_hits_mob(&p, &mobs[target]);
            if (mobs[target].hp < hp_before && !mobs[target].alive) killed++;

            for (int j = 0; j < n; j++) {
                if (p.dead) break;
                if (mobs[j].alive) combat_mob_hits_player(&mobs[j], &p);
            }
        }
        if (coffee_left && !p.dead && p.hp <= 5) {
            int g = ITEM_DEFS[IT_COFFEE].power;
            p.hp += g;
            if (p.hp > p.hp_max) p.hp = p.hp_max;
            coffee_left = false;
        }
    }
    EncResult r = { killed, p.dead ? 0 : p.hp, !p.dead };
    return r;
}

static void run_analytic_block(const SimParams *sp) {
    int n = sp->analytical_runs;
    AnalyticScenario scenarios[] = {
        { 6,  1, false, false, "1v1  6 prods   bare hands"        },
        { 6,  1, true,  false, "1v1  6 prods   terminal"          },
        { 6,  1, true,  true,  "1v1  6 prods   terminal + coffee" },
        { 3,  2, false, false, "1v2  3 fights  bare hands"        },
        { 3,  2, true,  false, "1v2  3 fights  terminal"          },
        { 3,  2, true,  true,  "1v2  3 fights  term + coffee"     },
    };
    int ns = (int)(sizeof(scenarios) / sizeof(scenarios[0]));

    printf("\n== analytical (producer-only) — %d runs each ==\n", n);
    for (int i = 0; i < ns; i++) {
        int *kills = calloc((size_t)n, sizeof(int));
        int *hps   = calloc((size_t)n, sizeof(int));
        long total_k = 0, total_h = 0;
        int  surv = 0;
        for (int r = 0; r < n; r++) {
            EncResult e = run_encounters(&scenarios[i], sp);
            kills[r] = e.killed;  hps[r] = e.hp_end;
            total_k += e.killed;  total_h += e.hp_end;
            if (e.survived) surv++;
        }
        qsort(kills, (size_t)n, sizeof(int), cmp_int);
        qsort(hps,   (size_t)n, sizeof(int), cmp_int);
        printf("  %-36s  kills %4.1f [%2d..%2d]  hp %4.1f [%2d..%2d]  win %5.1f%%\n",
               scenarios[i].label,
               (double)total_k / n, kills[n*5/100], kills[n*95/100],
               (double)total_h / n, hps[n*5/100],   hps[n*95/100],
               100.0 * surv / n);
        free(kills);  free(hps);
    }
}

/* ------------------------------------------------------------------ */
/*  Full game — real BSP map, real mob_step, heuristic player AI       */
/* ------------------------------------------------------------------ */

static int g_dist[MAP_H][MAP_W];

static void bfs(int sx, int sy, const Level *lvl) {
    for (int y = 0; y < MAP_H; y++)
        for (int x = 0; x < MAP_W; x++) g_dist[y][x] = -1;

    if (sx < 0 || sx >= MAP_W || sy < 0 || sy >= MAP_H) return;
    if (!tile_walkable(lvl->tiles[sy][sx])) return;

    static int qx[MAP_H * MAP_W];
    static int qy[MAP_H * MAP_W];
    int head = 0, tail = 0;
    g_dist[sy][sx] = 0;
    qx[tail] = sx; qy[tail++] = sy;
    static const int DX[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
    static const int DY[8] = { 0, 0,-1, 1, -1,-1,  1, 1};
    while (head < tail) {
        int x = qx[head], y = qy[head]; head++;
        for (int i = 0; i < 8; i++) {
            int nx = x + DX[i], ny = y + DY[i];
            if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
            if (g_dist[ny][nx] != -1) continue;
            if (!tile_walkable(lvl->tiles[ny][nx])) continue;
            g_dist[ny][nx] = g_dist[y][x] + 1;
            qx[tail] = nx; qy[tail++] = ny;
        }
    }
}

static int find_mob_at(const Mob *mobs, int n, int x, int y) {
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        if (mobs[i].x == x && mobs[i].y == y) return i;
    }
    return -1;
}

static int find_item_at(const Level *lvl, int x, int y) {
    for (int i = 0; i < lvl->n_items; i++) {
        if (lvl->items[i].taken) continue;
        if (lvl->items[i].x == x && lvl->items[i].y == y) return i;
    }
    return -1;
}

static int free_inv_slot(const Player *p) {
    for (int i = 0; i < INV_SLOTS; i++)
        if (p->inv[i] == IT_NONE) return i;
    return -1;
}

/* Spawn rules — must match main.c's spawn_items / spawn_mobs. */
static void sim_spawn_items(Level *lvl) {
    if (lvl->n_rooms < 2) return;
    static const ItemDefId staples[] = { IT_TERMINAL, IT_COFFEE, IT_HOODIE };
    static const ItemDefId bonus[]   = {
        IT_ENERGY_DRINK,    IT_BACKPRESSURE,   IT_RUNBOOK,
        IT_MUG_SHIELD,      IT_ENERGY_BAR,     IT_COFFEE,
        IT_HOODIE,          IT_WHITEBOARD_MARKER, IT_PAGER,
        IT_ADR_STACK,       IT_RUNBOOK_BINDER, IT_THROTTLING,
        IT_KILL_9,          IT_COFFEE,
        IT_MIGRATION,       IT_DECLINE_MEETING, IT_COMPLIANCE,
        IT_SCHEMA_REGISTRY, IT_TIER_STORAGE,
    };
    int n_staples = (int)(sizeof(staples) / sizeof(staples[0]));
    int n_bonus   = (int)(sizeof(bonus)   / sizeof(bonus[0]));
    for (int k = 0; k < n_staples && lvl->n_items < MAX_ITEMS; k++) {
        int idx = 1 + rng_range(lvl->n_rooms - 1);
        const Room *r = &lvl->rooms[idx];
        GroundItem *gi = &lvl->items[lvl->n_items++];
        gi->id = staples[k];
        gi->x = r->x + rng_range(r->w);
        gi->y = r->y + rng_range(r->h);
        gi->taken = false;
    }
    for (int b = 0; b < 2 && lvl->n_items < MAX_ITEMS; b++) {
        int idx = 1 + rng_range(lvl->n_rooms - 1);
        const Room *r = &lvl->rooms[idx];
        GroundItem *gi = &lvl->items[lvl->n_items++];
        gi->id = bonus[rng_range(n_bonus)];
        gi->x = r->x + rng_range(r->w);
        gi->y = r->y + rng_range(r->h);
        gi->taken = false;
    }
}

/* F10 boss arena — must mirror main.c's spawn_boss_arena. */
static int sim_spawn_boss_arena(const Level *lvl, Mob *mobs) {
    const Room *r = &lvl->rooms[0];
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    int n = 0;
    mob_init_at(&mobs[n++], M_TOPIC_BOSS, cx, cy, 10);
    int seeds[4][2] = {
        { r->x + 3,         r->y + 2 },
        { r->x + r->w - 4,  r->y + 2 },
        { r->x + 3,         r->y + r->h - 3 },
        { r->x + r->w - 4,  r->y + r->h - 3 },
    };
    static const MobKind ks[4] = { M_CONSUMER, M_PRODUCER, M_CONSUMER, M_PRODUCER };
    for (int i = 0; i < 4 && n < MAX_MOBS; i++) {
        mob_init_at(&mobs[n++], ks[i], seeds[i][0], seeds[i][1], 10);
    }
    while (n < 16 && n < MAX_MOBS) {
        mobs[n].alive = false;
        n++;
    }
    return n;
}

static int sim_spawn_mobs(const Level *lvl, Mob *mobs, int floor) {
    int cap = g_params.spawn.n_mobs_base + floor;
    if (cap > MAX_MOBS) cap = MAX_MOBS;
    MobKind eligible[M_KIND_COUNT];
    int n_elig = 0;
    for (int k = 0; k < M_KIND_COUNT; k++) {
        const MobDef *d = &MOB_DEFS[k];
        if (d->min_floor == 0) continue;
        if (floor < d->min_floor || floor > d->max_floor) continue;
        eligible[n_elig++] = (MobKind)k;
    }
    if (n_elig == 0) return 0;
    int n = 0;
    for (int i = 1; i < lvl->n_rooms && n < cap; i++) {
        const Room *r = &lvl->rooms[i];
        int cx, cy;
        room_center(r, &cx, &cy);
        MobKind k = eligible[rng_range(n_elig)];
        mob_init_at(&mobs[n++], k, cx, cy, floor);
    }
    return n;
}

/* ------------------------------------------------------------------ */
/*  Player AI                                                          */
/* ------------------------------------------------------------------ */

static int target_priority(MobKind k) {
    /* Lower = attack first. */
    switch (k) {
        case M_TOPIC_BOSS:      return 0;  /* victory condition */
        case M_PRODUCT_TEAM:    return 0;  /* kill before mutation */
        case M_AUDITOR:         return 0;  /* meeting-locks are awful */
        case M_INCIDENT:        return 1;
        case M_REBALANCE_STORM: return 1;  /* AoE — kill quick */
        case M_PRODUCER:        return 2;
        case M_CONSUMER:        return 2;
        case M_ZOOKEEPER:       return 2;
        case M_STAKEHOLDER:     return 5;
        case M_TECH_DEBT:       return 90; /* unkillable in practice (regens) */
        case M_HOT_PARTITION:   return 99; /* never engage in melee */
        case M_OOMKILLER:       return 99; /* one-shots; always avoid */
        default:                return 4;
    }
}

static int count_adjacent_mobs(const Player *p, const Mob *mobs, int n) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        if (chebyshev(p->x, p->y, mobs[i].x, mobs[i].y) == 1) c++;
    }
    return c;
}

static int find_adjacent_mob(const Player *p, const Mob *mobs, int n) {
    /* Choose adjacent target by priority then proximity. */
    int best = -1, best_pri = INT_MAX;
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        if (chebyshev(p->x, p->y, mobs[i].x, mobs[i].y) != 1) continue;
        int pri = target_priority(mobs[i].kind);
        if (pri < best_pri) { best_pri = pri; best = i; }
    }
    return best;
}

static bool any_adjacent_kind(const Player *p, const Mob *mobs, int n, MobKind k) {
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        if (mobs[i].kind != k) continue;
        if (chebyshev(p->x, p->y, mobs[i].x, mobs[i].y) == 1) return true;
    }
    return false;
}

static bool ai_retreat(Player *p, const Level *lvl, const Mob *mobs, int n) {
    int best_score = -1, best_nx = p->x, best_ny = p->y;
    static const int DX[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
    static const int DY[8] = { 0, 0,-1, 1, -1,-1,  1, 1};
    for (int i = 0; i < 8; i++) {
        int nx = p->x + DX[i], ny = p->y + DY[i];
        if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
        if (!tile_walkable(lvl->tiles[ny][nx])) continue;
        if (find_mob_at(mobs, n, nx, ny) >= 0) continue;
        int min_d = INT_MAX;
        for (int j = 0; j < n; j++) {
            if (!mobs[j].alive) continue;
            int d = chebyshev(nx, ny, mobs[j].x, mobs[j].y);
            if (d < min_d) min_d = d;
        }
        if (min_d == INT_MAX) min_d = 99;
        if (min_d > best_score) { best_score = min_d; best_nx = nx; best_ny = ny; }
    }
    if (best_nx == p->x && best_ny == p->y) return false;
    p->x = best_nx; p->y = best_ny;
    return true;
}

static bool tile_in_danger_zone(int x, int y, const Mob *mobs, int n) {
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        switch (mobs[i].kind) {
            case M_HOT_PARTITION:
            case M_OOMKILLER:
            case M_REBALANCE_STORM:
            case M_AUDITOR:
                if (chebyshev(x, y, mobs[i].x, mobs[i].y) <= 1) return true;
                break;
            default: break;
        }
    }
    return false;
}

static bool ai_step_toward(Player *p, int tx, int ty, const Level *lvl,
                           const Mob *mobs, int n) {
    bfs(tx, ty, lvl);
    if (g_dist[p->y][p->x] == -1) return false;

    static const int DX[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
    static const int DY[8] = { 0, 0,-1, 1, -1,-1,  1, 1};

    /* Two-pass: prefer steps that don't enter a danger zone. Fall back
     * to allowing danger only if no safe step makes progress. */
    for (int pass = 0; pass < 2; pass++) {
        int best_d = g_dist[p->y][p->x];
        int best_nx = p->x, best_ny = p->y;
        for (int i = 0; i < 8; i++) {
            int nx = p->x + DX[i], ny = p->y + DY[i];
            if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
            if (!tile_walkable(lvl->tiles[ny][nx])) continue;
            int mi = find_mob_at(mobs, n, nx, ny);
            if (mi >= 0 && (mobs[mi].x != tx || mobs[mi].y != ty)) continue;
            int d = g_dist[ny][nx];
            if (d == -1) continue;
            if (pass == 0 && tile_in_danger_zone(nx, ny, mobs, n)) continue;
            if (d < best_d) { best_d = d; best_nx = nx; best_ny = ny; }
        }
        if (best_nx != p->x || best_ny != p->y) {
            p->x = best_nx; p->y = best_ny;
            return true;
        }
    }
    return false;
}

static bool ai_pick_target(const Player *p, const Level *lvl, const Mob *mobs,
                           int n, int *tx, int *ty, const SimParams *sp,
                           bool rush_stairs) {
    /* Rush mode: idle guard tripped. Skip item gathering and threat-close
     * gating and go straight at the stairs (or boss on F10). */
    if (rush_stairs) {
        for (int i = 0; i < n; i++) {
            if (!mobs[i].alive) continue;
            if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) {
                *tx = mobs[i].x; *ty = mobs[i].y;
                return true;
            }
        }
        for (int y = 0; y < MAP_H; y++) {
            for (int x = 0; x < MAP_W; x++) {
                if (lvl->tiles[y][x] == T_STAIRS_DOWN) {
                    *tx = x; *ty = y;
                    return true;
                }
            }
        }
        /* No stairs found (shouldn't happen on non-boss floors). Fall
         * through to the normal target picker so the AI still picks
         * something instead of idling. */
    }

    /* 1. Items first — gear up. */
    int best_d = INT_MAX, bx = -1, by = -1;
    for (int i = 0; i < lvl->n_items; i++) {
        if (lvl->items[i].taken) continue;
        int d = chebyshev(p->x, p->y, lvl->items[i].x, lvl->items[i].y);
        if (d < best_d) { best_d = d; bx = lvl->items[i].x; by = lvl->items[i].y; }
    }
    if (bx >= 0) { *tx = bx; *ty = by; return true; }

    /* 2. Boss takes precedence (F10) — it's the only path to victory. */
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) {
            *tx = mobs[i].x; *ty = mobs[i].y;
            return true;
        }
    }

    /* 3. Stairs down — but only if the local area is clear. If a real
     *    threat is within sight (≤4 tiles), kill it first; otherwise the
     *    AI rushes the stairs into a converging swarm. */
    bool threat_close = false;
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        MobKind mk = mobs[i].kind;
        if (mk == M_HOT_PARTITION || mk == M_TECH_DEBT || mk == M_OOMKILLER)
            continue;       /* avoidance handled elsewhere */
        if (mk == M_STAKEHOLDER)
            continue;       /* harmless, ignore for descend gating */
        int d = chebyshev(p->x, p->y, mobs[i].x, mobs[i].y);
        if (d <= 4) { threat_close = true; break; }
    }
    if (!threat_close) {
        for (int y = 0; y < MAP_H; y++) {
            for (int x = 0; x < MAP_W; x++) {
                if (lvl->tiles[y][x] == T_STAIRS_DOWN) {
                    *tx = x; *ty = y;
                    return true;
                }
            }
        }
    }

    /* 4. Otherwise, the nearest non-skipped mob. Used when no stairs are
     *    visible (mostly the boss floor when boss is already dead). */
    int best_pri = INT_MAX; best_d = INT_MAX;
    for (int i = 0; i < n; i++) {
        if (!mobs[i].alive) continue;
        MobKind mk = mobs[i].kind;
        if (sp->ai_avoid_hot_partition && mk == M_HOT_PARTITION) continue;
        if (mk == M_OOMKILLER || mk == M_TECH_DEBT) continue;
        int pri = target_priority(mk);
        int d = chebyshev(p->x, p->y, mobs[i].x, mobs[i].y);
        if (pri < best_pri || (pri == best_pri && d < best_d)) {
            best_pri = pri; best_d = d;
            bx = mobs[i].x; by = mobs[i].y;
        }
    }
    if (bx >= 0) { *tx = bx; *ty = by; return true; }
    return false;
}

typedef struct {
    int  kills;
    int  items_picked;
    int  coffee_used;
    int  hp_low_water;
    int  idle_turns;       /* turns since the last pickup / quaff / kill */
} AiStats;

/* Idle-guard thresholds. After IDLE_RUSH_STAIRS turns of nothing useful,
 * skip items and threat-close gating and walk straight at the stairs.
 * After IDLE_DESPERATE, also enter danger zones to break out of pathing
 * locks (e.g. a Tech Debt parked on the only corridor to the stairs). */
#define IDLE_RUSH_STAIRS  60
#define IDLE_DESPERATE   150

static void ai_act(Player *p, Level *lvl, Mob *mobs, int n_mobs,
                   AiStats *st, const SimParams *sp) {
    if (p->hp < st->hp_low_water) st->hp_low_water = p->hp;
    /* Track real-action progress. Reset by any kill / pickup / quaff
     * inside this function; pre-incremented so every entry counts
     * toward the idle horizon. */
    int kills_before = st->kills;
    int items_before = st->items_picked;
    int coffee_before = st->coffee_used;
    st->idle_turns++;

    bool rush_stairs = (st->idle_turns >= IDLE_RUSH_STAIRS);
    if (st->idle_turns == IDLE_RUSH_STAIRS)
        log_push("sys", "(sim) idle guard: rushing stairs");
    if (st->idle_turns == IDLE_DESPERATE)
        log_push("sys", "(sim) idle guard: desperate (allow danger)");

    /* 1a-zero. Runbook: pop it when we're low and surrounded — emergency
     * room-clear. */
    if (p->hp <= p->hp_max / 2 && count_adjacent_mobs(p, mobs, n_mobs) >= 2) {
        for (int s = 0; s < INV_SLOTS; s++) {
            if (p->inv[s] == IT_NONE) continue;
            if (!ITEM_DEFS[p->inv[s]].kills_room_on_quaff) continue;
            for (int i = 0; i < n_mobs; i++) {
                if (mobs[i].alive && !(MOB_DEFS[mobs[i].kind].flags & MF_BOSS))
                    mobs[i].alive = false;
            }
            p->inv[s] = IT_NONE;
            st->coffee_used++;
            goto end;
        }
    }

    /* 1a. Broker-restart and friends: if there's a qualifying threat
     *     nearby and we have a kind-killer item, use it. */
    int threats_close = 0;
    for (int i = 0; i < n_mobs; i++) {
        if (!mobs[i].alive) continue;
        int kf = MOB_DEFS[mobs[i].kind].flags;
        if (kf & (MF_IMMOBILE | MF_PHASING | MF_APPLY_MEETING))
            if (chebyshev(p->x, p->y, mobs[i].x, mobs[i].y) <= 5)
                threats_close++;
    }
    if (threats_close >= 1) {
        for (int s = 0; s < INV_SLOTS; s++) {
            if (p->inv[s] == IT_NONE) continue;
            const ItemDef *d = &ITEM_DEFS[p->inv[s]];
            if (d->quaff_kills == KT_NONE) continue;
            /* Apply the same kill logic as main.c try_quaff. */
            for (int i = 0; i < n_mobs; i++) {
                if (!mobs[i].alive) continue;
                if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) continue;
                int kf = MOB_DEFS[mobs[i].kind].flags;
                bool match = false;
                switch (d->quaff_kills) {
                    case KT_BROKER_RESTART:
                        match = (mobs[i].kind == M_PRODUCER
                              || mobs[i].kind == M_CONSUMER
                              || (kf & MF_IMMOBILE));
                        break;
                    case KT_PHASING:       match = (kf & MF_PHASING);       break;
                    case KT_APPLY_MEETING: match = (kf & MF_APPLY_MEETING); break;
                    case KT_PRODUCERS:     match = (mobs[i].kind == M_PRODUCER); break;
                    case KT_IMMOBILE:      match = (kf & MF_IMMOBILE);      break;
                    case KT_NONE: break;
                }
                if (match) mobs[i].alive = false;
            }
            log_push("dev", "(sim) quaff %s (kill-kind)", d->name);
            p->inv[s] = IT_NONE;
            st->coffee_used++;
            goto end;
        }
    }

    /* 1b. HP / caffeine restore. Prefer the potion that addresses what we
     *     need: HP-low → power; caffeine-low → caffeine_restore. Skip
     *     kind-killer items (saved for emergencies above). */
    bool hp_low  = p->hp <= p->hp_max / 2;
    bool caf_low = p->caffeine <= g_params.status.caffeine_low_at;
    if (hp_low || caf_low) {
        int chosen = -1;
        int best_score = -1;
        for (int s = 0; s < INV_SLOTS; s++) {
            if (p->inv[s] == IT_NONE) continue;
            const ItemDef *d = &ITEM_DEFS[p->inv[s]];
            if (d->kind != IK_POTION) continue;
            if (d->quaff_kills != KT_NONE) continue;
            int score = 0;
            if (hp_low)  score += d->power;
            if (caf_low) score += d->caffeine_restore / 10;
            if (score > best_score) { best_score = score; chosen = s; }
        }
        if (chosen >= 0) {
            const ItemDef *d = &ITEM_DEFS[p->inv[chosen]];
            int hp_before = p->hp, caf_before = p->caffeine;
            p->hp += d->power;
            if (p->hp > p->hp_max) p->hp = p->hp_max;
            p->caffeine += d->caffeine_restore;
            if (p->caffeine > p->caffeine_max) p->caffeine = p->caffeine_max;
            log_push("dev", "(sim) quaff %s [+%dh +%dc]", d->name,
                     p->hp - hp_before, p->caffeine - caf_before);
            p->inv[chosen] = IT_NONE;
            st->coffee_used++;
            goto end;
        }
    }

    /* 2. Pickup item under foot, auto-equip weapons + armor. */
    int it = find_item_at(lvl, p->x, p->y);
    if (it >= 0) {
        int slot = free_inv_slot(p);
        if (slot >= 0) {
            ItemDefId id = lvl->items[it].id;
            p->inv[slot] = id;
            lvl->items[it].taken = true;
            st->items_picked++;
            const char *role = "";
            if (ITEM_DEFS[id].kind == IK_WEAPON && p->weapon < 0) {
                p->weapon = slot; role = " (wield)";
            }
            if (ITEM_DEFS[id].kind == IK_ARMOR  && p->armor  < 0) {
                p->armor  = slot; role = " (armor)";
            }
            log_push("dev", "(sim) pickup %s%s", ITEM_DEFS[id].name, role);
            goto end;
        }
    }

    /* 3. Combat decisions. */
    int adj_count = count_adjacent_mobs(p, mobs, n_mobs);

    /* Always retreat from kinds we can't engage in melee:
     *   H: burns adjacent, we lose more HP than we deal
     *   O: instakill on contact
     *   T: regens — we'll never out-DPS its heals */
    /* Skip avoidance once we're desperate — the AI is stuck and would
     * rather risk Hot Partition / Tech Debt damage than burn out at full
     * HP on a corridor it can't path through. OOM still avoided (instakill). */
    bool desperate = (st->idle_turns >= IDLE_DESPERATE);
    if (!desperate
        && ((sp->ai_avoid_hot_partition &&
             any_adjacent_kind(p, mobs, n_mobs, M_HOT_PARTITION))
            || any_adjacent_kind(p, mobs, n_mobs, M_OOMKILLER)
            || any_adjacent_kind(p, mobs, n_mobs, M_TECH_DEBT))) {
        if (ai_retreat(p, lvl, mobs, n_mobs)) goto end;
    }
    if (!desperate && adj_count >= 2 && sp->ai_retreat_when_surrounded) {
        if (ai_retreat(p, lvl, mobs, n_mobs)) goto end;
    }
    if (adj_count >= 1) {
        int idx = find_adjacent_mob(p, mobs, n_mobs);
        if (idx >= 0 && (!sp->ai_avoid_hot_partition ||
                         mobs[idx].kind != M_HOT_PARTITION)) {
            int hp_before = mobs[idx].hp;
            combat_player_hits_mob(p, &mobs[idx]);
            if (mobs[idx].hp < hp_before && !mobs[idx].alive) st->kills++;
            goto end;
        }
    }

    /* 4. Walk toward target. */
    int tx, ty;
    if (!ai_pick_target(p, lvl, mobs, n_mobs, &tx, &ty, sp, rush_stairs)) goto end;
    if (ai_step_toward(p, tx, ty, lvl, mobs, n_mobs)) goto end;

    /* Stuck: target unreachable (item behind a wall, surrounded by danger).
     * Fall back to stairs directly so we don't burn turns idling. */
    for (int y = 0; y < MAP_H; y++) {
        for (int x = 0; x < MAP_W; x++) {
            if (lvl->tiles[y][x] == T_STAIRS_DOWN) {
                (void)ai_step_toward(p, x, y, lvl, mobs, n_mobs);
                goto end;
            }
        }
    }

end:
    if (st->kills > kills_before
        || st->items_picked > items_before
        || st->coffee_used > coffee_before) {
        st->idle_turns = 0;
    }
}

/* ------------------------------------------------------------------ */
/*  Game loop                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    int  kills;
    int  hp_end;
    int  hp_low_water;
    int  turns;
    int  n_mobs;
    int  items_picked;
    int  coffee_used;
    bool survived;
    bool cleared;
    bool found_terminal;
} FullGameResult;

static FullGameResult run_full_game(uint64_t seed, int floor, const SimParams *sp) {
    rng_seed(seed);
    log_clear();
    Level lvl;
    map_generate(&lvl);
    sim_spawn_items(&lvl);

    Player p;
    start_player(&p, false);
    int cx, cy;
    room_center(&lvl.rooms[0], &cx, &cy);
    p.x = cx; p.y = cy;
    p.floor = floor;

    Mob mobs[MAX_MOBS] = {0};
    int n_mobs = sim_spawn_mobs(&lvl, mobs, floor);

    AiStats st = {0};
    st.hp_low_water = g_params.player.hp_max;

    FullGameResult fr = {0};
    fr.n_mobs = n_mobs;

    for (int t = 0; t < sp->turn_limit && !p.dead; t++) {
        fr.turns = t + 1;

        if (p.status != SS_NONE && p.status_turns > 0) {
            /* Forced wait — AI is locked out. */
            p.status_turns--;
            if (p.status_turns == 0) {
                if (p.status == SS_BURNED_OUT)
                    p.caffeine = g_params.status.burnout_caffeine_after;
                p.status = SS_NONE;
            }
        } else {
            ai_act(&p, &lvl, mobs, n_mobs, &st, sp);
        }

        for (int i = 0; i < n_mobs; i++) {
            if (p.dead) break;
            mob_step(&mobs[i], &p, &lvl, mobs, n_mobs);
        }

        /* Caffeine drain. */
        if (p.caffeine > 0) p.caffeine--;
        if (p.caffeine <= 0 && p.status == SS_NONE) {
            p.status = SS_BURNED_OUT;
            p.status_turns = g_params.status.burnout_turns;
        }

        /* Random meeting roll. */
        if (p.status == SS_NONE
            && g_params.status.meeting_chance_per_1000 > 0
            && rng_range(1000) < g_params.status.meeting_chance_per_1000) {
            p.status = SS_IN_MEETING;
            int span = g_params.status.meeting_max_turns
                     - g_params.status.meeting_min_turns + 1;
            if (span < 1) span = 1;
            p.status_turns =
                g_params.status.meeting_min_turns + rng_range(span);
        }

        bool any_alive = false;
        for (int i = 0; i < n_mobs; i++) {
            if (mobs[i].alive) { any_alive = true; break; }
        }
        if (!any_alive) { fr.cleared = true; break; }
    }

    fr.kills          = st.kills;
    fr.items_picked   = st.items_picked;
    fr.coffee_used    = st.coffee_used;
    fr.hp_low_water   = st.hp_low_water;
    fr.hp_end         = p.dead ? 0 : p.hp;
    fr.survived       = !p.dead;
    fr.found_terminal = (p.weapon >= 0);
    return fr;
}

static void run_full_block_at_floor(const SimParams *sp, int floor) {
    int N = sp->n_games;
    int wins = 0, clears = 0;
    int found_terminal = 0, used_coffee = 0;
    long sum_turns = 0, sum_kills = 0, sum_hp = 0, sum_low = 0, sum_mobs = 0;

    int *kills = calloc((size_t)N, sizeof(int));
    int *hps   = calloc((size_t)N, sizeof(int));
    int *lows  = calloc((size_t)N, sizeof(int));
    int *mobs_a = calloc((size_t)N, sizeof(int));

    int wins_with_term = 0, n_with_term = 0;
    int wins_no_term   = 0, n_no_term   = 0;

    for (int g = 0; g < N; g++) {
        FullGameResult r = run_full_game(0xDEADBEEFULL + g * 1009ULL + floor,
                                         floor, sp);
        kills[g] = r.kills;
        hps[g]   = r.hp_end;
        lows[g]  = r.hp_low_water;
        mobs_a[g] = r.n_mobs;
        sum_turns += r.turns; sum_kills += r.kills; sum_hp += r.hp_end;
        sum_low += r.hp_low_water; sum_mobs += r.n_mobs;
        if (r.survived) wins++;
        if (r.cleared)  clears++;
        if (r.found_terminal) found_terminal++;
        if (r.coffee_used)    used_coffee++;
        if (r.found_terminal) { n_with_term++;  if (r.survived) wins_with_term++; }
        else                  { n_no_term++;    if (r.survived) wins_no_term++;   }
    }
    qsort(kills, (size_t)N, sizeof(int), cmp_int);
    qsort(hps,   (size_t)N, sizeof(int), cmp_int);
    qsort(lows,  (size_t)N, sizeof(int), cmp_int);
    qsort(mobs_a,(size_t)N, sizeof(int), cmp_int);

    printf("\n== floor %d (cap %d mobs) — %d games ==\n",
           floor, g_params.spawn.n_mobs_base + floor, N);
    printf("  win        %5.1f%%   clear %5.1f%%   "
           "term-found %5.1f%%   coffee-used %5.1f%%\n",
           100.0 * wins / N, 100.0 * clears / N,
           100.0 * found_terminal / N, 100.0 * used_coffee / N);
    if (n_with_term)
        printf("  win | term       %5.1f%%   (%d games)\n",
               100.0 * wins_with_term / n_with_term, n_with_term);
    if (n_no_term)
        printf("  win | no term    %5.1f%%   (%d games)\n",
               100.0 * wins_no_term / n_no_term, n_no_term);
    printf("  mobs spawned %.1f [%d..%d]   kills %.1f [%d..%d]\n",
           (double)sum_mobs / N, mobs_a[N*5/100], mobs_a[N*95/100],
           (double)sum_kills / N, kills[N*5/100], kills[N*95/100]);
    printf("  hp end %.1f [%d..%d]   hp low-water %.1f [%d..%d]   "
           "avg turns %.0f\n",
           (double)sum_hp / N, hps[N*5/100], hps[N*95/100],
           (double)sum_low / N, lows[N*5/100], lows[N*95/100],
           (double)sum_turns / N);

    free(kills); free(hps); free(lows); free(mobs_a);
}

/* ------------------------------------------------------------------ */
/*  Full F1 → F10 run                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    int  floors_cleared;     /* highest floor descended past */
    int  death_floor;        /* 0 if survived */
    int  kills_total;
    int  items_picked;
    int  coffee_used;
    int  hp_end;
    int  hp_low_water;
    int  turns_total;
    bool survived;
    bool victory;            /* killed the boss on F10 */
    bool found_terminal;
} FullRunResult;

static FullRunResult run_full_run(uint64_t seed, const SimParams *sp) {
    rng_seed(seed);
    log_clear();

    Player p;
    start_player(&p, false);
    p.floor = 1;

    FullRunResult fr = {0};
    fr.hp_low_water = p.hp_max;

    trace_ctx_update(seed, &p, 1, 0);
    log_push("sys", "(sim) run start: hp=%d/%d caf=%d/%d atk=%d",
             p.hp, p.hp_max, p.caffeine, p.caffeine_max, p.atk);

    for (int f = 1; f <= 10 && !p.dead; f++) {
        p.floor = f;
        Level lvl;
        Mob mobs[MAX_MOBS] = {0};
        int n_mobs;
        bool is_boss = (f >= 10);

        if (is_boss) {
            map_generate_boss(&lvl);
            n_mobs = sim_spawn_boss_arena(&lvl, mobs);
            const Room *r = &lvl.rooms[0];
            p.x = r->x + 1;
            p.y = r->y + 1;
        } else {
            map_generate(&lvl);
            sim_spawn_items(&lvl);
            n_mobs = sim_spawn_mobs(&lvl, mobs, f);
            int cx, cy;
            room_center(&lvl.rooms[0], &cx, &cy);
            p.x = cx; p.y = cy;
        }

        /* Match main.c's setup_floor: reset per-floor counters. */
        p.lag             = 0;
        p.lag_thresh      = 40;
        p.first_kill_used = false;

        AiStats st = {0};
        st.hp_low_water = p.hp;
        st.idle_turns   = 0;
        bool descended = false;

        trace_ctx_update(seed, &p, f, 0);
        log_push("sys", "(sim) F%d begin: %d mob%s",
                 f, n_mobs, n_mobs == 1 ? "" : "s");

        for (int t = 0; t < sp->turn_limit && !p.dead; t++) {
            fr.turns_total++;
            trace_ctx_update(seed, &p, f, t);

            if (p.status != SS_NONE && p.status_turns > 0) {
                p.status_turns--;
                if (p.status_turns == 0) {
                    if (p.status == SS_BURNED_OUT)
                        p.caffeine = g_params.status.burnout_caffeine_after;
                    p.status = SS_NONE;
                }
            } else {
                ai_act(&p, &lvl, mobs, n_mobs, &st, sp);
            }

            for (int i = 0; i < n_mobs; i++) {
                if (p.dead) break;
                mob_step(&mobs[i], &p, &lvl, mobs, n_mobs);
            }

            if (p.caffeine > 0) p.caffeine--;
            if (p.caffeine <= 0 && p.status == SS_NONE) {
                p.status = SS_BURNED_OUT;
                p.status_turns = g_params.status.burnout_turns;
                log_push("sys", "(sim) burnout: caf=0, frozen %d turns",
                         g_params.status.burnout_turns);
            }

            /* Lag tick + threshold spawn (mirrors main.c). */
            int dscale = g_params.spawn.depth_scale_pct;
            if (dscale <= 0) goto lag_done;
            p.lag++;
            if (p.lag >= p.lag_thresh) {
                MobKind kind = M_PRODUCER;
                if      (p.lag < 60)  kind = M_PRODUCER;
                else if (p.lag < 100) kind = M_CONSUMER;
                else if (p.lag < 150) kind = M_INCIDENT;
                else if (p.lag < 220) kind = M_REBALANCE_STORM;
                else                  kind = M_OOMKILLER;

                int sx = -1, sy = -1;
                for (int t2 = 0; t2 < 30; t2++) {
                    int tx = rng_range(MAP_W), ty = rng_range(MAP_H);
                    if (!tile_walkable(lvl.tiles[ty][tx])) continue;
                    int adx = tx - p.x; if (adx < 0) adx = -adx;
                    int ady = ty - p.y; if (ady < 0) ady = -ady;
                    if (adx <= 4 && ady <= 4) continue;
                    if (find_mob_at(mobs, n_mobs, tx, ty) >= 0) continue;
                    sx = tx; sy = ty; break;
                }
                if (sx >= 0) {
                    int slot = -1;
                    for (int i = 0; i < n_mobs; i++) {
                        if (!mobs[i].alive) { slot = i; break; }
                    }
                    if (slot < 0 && n_mobs < MAX_MOBS) slot = n_mobs++;
                    if (slot >= 0) {
                        mob_init_at(&mobs[slot], kind, sx, sy, f);
                        log_push("sys", "(sim) lag bites: %c spawns",
                                 MOB_DEFS[kind].glyph);
                    }
                }
                p.lag_thresh = p.lag + 35 * 100 / dscale;
            }
lag_done:;
            if (p.status == SS_NONE
                && g_params.status.meeting_chance_per_1000 > 0
                && rng_range(1000) < g_params.status.meeting_chance_per_1000) {
                p.status = SS_IN_MEETING;
                int span = g_params.status.meeting_max_turns
                         - g_params.status.meeting_min_turns + 1;
                if (span < 1) span = 1;
                p.status_turns =
                    g_params.status.meeting_min_turns + rng_range(span);
            }

            if (is_boss) {
                bool boss_dead = false;
                for (int i = 0; i < n_mobs; i++) {
                    if ((MOB_DEFS[mobs[i].kind].flags & MF_BOSS) && !mobs[i].alive) {
                        boss_dead = true; break;
                    }
                }
                if (boss_dead) {
                    fr.victory = true;
                    log_push("sys", "(sim) VICTORY on F%d t=%d", f, t);
                    break;
                }
            } else if (lvl.tiles[p.y][p.x] == T_STAIRS_DOWN) {
                descended = true;
                log_push("sys", "(sim) descend F%d -> F%d t=%d", f, f + 1, t);
                break;
            }
        }

        fr.kills_total   += st.kills;
        fr.items_picked  += st.items_picked;
        fr.coffee_used   += st.coffee_used;
        if (st.hp_low_water < fr.hp_low_water) fr.hp_low_water = st.hp_low_water;
        if (p.weapon >= 0) fr.found_terminal = true;

        if (p.dead) {
            fr.death_floor = f;
            log_push("sys", "(sim) DEAD on F%d hp=%d caf=%d lag=%d",
                     f, p.hp, p.caffeine, p.lag);
            break;
        }
        if (fr.victory) {
            fr.floors_cleared = f;
            break;
        }
        if (!descended) {
            /* turn cap hit without finding stairs — count as a stalled run */
            fr.death_floor = f;
            p.dead = true;
            log_push("sys", "(sim) STALL on F%d (turn cap) hp=%d caf=%d",
                     f, p.hp, p.caffeine);
            break;
        }
        if (g_params.spawn.restore_on_descend) {
            p.hp       = p.hp_max;
            p.caffeine = p.caffeine_max;
            log_push("sys", "(sim) restore_on_descend: hp+caf full");
        }
        fr.floors_cleared = f;
    }

    fr.hp_end   = p.dead ? 0 : p.hp;
    fr.survived = !p.dead;
    return fr;
}

static void run_full_run_block(const SimParams *sp, const char *label) {
    int N = sp->n_games;
    int wins = 0, deaths_by_floor[11] = {0};
    long sum_floors = 0, sum_turns = 0, sum_kills = 0;
    int found_terminal = 0;

    int *floors = calloc((size_t)N, sizeof(int));
    int *turns_a = calloc((size_t)N, sizeof(int));

    for (int g = 0; g < N; g++) {
        FullRunResult r = run_full_run(0xCAFEBABEULL + g * 1009ULL, sp);
        floors[g] = r.floors_cleared;
        turns_a[g] = r.turns_total;
        sum_floors += r.floors_cleared;
        sum_turns  += r.turns_total;
        sum_kills  += r.kills_total;
        if (r.victory) wins++;
        if (r.death_floor > 0 && r.death_floor <= 10)
            deaths_by_floor[r.death_floor]++;
        if (r.found_terminal) found_terminal++;
    }
    qsort(floors,  (size_t)N, sizeof(int), cmp_int);
    qsort(turns_a, (size_t)N, sizeof(int), cmp_int);

    printf("\n== full run F1->F10 — %s — %d plays ==\n", label, N);
    printf("  victory rate     : %5.1f%%   (%d / %d killed the boss)\n",
           100.0 * wins / N, wins, N);
    printf("  found terminal   : %5.1f%%\n", 100.0 * found_terminal / N);
    printf("  avg floors cleared: %4.1f  [p5..p95 %d..%d]\n",
           (double)sum_floors / N, floors[N*5/100], floors[N*95/100]);
    printf("  avg total turns   : %4.0f  [p5..p95 %d..%d]\n",
           (double)sum_turns / N, turns_a[N*5/100], turns_a[N*95/100]);
    printf("  avg kills/run     : %4.1f\n", (double)sum_kills / N);
    printf("  death floor distribution:\n");
    for (int f = 1; f <= 10; f++) {
        int d = deaths_by_floor[f];
        printf("    F%-2d : %3d (%4.1f%%)%s\n",
               f, d, 100.0 * d / N,
               f == 10 ? "  (boss / stalled)" : "");
    }
    free(floors); free(turns_a);
}

/* ------------------------------------------------------------------ */
/*  CLI                                                                */
/* ------------------------------------------------------------------ */

static void usage(void) {
    puts(
"usage: ./sim [flags]\n"
"\n"
"  --player-hp N        starting / max HP            (default 20)\n"
"  --player-atk N       bare-hands base damage       (default 1)\n"
"  --no-retreat         disable AI retreat behavior\n"
"  --no-avoid-h         AI engages Hot Partitions\n"
"  --games N            full-game runs / floor       (default 2000)\n"
"  --turn-limit N       max turns per game           (default 600)\n"
"  --analytical-runs N  analytical runs per scenario (default 10000)\n"
"  --floor N            run full block only at this floor\n"
"  --analytical         run analytical block too\n"
"  --analytical-only    skip the full-game block\n"
"  --full-only          skip the analytical block (default)\n"
"  --debug-log <path>   stream every event (combat / quaff / pickup /\n"
"                       descend / stall / death) to <path>. Each line:\n"
"                       <ctx>\\t<cat>\\t<text>  where ctx = seed/f/t/hp/caf/lag.\n"
"  --help               this help\n"
"\n"
"Default: runs the full block at floors 1, 3, 5, 7.\n");
}

static int int_arg(const char *flag, int argc, char **argv, int *i, int dflt) {
    if (*i + 1 >= argc) {
        fprintf(stderr, "sim: %s needs a value\n", flag);
        return dflt;
    }
    (*i)++;
    return atoi(argv[*i]);
}

int main(int argc, char **argv) {
    SimParams sp = default_params();
    const char *params_file = NULL;
    const char *difficulty  = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if      (!strcmp(a, "--help"))           { usage(); return 0; }
        else if (!strcmp(a, "--player-hp"))      sp.player_hp_override  = int_arg(a, argc, argv, &i, 0);
        else if (!strcmp(a, "--player-atk"))     sp.player_atk_override = int_arg(a, argc, argv, &i, 0);
        else if (!strcmp(a, "--no-retreat"))     sp.ai_retreat_when_surrounded = false;
        else if (!strcmp(a, "--no-avoid-h"))     sp.ai_avoid_hot_partition     = false;
        else if (!strcmp(a, "--games"))          sp.n_games          = int_arg(a, argc, argv, &i, sp.n_games);
        else if (!strcmp(a, "--turn-limit"))     sp.turn_limit       = int_arg(a, argc, argv, &i, sp.turn_limit);
        else if (!strcmp(a, "--analytical-runs"))sp.analytical_runs  = int_arg(a, argc, argv, &i, sp.analytical_runs);
        else if (!strcmp(a, "--floor"))          sp.fixed_floor      = int_arg(a, argc, argv, &i, sp.fixed_floor);
        else if (!strcmp(a, "--analytical"))     sp.run_analytical   = true;
        else if (!strcmp(a, "--analytical-only")){ sp.run_analytical = true; sp.run_full = false; }
        else if (!strcmp(a, "--full-only"))      { sp.run_analytical = false; sp.run_full = true; }
        else if (!strcmp(a, "--params") && i + 1 < argc) params_file = argv[++i];
        else if (!strcmp(a, "--difficulty") && i + 1 < argc) difficulty = argv[++i];
        else if (!strcmp(a, "--debug-log") && i + 1 < argc) sp.debug_log_path = argv[++i];
        else { fprintf(stderr, "sim: unknown flag '%s'\n", a); usage(); return 1; }
    }

    GameParams gp;
    params_defaults(&gp);
    if (difficulty)  params_load(&gp, params_difficulty_path(difficulty));
    if (params_file) params_load(&gp, params_file);
    if (sp.player_hp_override  > 0) gp.player.hp_max = sp.player_hp_override;
    if (sp.player_atk_override > 0) gp.player.atk    = sp.player_atk_override;
    params_apply(&gp);

    printf("krouge balance simulator (game-faithful: real combat / mob_step)\n");
    printf("  player: hp=%d atk=%d   ai: retreat=%s avoid-H=%s\n",
           g_params.player.hp_max, g_params.player.atk,
           sp.ai_retreat_when_surrounded ? "y" : "n",
           sp.ai_avoid_hot_partition     ? "y" : "n");

    if (sp.debug_log_path) {
        log_trace_open(sp.debug_log_path);
        printf("  debug log        : %s\n", sp.debug_log_path);
    }

    if (sp.run_analytical) run_analytic_block(&sp);
    if (sp.run_full) {
        if (sp.fixed_floor > 0) {
            run_full_block_at_floor(&sp, sp.fixed_floor);
        } else {
            run_full_run_block(&sp,
                               difficulty ? difficulty : "devhell");
        }
    }

    log_trace_close();
    return 0;
}
