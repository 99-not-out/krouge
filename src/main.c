#include "combat.h"
#include "item.h"
#include "kafka.h"
#include "log.h"
#include "map.h"
#include "meta.h"
#include "mob.h"
#include "params.h"
#include "rng.h"
#include "types.h"
#include "ui.h"

#include <ncurses.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* True when the binary is acting as a Kafka follow-mode spectator. The
 * game loop runs identically; the only differences are that input comes
 * from Kafka and the local meta files (runs, unlocks, runbooks) are NOT
 * written, since we're replaying somebody else's run. */
static bool g_follow_mode = false;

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

static int setup_floor(Player *p, Level *lvl, Mob *mobs);

static int spawn_mobs(const Level *lvl, Mob *mobs, int floor) {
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

static void spawn_items(Level *lvl) {
    if (lvl->n_rooms < 2) return;

    /* Always-spawn staples + a couple of random "bonus" items. The
     * staples keep every floor solvable; the bonus adds a touch of run
     * variety (sometimes you find a runbook, sometimes a thorny shield). */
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
        gi->id    = staples[k];
        gi->x     = r->x + rng_range(r->w);
        gi->y     = r->y + rng_range(r->h);
        gi->taken = false;
    }
    /* Two random bonus items per level. */
    for (int b = 0; b < 2 && lvl->n_items < MAX_ITEMS; b++) {
        int idx = 1 + rng_range(lvl->n_rooms - 1);
        const Room *r = &lvl->rooms[idx];
        GroundItem *gi = &lvl->items[lvl->n_items++];
        gi->id    = bonus[rng_range(n_bonus)];
        gi->x     = r->x + rng_range(r->w);
        gi->y     = r->y + rng_range(r->h);
        gi->taken = false;
    }
}

static int spawn_boss_arena(Level *lvl, Mob *mobs) {
    /* Boss in the centre, a few minions sprinkled around it. */
    const Room *r = &lvl->rooms[0];
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    int n = 0;
    mob_init_at(&mobs[n++], M_TOPIC_BOSS, cx, cy, 10);

    /* 4 corners-ish, far enough from the boss not to instantly trigger. */
    int seeds[4][2] = {
        { r->x + 3,           r->y + 2 },
        { r->x + r->w - 4,    r->y + 2 },
        { r->x + 3,           r->y + r->h - 3 },
        { r->x + r->w - 4,    r->y + r->h - 3 },
    };
    static const MobKind ks[4] = { M_CONSUMER, M_PRODUCER, M_CONSUMER, M_PRODUCER };
    for (int i = 0; i < 4 && n < MAX_MOBS; i++) {
        mob_init_at(&mobs[n++], ks[i], seeds[i][0], seeds[i][1], 10);
    }
    /* Reserve more empty slots so the boss has somewhere to summon into. */
    while (n < MAX_MOBS && n < 16) {
        mobs[n].alive = false;
        n++;
    }
    return n;
}

static int setup_floor(Player *p, Level *lvl, Mob *mobs) {
    /* Reset per-floor counters — lag and the exactly-once first-kill flag.
     * First spawn doesn't fire until 40 actions in; subsequent every ~35. */
    p->lag             = 0;
    p->lag_thresh      = 40;
    p->first_kill_used = false;

    if (p->floor >= 10) {
        map_generate_boss(lvl);
        const Room *r = &lvl->rooms[0];
        p->x = r->x + 1;
        p->y = r->y + 1;
        return spawn_boss_arena(lvl, mobs);
    }
    map_generate(lvl);
    if (lvl->n_rooms == 0) return -1;
    spawn_items(lvl);
    int n = spawn_mobs(lvl, mobs, p->floor);
    int cx, cy;
    room_center(&lvl->rooms[0], &cx, &cy);
    p->x = cx;
    p->y = cy;
    return n;
}

static bool find_stairs(const Level *lvl, int *out_x, int *out_y) {
    for (int y = 0; y < MAP_H; y++)
        for (int x = 0; x < MAP_W; x++)
            if (lvl->tiles[y][x] == T_STAIRS_DOWN) {
                *out_x = x; *out_y = y; return true;
            }
    return false;
}

static const char *DIR_NAMES[3][3] = {
    { "nw", "n", "ne" },
    { "w",  ".", "e"  },
    { "sw", "s", "se" },
};

static void player_act_move(Player *p, int dx, int dy, const Level *lvl,
                            Mob *mobs, int n_mobs) {
    if (dx == 0 && dy == 0) return;

    int nx = p->x + dx, ny = p->y + dy;
    if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) return;

    int idx = find_mob_at(mobs, n_mobs, nx, ny);
    if (idx >= 0) {
        combat_player_hits_mob(p, &mobs[idx]);

        /* Whiteboard Marker: splash damage to mobs adjacent to the
         * target (not the player — the player's already there). */
        if (p->weapon >= 0 && p->weapon < INV_SLOTS
            && p->inv[p->weapon] != IT_NONE
            && ITEM_DEFS[p->inv[p->weapon]].weapon_aoe) {
            int tx = mobs[idx].x, ty = mobs[idx].y;
            int splash = 1;     /* fixed minor splash */
            for (int i = 0; i < n_mobs; i++) {
                if (i == idx) continue;
                if (!mobs[i].alive) continue;
                if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) continue;
                int adx = mobs[i].x - tx; if (adx < 0) adx = -adx;
                int ady = mobs[i].y - ty; if (ady < 0) ady = -ady;
                if (adx > 1 || ady > 1) continue;
                mobs[i].hp -= splash;
                if (mobs[i].hp <= 0) {
                    mobs[i].alive = false;
                    p->tickets += MOB_DEFS[mobs[i].kind].xp;
                }
            }
        }
        return;
    }
    if (!tile_walkable(lvl->tiles[ny][nx])) return;

    p->x = nx;
    p->y = ny;
    log_push("dev", "move %s", DIR_NAMES[dy + 1][dx + 1]);

    int it = find_item_at(lvl, p->x, p->y);
    if (it >= 0) {
        const ItemDef *d = &ITEM_DEFS[lvl->items[it].id];
        log_push("sys", "see %c %s here  (',' to take)", d->glyph, d->name);
    }
}

/* Spend tickets to pacify a single adjacent product team (?). The mob
 * goes away (decommissioned), but we don't refund XP — you paid in
 * tickets to avoid letting it mutate into an incident (!). */
#define ANSWER_COST 3

static bool try_answer(Player *p, Mob *mobs, int n_mobs) {
    int idx = -1;
    for (int i = 0; i < n_mobs; i++) {
        if (!mobs[i].alive) continue;
        if (mobs[i].kind != M_PRODUCT_TEAM) continue;
        int adx = mobs[i].x - p->x; if (adx < 0) adx = -adx;
        int ady = mobs[i].y - p->y; if (ady < 0) ady = -ady;
        if (adx <= 1 && ady <= 1) { idx = i; break; }
    }
    if (idx < 0) {
        log_push("sys", "no product team to answer.");
        return false;
    }
    if (p->tickets < ANSWER_COST) {
        log_push("sys", "need %d tickets to answer, have %d.",
                 ANSWER_COST, p->tickets);
        return false;
    }
    mobs[idx].alive = false;
    p->tickets -= ANSWER_COST;
    log_push("dev", "you answer ? - 'we'll get back to you' [-%d tickets]",
             ANSWER_COST);
    return true;
}

static bool try_pickup(Player *p, Level *lvl) {
    int it = find_item_at(lvl, p->x, p->y);
    if (it < 0) {
        log_push("sys", "nothing here.");
        return false;
    }
    int slot = free_inv_slot(p);
    if (slot < 0) {
        log_push("sys", "your inventory is full.");
        return false;
    }
    GroundItem *gi = &lvl->items[it];
    p->inv[slot] = gi->id;
    gi->taken = true;
    const ItemDef *d = &ITEM_DEFS[gi->id];
    /* Auto-equip the first weapon / first armor we pick up — convention
     * matches the design's "you wield the terminal you found" flavor. */
    if (d->kind == IK_WEAPON && p->weapon < 0) p->weapon = slot;
    if (d->kind == IK_ARMOR  && p->armor  < 0) p->armor  = slot;
    log_push("dev", "pickup %s (slot %c)", d->name, (char)('a' + slot));
    return true;
}

static int prompt_slot(const char *question) {
    int c = ui_prompt(question);
    if (c < 'a' || c > 'z') return -1;
    return c - 'a';
}

static bool try_wield(Player *p) {
    int slot = prompt_slot("Wield what? (a-z, ESC)");
    if (slot < 0) {
        log_push("sys", "never mind.");
        return false;
    }
    if (p->inv[slot] == IT_NONE) {
        log_push("sys", "slot %c is empty.", (char)('a' + slot));
        return false;
    }
    if (ITEM_DEFS[p->inv[slot]].kind != IK_WEAPON) {
        log_push("sys", "you can't wield the %s.", ITEM_DEFS[p->inv[slot]].name);
        return false;
    }
    p->weapon = slot;
    log_push("dev", "wield %s", ITEM_DEFS[p->inv[slot]].name);
    return true;
}

static bool try_quaff(Player *p, Mob *mobs, int n_mobs) {
    int slot = prompt_slot("Drink what? (a-z, ESC)");
    if (slot < 0) {
        log_push("sys", "never mind.");
        return false;
    }
    if (p->inv[slot] == IT_NONE) {
        log_push("sys", "slot %c is empty.", (char)('a' + slot));
        return false;
    }
    const ItemDef *d = &ITEM_DEFS[p->inv[slot]];
    if (d->kind != IK_POTION) {
        log_push("sys", "you can't drink the %s.", d->name);
        return false;
    }
    int hp_before = p->hp;
    p->hp += d->power;
    if (p->hp > p->hp_max) p->hp = p->hp_max;
    int gained_hp = p->hp - hp_before;

    int caf_before = p->caffeine;
    p->caffeine += d->caffeine_restore;
    /* Deliberately uncapped: drinking when already topped up is allowed,
     * but you can overdose past 150% of max and start glitching. */
    int caf_cap_jitter = p->caffeine_max + p->caffeine_max / 2;
    if (p->caffeine > caf_cap_jitter * 2) p->caffeine = caf_cap_jitter * 2;
    int gained_caf = p->caffeine - caf_before;

    int kind_killed = 0;
    if (d->quaff_kills != KT_NONE) {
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
                case KT_NONE:          break;
            }
            if (match) { mobs[i].alive = false; kind_killed++; }
        }
    }
    bool meeting_cleared = false;
    if (d->clears_meeting_on_quaff && p->status == SS_IN_MEETING) {
        p->status = SS_NONE;
        p->status_turns = 0;
        meeting_cleared = true;
    }
    int room_killed = 0;
    if (d->kills_room_on_quaff) {
        for (int i = 0; i < n_mobs; i++) {
            if (!mobs[i].alive) continue;
            if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) continue;
            mobs[i].alive = false;
            room_killed++;
        }
    }

    int adj_killed = 0;
    if (d->kills_adjacent_on_quaff) {
        for (int i = 0; i < n_mobs; i++) {
            if (!mobs[i].alive) continue;
            if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) continue;
            int adx = mobs[i].x - p->x; if (adx < 0) adx = -adx;
            int ady = mobs[i].y - p->y; if (ady < 0) ady = -ady;
            if (adx > 1 || ady > 1) continue;
            mobs[i].alive = false;
            adj_killed++;
        }
    }

    bool one_killed = false;
    if (d->kills_one_on_quaff) {
        /* Pick the nearest non-boss alive mob and SIGKILL it. */
        int best = -1, best_d = 999;
        for (int i = 0; i < n_mobs; i++) {
            if (!mobs[i].alive) continue;
            if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) continue;
            int adx = mobs[i].x - p->x; if (adx < 0) adx = -adx;
            int ady = mobs[i].y - p->y; if (ady < 0) ady = -ady;
            int dd = adx > ady ? adx : ady;
            if (dd < best_d) { best_d = dd; best = i; }
        }
        if (best >= 0) {
            mobs[best].alive = false;
            one_killed = true;
        }
    }

    p->inv[slot] = IT_NONE;
    if (p->weapon == slot) p->weapon = -1;
    if (p->armor  == slot) p->armor  = -1;

    if (room_killed > 0)
        log_push("dev", "read %s — %d mob%s closed",
                 d->name, room_killed, room_killed == 1 ? "" : "s");
    else if (kind_killed > 0)
        log_push("dev", "%s — %d mob%s removed", d->name,
                 kind_killed, kind_killed == 1 ? "" : "s");
    else if (adj_killed > 0)
        log_push("dev", "%s — %d adjacent mob%s throttled",
                 d->name, adj_killed, adj_killed == 1 ? "" : "s");
    else if (one_killed)
        log_push("dev", "%s — SIGKILL", d->name);
    else if (meeting_cleared)
        log_push("dev", "%s — meeting declined.", d->name);
    else if (gained_hp > 0 && gained_caf > 0)
        log_push("dev", "drink %s [+%dh +%dc]", d->name, gained_hp, gained_caf);
    else if (gained_caf > 0)
        log_push("dev", "drink %s [+%dc]", d->name, gained_caf);
    else
        log_push("dev", "drink %s [+%dh]", d->name, gained_hp);
    return true;
}

static void world_tick(Player *p, const Level *lvl, Mob *mobs, int n_mobs) {
    for (int i = 0; i < n_mobs; i++) {
        if (p->dead) break;
        mob_step(&mobs[i], p, lvl, mobs, n_mobs);
    }
}

static bool boss_was_killed(const Mob *mobs, int n_mobs) {
    for (int i = 0; i < n_mobs; i++) {
        if (MOB_DEFS[mobs[i].kind].flags & MF_BOSS) {
            return !mobs[i].alive;
        }
    }
    return false;
}

static void win_screen(const Level *lvl, const Player *p,
                       const Mob *mobs, int n_mobs, uint64_t seed,
                       const char *mode) {
    log_push("sys", "you decommission the original cluster.");
    log_push("sys", "the new platform team will inherit your runbooks.");
    log_push("sys", "(they will not read them.)");
    log_push("sys", "--More-- press any key.");
    ui_render(lvl, p, mobs, n_mobs);
    (void)ui_getch();
    int final_offset = log_total_count();
    char sid[80];
    snprintf(sid, sizeof(sid), "%s", log_session_id());
    log_close_session();
    kafka_producer_close();
    ui_shutdown();

    bool first = false;
    if (!g_follow_mode) {
        meta_record_run(seed, mode, "win", p->floor, p->tickets, final_offset, sid);
        first = meta_unlock_first_victory(mode);
        meta_unlock_random_runbook();
    }

    printf("=== %s ===\n", g_follow_mode ? "REPLAY: WIN" : "YOU WIN");
    printf("You decommissioned the original cluster on F%d, "
           "%d ticket%s closed.\n",
           p->floor, p->tickets, p->tickets == 1 ? "" : "s");
    if (first) {
        printf("** first %s victory ever. ** archived to ~/.krouge/unlocks.txt\n",
               mode);
    }
    printf("Seed: %llu  Session: %s  Final offset: %d\n",
           (unsigned long long)seed, sid, final_offset);
}

/* Spawn a single "lag-summoned" mob somewhere walkable but not adjacent
 * to the player. Mob kind escalates with how laggy you've been. */
static MobKind lag_pick_kind(int lag) {
    if (lag < 60)  return M_PRODUCER;
    if (lag < 100) return M_CONSUMER;
    if (lag < 150) return M_INCIDENT;
    if (lag < 220) return M_REBALANCE_STORM;
    return M_OOMKILLER;
}

static void lag_spawn_extra(Player *p, const Level *lvl, Mob *mobs, int *n_mobs) {
    int x = -1, y = -1;
    for (int tries = 0; tries < 40; tries++) {
        int tx = rng_range(MAP_W), ty = rng_range(MAP_H);
        if (!tile_walkable(lvl->tiles[ty][tx])) continue;
        int adx = tx - p->x; if (adx < 0) adx = -adx;
        int ady = ty - p->y; if (ady < 0) ady = -ady;
        if (adx <= 4 && ady <= 4) continue;       /* not too close */
        if (find_mob_at(mobs, *n_mobs, tx, ty) >= 0) continue;
        x = tx; y = ty; break;
    }
    if (x < 0) return;

    int slot = -1;
    for (int i = 0; i < *n_mobs; i++) {
        if (!mobs[i].alive) { slot = i; break; }
    }
    if (slot < 0 && *n_mobs < MAX_MOBS) slot = (*n_mobs)++;
    if (slot < 0) return;

    MobKind k = lag_pick_kind(p->lag);
    mob_init_at(&mobs[slot], k, x, y, p->floor);
    log_push("sys", "lag bites: %c spawns somewhere", MOB_DEFS[k].glyph);
}

static void death_screen(const Level *lvl, const Player *p,
                         const Mob *mobs, int n_mobs, uint64_t seed,
                         const char *mode) {
    log_push("sys", "you collapse.  --More--  press any key.");
    ui_render(lvl, p, mobs, n_mobs);
    (void)ui_getch();
    int final_offset = log_total_count();
    char sid[80];
    snprintf(sid, sizeof(sid), "%s", log_session_id());
    log_close_session();
    kafka_producer_close();
    ui_shutdown();
    if (!g_follow_mode) {
        meta_record_run(seed, mode, "died", p->floor, p->tickets, final_offset, sid);
    }
    printf("You died on floor %d with %d ticket%s closed.\n"
           "Seed: %llu  Session: %s  Final offset: %d\n",
           p->floor, p->tickets, p->tickets == 1 ? "" : "s",
           (unsigned long long)seed, sid, final_offset);
}

static const char *flag_string(int flags) {
    static char buf[160];
    buf[0] = '\0';
    int n = 0;
    #define ADD(F, S) do { if (flags & (F)) { \
        if (n++) strcat(buf, ","); strcat(buf, S); } } while (0)
    ADD(MF_IMMOBILE,      "immobile");
    ADD(MF_BURNS_ADJ,     "burns");
    ADD(MF_LAG_ACCUM,     "lag");
    ADD(MF_MUTATES,       "mutates");
    ADD(MF_NOATK,         "noatk");
    ADD(MF_INVULN,        "invuln");
    ADD(MF_AOE,           "aoe");
    ADD(MF_PHASING,       "phasing");
    ADD(MF_INSTAKILL,     "1shot");
    ADD(MF_REGEN,         "regen");
    ADD(MF_APPLY_MEETING, "meeting");
    ADD(MF_BOSS,          "boss");
    #undef ADD
    return n ? buf : "-";
}

static const char *item_kind_name(ItemKind k) {
    switch (k) {
        case IK_WEAPON: return "weapon";
        case IK_POTION: return "potion";
        case IK_ARMOR:  return "armor";
        default:        return "?";
    }
}

static const char *item_effect(const ItemDef *d) {
    static char buf[120];
    if (d->kind == IK_WEAPON) {
        char extras[80] = "";
        if (d->weapon_aoe)
            snprintf(extras, sizeof extras, ", splash adjacent");
        if (d->cursed_meeting_chance > 0) {
            snprintf(extras, sizeof extras,
                     ", CURSED (+%d/1k meeting/turn)",
                     d->cursed_meeting_chance);
        }
        snprintf(buf, sizeof buf, "+%d dmg (1d2)%s", d->power, extras);
    } else if (d->kind == IK_ARMOR) {
        char extras[80] = "";
        if (d->thorns > 0)
            snprintf(extras, sizeof extras, ", thorns %d", d->thorns);
        else if (d->auto_revive)
            snprintf(extras, sizeof extras, ", auto-revive once");
        snprintf(buf, sizeof buf, "-%d dmg taken%s", d->defense, extras);
    } else if (d->kind == IK_POTION) {
        switch (d->quaff_kills) {
            case KT_BROKER_RESTART:
                snprintf(buf, sizeof buf, "kills every p, c, H and T");
                return buf;
            case KT_PHASING:
                snprintf(buf, sizeof buf, "kills every Z");
                return buf;
            case KT_APPLY_MEETING:
                snprintf(buf, sizeof buf, "kills every A");
                return buf;
            case KT_PRODUCERS:
                snprintf(buf, sizeof buf, "kills every p");
                return buf;
            case KT_IMMOBILE:
                snprintf(buf, sizeof buf, "kills every immobile mob (H, T)");
                return buf;
            case KT_NONE: break;
        }
        if (d->clears_meeting_on_quaff)
            snprintf(buf, sizeof buf, "cancels current meeting");
        else if (d->kills_room_on_quaff)
            snprintf(buf, sizeof buf, "kills every non-boss mob");
        else if (d->kills_adjacent_on_quaff)
            snprintf(buf, sizeof buf, "kills every adjacent mob");
        else if (d->kills_one_on_quaff)
            snprintf(buf, sizeof buf, "SIGKILL nearest non-boss");
        else if (d->power > 0 && d->caffeine_restore > 0)
            snprintf(buf, sizeof buf, "+%d hp, +%d caf",
                     d->power, d->caffeine_restore);
        else if (d->power > 0)
            snprintf(buf, sizeof buf, "+%d hp", d->power);
        else if (d->caffeine_restore > 0)
            snprintf(buf, sizeof buf, "+%d caf", d->caffeine_restore);
        else
            snprintf(buf, sizeof buf, "—");
    } else {
        snprintf(buf, sizeof buf, "—");
    }
    return buf;
}

static void print_help(void) {
    /* Populate the def tables with built-in defaults so we can render them. */
    GameParams gp;
    params_defaults(&gp);
    params_apply(&gp);

    puts(
"krouge — a roguelike about being an Apache Kafka platform engineer.\n"
"\n"
"USAGE\n"
"  ./krouge [options] [seed]\n"
"\n"
"OPTIONS\n"
"  --difficulty <mode>    pick a preset (default: devhell)\n"
"                         {conduktorised, rubber-ducked, on-call, devhell,\n"
"                          prod-fire}\n"
"  --params <file>        load a custom params .ini\n"
"  --class <name>         start as a class — currently: tenured\n"
"  --bootstrap-server H:P stream every log event to Kafka (requires librdkafka\n"
"                         at build time; topic auto-created server-side)\n"
"  --topic <name>         Kafka topic (default: krouge.events)\n"
"  --follow <seed>        spectator mode: tail the topic for that seed and\n"
"                         render its events live. only Q quits.\n"
"  --start-floor <N>      debug: begin on floor N\n"
"  --debug-adjacent       debug: spawn an adjacent producer\n"
"  --debug-items          debug: drop terminal/coffee/hoodie at start\n"
"  --debug-stairs         debug: spawn next to the stairs each floor\n"
"  --debug-mob <glyph>    debug: spawn one mob of that glyph adjacent\n"
"                         (p c H ? ! S R Z O T A)\n"
"  -h, --help             this help\n"
"\n"
"CONTROLS\n"
"  hjkl yubn / arrows     move (vi-keys, 8-direction)\n"
"  .                      wait one turn\n"
"  ,                      pick up item under foot\n"
"  i                      inventory (free action)\n"
"  w                      wield (prompts a-z)\n"
"  q                      quaff (prompts a-z)\n"
"  a                      answer an adjacent ? (costs 3 tickets)\n"
"  >                      descend (only on stairs)\n"
"  Q                      quit\n"
"\n"
"DIFFICULTY MODES         (sim'd victory rate vs full F1->F10 run)\n"
"  conduktorised   full-tooled: the proper Kafka experience       ~96%\n"
"  rubber-ducked   cozy local dev loop                           ~18%\n"
"  on-call         paged but managing                            ~9%\n"
"  devhell         standard suffering, the default               ~2%\n"
"  prod-fire       everything is on fire                         ~0%\n");

    printf(
"\n"
"BESTIARY                 (built-in defaults — devhell-equivalent)\n"
"  glyph  name                  hp  atk  miss%%  flags                 floors\n"
"  -----  --------------------  --  ---  -----  --------------------  ------\n");
    for (int k = 0; k < M_KIND_COUNT; k++) {
        const MobDef *d = &MOB_DEFS[k];
        if (!d->name) continue;
        char range[16];
        if (d->min_floor == 0) snprintf(range, sizeof range, "boss/spec");
        else snprintf(range, sizeof range, "%d-%d", d->min_floor, d->max_floor);
        printf("    %c    %-20s  %2d  %3d  %4d%%  %-20s  %s\n",
               d->glyph, d->name, d->hp, d->atk, d->miss_pct,
               flag_string(d->flags), range);
    }

    printf(
"\n"
"ITEMS\n"
"  glyph  name             kind     effect\n"
"  -----  ---------------  -------  --------------------------------------\n");
    for (int i = 1; i < IT_DEF_COUNT; i++) {     /* skip IT_NONE */
        const ItemDef *d = &ITEM_DEFS[i];
        if (!d->name) continue;
        printf("    %c    %-15s  %-7s  %s\n",
               d->glyph, d->name, item_kind_name(d->kind), item_effect(d));
    }

    puts(
"\n"
"STATUS EFFECTS\n"
"  [MTG]  in meeting   — turn passes, mobs still act\n"
"  [OUT]  burned out   — caffeine hit zero; locked out for ~5 turns\n"
"\n"
"CAFFEINE\n"
"  drains 1/turn. coffee restores 50. burnout at 0; caffeine reset to 50\n"
"  on recovery. random meetings (~0.5%/turn) eat 2-4 turns of action.\n"
"\n"
"SESSION LOG\n"
"  every event appends to ./sessions/<seed>-<time>.jsonl as\n"
"      <key>\\t<value>\\n\n"
"  with key=session id and value={\"seed\":N,\"offset\":N,\"cat\":...,\"text\":...}.\n"
"  replay into a topic:\n"
"      kcat -P -t cluster.events -K $'\\t' -l sessions/<file>\n"
"\n"
"META\n"
"  ~/.krouge/runs.jsonl    persistent run history\n"
"  ~/.krouge/unlocks.txt   first-victory markers per mode\n"
"\n"
"SEE ALSO\n"
"  README.md               the manual: build, controls, what to do\n"
"  MAINTENANCE.md          sim tool, debug flags, params, file layout\n"
"  params/<mode>.ini       tunable difficulty configs\n"
"  ./sim --help            balance simulator\n"
);
}

/* ------------------------------------------------------------------ */
/*  Kafka follow mode — same game loop, kafka-driven input             */
/* ------------------------------------------------------------------ */

/* Drain messages until we see the producer's "cfg" event for the target
 * seed. Returns true on success, fills the out-params. */
static bool follow_drain_cfg(char *diff_out, size_t diff_cap,
                             char *class_out, size_t class_cap,
                             int *hp_max_out, int *caf_max_out) {
    diff_out[0] = '\0';
    class_out[0] = '\0';
    *hp_max_out = 0;
    *caf_max_out = 0;
    for (int polls = 0; polls < 50; polls++) {     /* up to ~10s */
        int off; char cat[8]; char text[256];
        if (!kafka_consumer_poll(200, &off, cat, sizeof cat,
                                 text, sizeof text)) continue;
        if (strcmp(cat, "cfg") != 0) continue;
        /* text = "diff=X class=Y hp_max=N caf_max=N" — parse forgivingly */
        char d[32] = "", c[16] = "";
        int hm = 0, cm = 0;
        sscanf(text, "diff=%31s class=%15s hp_max=%d caf_max=%d",
               d, c, &hm, &cm);
        snprintf(diff_out, diff_cap, "%s", d);
        snprintf(class_out, class_cap, "%s", c);
        *hp_max_out = hm;
        *caf_max_out = cm;
        return true;
    }
    return false;
}

/* Input source plugged into ui_getch when --follow is on. Blocks pulling
 * the next "key" event from Kafka, paced at 100ms so the replay feels
 * live even when there's a backlog to chew through. Local Q from the
 * spectator's keyboard also breaks out — same byte the game treats as
 * "quit", so a real game-loop exit is what happens. */
static int follow_input_next(void) {
    for (;;) {
        nodelay(stdscr, TRUE);
        int local = getch();
        nodelay(stdscr, FALSE);
        if (local == 'Q') return 'Q';

        int off; char cat[8]; char text[64];
        if (kafka_consumer_poll(100, &off, cat, sizeof cat,
                                text, sizeof text)) {
            if (strcmp(cat, "key") != 0) continue;
            /* 100ms pacing makes the replay watchable rather than a blur. */
            usleep(100 * 1000);
            if (text[0] == '#') {
                /* numeric: ncurses KEY_* code recorded as "#NNN" */
                return atoi(text + 1);
            }
            return (unsigned char)text[0];
        }
    }
}

int main(int argc, char **argv) {
    uint64_t seed = (uint64_t)time(NULL) ^ (uint64_t)getpid();
    bool dbg_adjacent = false;
    bool dbg_items = false;
    bool dbg_stairs = false;
    int  dbg_mob_kind = -1;
    int  start_floor = 1;
    const char *params_file = NULL;
    const char *difficulty  = NULL;
    const char *class_name  = NULL;
    const char *kafka_bootstrap = NULL;
    const char *kafka_topic = "krouge.events";
    bool   follow_mode = false;
    uint64_t follow_seed = 0;
    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            print_help();
            return 0;
        }
        else if (!strcmp(argv[i], "--debug-adjacent"))  dbg_adjacent = true;
        else if (!strcmp(argv[i], "--debug-items"))     dbg_items = true;
        else if (!strcmp(argv[i], "--debug-stairs"))    dbg_stairs = true;
        else if (!strcmp(argv[i], "--debug-mob") && i + 1 < argc) {
            char g = argv[++i][0];
            switch (g) {
                case 'p': dbg_mob_kind = M_PRODUCER;        break;
                case 'c': dbg_mob_kind = M_CONSUMER;        break;
                case 'H': dbg_mob_kind = M_HOT_PARTITION;   break;
                case '?': dbg_mob_kind = M_PRODUCT_TEAM;    break;
                case '!': dbg_mob_kind = M_INCIDENT;        break;
                case 'S': dbg_mob_kind = M_STAKEHOLDER;     break;
                case 'R': dbg_mob_kind = M_REBALANCE_STORM; break;
                case 'Z': dbg_mob_kind = M_ZOOKEEPER;       break;
                case 'O': dbg_mob_kind = M_OOMKILLER;       break;
                case 'T': dbg_mob_kind = M_TECH_DEBT;       break;
                case 'A': dbg_mob_kind = M_AUDITOR;         break;
                default: break;
            }
        }
        else if (!strcmp(argv[i], "--params") && i + 1 < argc)
            params_file = argv[++i];
        else if (!strcmp(argv[i], "--difficulty") && i + 1 < argc)
            difficulty = argv[++i];
        else if (!strcmp(argv[i], "--start-floor") && i + 1 < argc)
            start_floor = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--class") && i + 1 < argc)
            class_name = argv[++i];
        else if (!strcmp(argv[i], "--bootstrap-server") && i + 1 < argc)
            kafka_bootstrap = argv[++i];
        else if (!strcmp(argv[i], "--topic") && i + 1 < argc)
            kafka_topic = argv[++i];
        else if (!strcmp(argv[i], "--follow") && i + 1 < argc) {
            follow_mode = true;
            follow_seed = strtoull(argv[++i], NULL, 10);
        }
        else                                            seed = strtoull(argv[i], NULL, 10);
    }

    /* Pulled out of the cfg event we drain below; defaults match the
     * normal-play path. */
    int  follow_hp_override  = 0;
    int  follow_caf_override = 0;
    char follow_diff_buf[32] = "";
    char follow_class_buf[16] = "";

    if (follow_mode) {
        if (!kafka_bootstrap) {
            fprintf(stderr,
                "krouge: --follow requires --bootstrap-server <host:port>\n");
            return 1;
        }
        if (!kafka_is_available()) {
            fprintf(stderr,
                "krouge: --follow needs librdkafka, but this binary was built without it.\n");
            return 1;
        }
        if (!kafka_consumer_open(kafka_bootstrap, kafka_topic, follow_seed)) {
            fprintf(stderr,
                "krouge: could not open kafka consumer for %s topic=%s\n",
                kafka_bootstrap, kafka_topic);
            return 1;
        }
        printf("[krouge] follow mode: waiting for cfg event for seed %llu ...\n",
               (unsigned long long)follow_seed);
        if (!follow_drain_cfg(follow_diff_buf,  sizeof follow_diff_buf,
                              follow_class_buf, sizeof follow_class_buf,
                              &follow_hp_override,
                              &follow_caf_override)) {
            fprintf(stderr,
                "krouge: no cfg event found for seed %llu — did the producer ever run?\n",
                (unsigned long long)follow_seed);
            kafka_consumer_close();
            return 1;
        }
        /* Replace flags with what the producer used so the rest of main
         * sets up identically. */
        seed       = follow_seed;
        difficulty = follow_diff_buf[0]  ? follow_diff_buf  : difficulty;
        class_name = follow_class_buf[0] ? follow_class_buf : class_name;
        printf("[krouge] cfg: diff=%s class=%s hp_max=%d caf_max=%d — replaying ...\n",
               difficulty ? difficulty : "(default)",
               class_name ? class_name : "junior",
               follow_hp_override, follow_caf_override);
        g_follow_mode = true;
    }

    rng_seed(seed);

    GameParams gp;
    params_defaults(&gp);
    if (difficulty)  params_load(&gp, params_difficulty_path(difficulty));
    if (params_file) params_load(&gp, params_file);
    params_apply(&gp);

    log_clear();
    log_open_session(seed);

    if (kafka_bootstrap) {
        if (!kafka_is_available()) {
            fprintf(stderr,
                "krouge: --bootstrap-server given but this binary lacks librdkafka.\n"
                "        rebuild with librdkafka installed. continuing without streaming.\n");
        } else if (follow_mode) {
            /* Consumer side — producer not opened; keys come FROM Kafka, not to it. */
        } else if (kafka_producer_open(kafka_bootstrap, kafka_topic, seed)) {
            log_set_sink(kafka_produce_event);
            printf("[krouge] streaming events to %s topic=%s seed=%llu\n",
                   kafka_bootstrap, kafka_topic, (unsigned long long)seed);
            printf("[krouge] spectate this run:\n"
                   "         ./krouge --bootstrap-server %s --topic %s --follow %llu\n",
                   kafka_bootstrap, kafka_topic, (unsigned long long)seed);
            /* Easter egg: managing to build with librdkafka AND reach a
             * live broker is a real achievement — unlock principal. */
            if (meta_unlock_first_victory("principal-kafka")) {
                printf("[krouge] (bonus) you connected to a real cluster — "
                       "principal class is now unlocked.\n");
            }
        } else {
            fprintf(stderr,
                "krouge: kafka producer failed to open. continuing without streaming.\n");
        }
    }

    /* Permanent boon from prior victories — Dead-Cells-ish. Scales gently
     * so even prod-fire becomes attainable after enough plays, without
     * making conduktorised laughably trivial right out of the gate. */
    int total_wins = meta_count_total_wins();
    int boon_hp = total_wins;          /* +1 HP per win */
    int boon_caf = total_wins * 5;     /* +5 caffeine per win */
    if (boon_hp  > 15) boon_hp  = 15;
    if (boon_caf > 75) boon_caf = 75;

    Player p = {0};
    p.hp_max       = g_params.player.hp_max + boon_hp;
    p.hp           = p.hp_max;
    p.atk          = g_params.player.atk;
    p.caffeine_max = g_params.player.caffeine_max + boon_caf;
    p.caffeine     = p.caffeine_max;

    /* Follow mode: stamp the producer's exact starting hp/caf so combat
     * arithmetic matches byte-for-byte. Boons are computed from the
     * spectator's local meta, which won't agree with the producer's. */
    if (follow_mode) {
        if (follow_hp_override  > 0) { p.hp_max = follow_hp_override;  p.hp = p.hp_max; }
        if (follow_caf_override > 0) { p.caffeine_max = follow_caf_override; p.caffeine = p.caffeine_max; }
    }
    p.status       = SS_NONE;
    p.weapon       = -1;
    p.armor        = -1;
    p.floor        = start_floor < 1 ? 1 : start_floor;

    Level lvl;
    Mob mobs[MAX_MOBS] = {0};
    int n_mobs = setup_floor(&p, &lvl, mobs);
    if (n_mobs < 0) {
        fprintf(stderr, "krouge: failed to generate any rooms (seed %llu)\n",
                (unsigned long long)seed);
        return 1;
    }
    if (dbg_stairs) (void)find_stairs(&lvl, &p.x, &p.y);

    if (dbg_adjacent && n_mobs < MAX_MOBS) {
        mob_init(&mobs[n_mobs++], M_PRODUCER, p.x + 1, p.y);
    }
    if (dbg_mob_kind >= 0 && n_mobs < MAX_MOBS) {
        mob_init(&mobs[n_mobs++], (MobKind)dbg_mob_kind, p.x + 1, p.y);
    }
    /* --class kits — start with a head start in inventory. Each class
     * has a min-wins gate; exceeding it just falls back to junior with
     * a warning log line so debugging isn't blocked. */
    typedef struct {
        const char *name;
        int  min_wins;
        const char *flavor;
    } ClassDef;
    static const ClassDef CLASSES[] = {
        { "junior",     0, "default — no kit" },
        { "duck",       1, "rubber-duck defence: runbook binder + 2 coffees" },
        { "scribe",     1, "cursed offence: pager + hoodie + 2 coffees" },
        { "dx",         1, "balanced: terminal + hoodie + coffee" },
        { "tenured",    3, "comfy senior: terminal + hoodie + coffee + bonus hp" },
        { "principal",  5, "strong kit: terminal + adr stack + throttling + 2 coffees" },
    };
    int n_classes = (int)(sizeof(CLASSES) / sizeof(CLASSES[0]));
    if (class_name) {
        const ClassDef *picked = NULL;
        for (int i = 0; i < n_classes; i++) {
            if (!strcmp(class_name, CLASSES[i].name)) { picked = &CLASSES[i]; break; }
        }
        bool kafka_grants_principal =
            !strcmp(picked ? picked->name : "", "principal")
            && meta_has_unlock("principal-kafka");

        if (!picked) {
            log_push("sys", "(class) unknown '%s' - running as junior",
                     class_name);
        } else if (total_wins < picked->min_wins && !kafka_grants_principal) {
            log_push("sys", "(class) '%s' locked - needs %d wins, you have %d",
                     class_name, picked->min_wins, total_wins);
        } else if (!strcmp(picked->name, "duck")) {
            p.inv[0] = IT_RUNBOOK_BINDER; p.armor = 0;
            p.inv[1] = IT_COFFEE;
            p.inv[2] = IT_COFFEE;
        } else if (!strcmp(picked->name, "scribe")) {
            p.inv[0] = IT_PAGER;          p.weapon = 0;
            p.inv[1] = IT_HOODIE;         p.armor  = 1;
            p.inv[2] = IT_COFFEE;
            p.inv[3] = IT_COFFEE;
        } else if (!strcmp(picked->name, "dx")) {
            p.inv[0] = IT_TERMINAL;       p.weapon = 0;
            p.inv[1] = IT_HOODIE;         p.armor  = 1;
            p.inv[2] = IT_COFFEE;
        } else if (!strcmp(picked->name, "tenured")) {
            p.inv[0] = IT_TERMINAL;       p.weapon = 0;
            p.inv[1] = IT_HOODIE;         p.armor  = 1;
            p.inv[2] = IT_COFFEE;
            p.hp_max += 5; p.hp = p.hp_max;
        } else if (!strcmp(picked->name, "principal")) {
            p.inv[0] = IT_TERMINAL;       p.weapon = 0;
            p.inv[1] = IT_ADR_STACK;      p.armor  = 1;
            p.inv[2] = IT_THROTTLING;
            p.inv[3] = IT_COFFEE;
            p.inv[4] = IT_COFFEE;
        }
    }
    /* Class roster line — show what's available right now. */
    {
        char roster[200] = "";
        for (int i = 0; i < n_classes; i++) {
            const char *suffix = (total_wins < CLASSES[i].min_wins)
                                 ? "[locked]" : "";
            strncat(roster, CLASSES[i].name,
                    sizeof(roster) - strlen(roster) - 1);
            strncat(roster, suffix,
                    sizeof(roster) - strlen(roster) - 1);
            if (i + 1 < n_classes)
                strncat(roster, ", ",
                        sizeof(roster) - strlen(roster) - 1);
        }
        log_push("sys", "(classes) %s", roster);
    }

    if (dbg_items) {
        if (lvl.n_items < MAX_ITEMS) {
            GroundItem *gi = &lvl.items[lvl.n_items++];
            gi->id = IT_TERMINAL; gi->x = p.x; gi->y = p.y; gi->taken = false;
        }
        if (lvl.n_items < MAX_ITEMS && p.x + 1 < MAP_W) {
            GroundItem *gi = &lvl.items[lvl.n_items++];
            gi->id = IT_COFFEE;   gi->x = p.x + 1; gi->y = p.y; gi->taken = false;
        }
        if (lvl.n_items < MAX_ITEMS && p.x + 2 < MAP_W) {
            GroundItem *gi = &lvl.items[lvl.n_items++];
            gi->id = IT_HOODIE;   gi->x = p.x + 2; gi->y = p.y; gi->taken = false;
        }
    }

    /* Pre-ncurses: show recent-runs recap to stdout so it scrolls past
     * before the game canvas appears. Doesn't go through log_push so the
     * in-game event feed stays focused on this run only. */
    {
        MetaSummary ms;
        meta_load_summary(&ms);
        if (ms.recent_n > 0 && !follow_mode) {
            printf("[krouge] last %d run%s on disk:\n",
                   ms.recent_n, ms.recent_n == 1 ? "" : "s");
            for (int i = 0; i < ms.recent_n; i++) {
                printf("         %s\n", ms.recent_lines[i]);
            }
        }
    }

    ui_init();

    /* Wire ui_getch's input source / sink now that ncurses is up. The
     * producer fans every keystroke to Kafka; the follower pulls each
     * one back off the topic instead of reading the local keyboard. */
    ui_set_seed(seed);
    if (follow_mode) {
        ui_set_input_source(follow_input_next);
        ui_set_topic_label(kafka_topic);
        ui_set_bootstrap(kafka_bootstrap);
    } else if (kafka_bootstrap && kafka_is_available()) {
        ui_set_input_sink(kafka_produce_key);
        ui_set_topic_label(kafka_topic);
        ui_set_bootstrap(kafka_bootstrap);
        /* Send cfg first thing so a consumer that's catching up can
         * reproduce starting stats before any rng is consumed. */
        kafka_produce_cfg(difficulty ? difficulty : "devhell",
                          class_name ? class_name : "junior",
                          p.hp_max, p.caffeine_max);
    }

    log_push("sys", "welcome to krouge - %s mode.  seed %llu",
             difficulty ? difficulty : "devhell",
             (unsigned long long)seed);

    if (total_wins > 0) {
        log_push("sys",
                 "(boon) %d prior victor%s — +%d hp, +%d caffeine_max",
                 total_wins, total_wins == 1 ? "y" : "ies",
                 boon_hp, boon_caf);
    }
    {
        RunbookList rb;
        meta_load_runbooks(&rb);
        int slots = meta_runbook_slots(total_wins);
        /* Auto-equip the first `slots` unlocked runbooks. */
        int active = 0;
        char active_names[160] = "";
        int n_active = 0;
        for (int i = 0; i < rb.n && n_active < slots; i++) {
            int f = meta_runbook_name_to_flag(rb.names[i]);
            if (!f) continue;
            active |= f;
            if (n_active > 0)
                strncat(active_names, ", ",
                        sizeof(active_names) - strlen(active_names) - 1);
            strncat(active_names, rb.names[i],
                    sizeof(active_names) - strlen(active_names) - 1);
            n_active++;
        }
        p.runbooks = active;
        if (rb.n > 0 || slots > 0) {
            log_push("sys",
                     "(runbooks) %d/%d slots active - %s",
                     n_active, rb.n,
                     n_active > 0 ? active_names : "none equipped");
        }
    }

    /* Recent-runs recap. Printed to stdout before ncurses takes the
     * screen, NOT log_pushed, so the in-game event feed shows current
     * game state only — confusing to mix prior runs in with live events. */
    (void)0;  /* history printed pre-ui_init above */

    bool running = true;
    while (running) {
        ui_render(&lvl, &p, mobs, n_mobs);

        int ch = ui_getch();
        int dx = 0, dy = 0;
        bool moved = false;
        bool acted = false;

        /* Caffeine overdose: 1-in-5 chance an action just twitches away. */
        if (p.caffeine > p.caffeine_max * 3 / 2
            && ch != 'Q' && ch != 'i' && rng_range(5) == 0) {
            log_push("sys", "you twitch — action lost.");
            acted = true;
            goto post_input;
        }

        /* Status lockout: meeting / burnout passes the turn no matter what. */
        if (p.status != SS_NONE && p.status_turns > 0
            && ch != 'Q' && ch != 'i') {
            p.status_turns--;
            if (p.status_turns == 0) {
                if (p.status == SS_BURNED_OUT) {
                    p.caffeine = g_params.status.burnout_caffeine_after;
                    log_push("sys", "back at your desk.");
                } else {
                    log_push("sys", "meeting over.");
                }
                p.status = SS_NONE;
            }
            acted = true;
            goto post_input;
        }

        switch (ch) {
            case 'h': case KEY_LEFT:  dx = -1;          moved = true; break;
            case 'l': case KEY_RIGHT: dx =  1;          moved = true; break;
            case 'k': case KEY_UP:    dy = -1;          moved = true; break;
            case 'j': case KEY_DOWN:  dy =  1;          moved = true; break;
            case 'y': dx = -1; dy = -1;                 moved = true; break;
            case 'u': dx =  1; dy = -1;                 moved = true; break;
            case 'b': dx = -1; dy =  1;                 moved = true; break;
            case 'n': dx =  1; dy =  1;                 moved = true; break;
            case '.': log_push("dev", "wait"); acted = true; break;

            case ',': acted = try_pickup(&p, &lvl); break;
            case 'i': log_push("dev", "open inventory"); ui_inventory(&p); break;
            case 'w': acted = try_wield(&p); break;
            case 'q': acted = try_quaff(&p, mobs, n_mobs); break;
            case 'a': acted = try_answer(&p, mobs, n_mobs); break;
            case '?': ui_show_help(); break;   /* free action */

            case '>':
                if (lvl.tiles[p.y][p.x] == T_STAIRS_DOWN) {
                    /* Reward the player for getting here without lagging. */
                    int target = p.floor * 20;
                    if (p.lag < target) {
                        int bonus = (target - p.lag) / 4;
                        if (bonus > 0) {
                            p.tickets += bonus;
                            log_push("sys",
                                     "low-lag descent (%d/%d) +%d tickets",
                                     p.lag, target, bonus);
                        }
                    }
                    p.floor++;
                    memset(mobs, 0, sizeof(mobs));
                    n_mobs = setup_floor(&p, &lvl, mobs);
                    if (n_mobs < 0) {
                        fprintf(stderr, "krouge: failed to generate floor %d\n",
                                p.floor);
                        running = false;
                        break;
                    }
                    if (dbg_stairs) (void)find_stairs(&lvl, &p.x, &p.y);
                    if (g_params.spawn.restore_on_descend) {
                        p.hp       = p.hp_max;
                        p.caffeine = p.caffeine_max;
                        log_push("sys", "(full-tooled) the platform self-heals on descent. HP+caf restored.");
                    }
                    log_push("sys", "descend to floor %d", p.floor);
                } else {
                    log_push("sys", "no stairs here.");
                }
                break;

            case 'Q': running = false; break;
            default: break;
        }

        if (moved) {
            player_act_move(&p, dx, dy, &lvl, mobs, n_mobs);
            acted = true;
        }

post_input:
        if (acted) {
            world_tick(&p, &lvl, mobs, n_mobs);
            if (p.dead) {
                death_screen(&lvl, &p, mobs, n_mobs, seed,
                             difficulty ? difficulty : "devhell");
                return 0;
            }
            if (boss_was_killed(mobs, n_mobs)) {
                win_screen(&lvl, &p, mobs, n_mobs, seed,
                           difficulty ? difficulty : "devhell");
                return 0;
            }

            /* Lag accumulates per action. Each threshold reached adds
             * one wandering mob (kind escalates with depth of lag).
             * Pressure scales with the mode's depth_scale_pct, so
             * full-tooled (scale=0) never sees lag-spawned mobs. */
            int dscale = g_params.spawn.depth_scale_pct;
            if (dscale > 0) {
                p.lag++;
                if (p.lag >= p.lag_thresh) {
                    lag_spawn_extra(&p, &lvl, mobs, &n_mobs);
                    p.lag_thresh = p.lag + 35 * 100 / dscale;
                }
            }

            if (p.caffeine > 0) {
                p.caffeine--;
                if (p.caffeine == g_params.status.caffeine_warn_at)
                    log_push("sys", "getting tired.");
                else if (p.caffeine == g_params.status.caffeine_low_at)
                    log_push("sys", "exhausted; find coffee.");
                else if (p.caffeine == p.caffeine_max + p.caffeine_max / 2)
                    log_push("sys", "you're way over caffeinated.");
            }
            if (p.caffeine <= 0 && p.status == SS_NONE) {
                p.status = SS_BURNED_OUT;
                p.status_turns = g_params.status.burnout_turns;
                log_push("sys", "you burn out at your desk.");
            }

            int meeting_chance = g_params.status.meeting_chance_per_1000;
            if (p.weapon >= 0 && p.inv[p.weapon] != IT_NONE)
                meeting_chance += ITEM_DEFS[p.inv[p.weapon]].cursed_meeting_chance;
            if (p.armor  >= 0 && p.inv[p.armor]  != IT_NONE)
                meeting_chance += ITEM_DEFS[p.inv[p.armor]].cursed_meeting_chance;
            if (p.status == SS_NONE
                && meeting_chance > 0
                && rng_range(1000) < meeting_chance) {
                p.status = SS_IN_MEETING;
                int span = g_params.status.meeting_max_turns
                         - g_params.status.meeting_min_turns + 1;
                if (span < 1) span = 1;
                p.status_turns =
                    g_params.status.meeting_min_turns + rng_range(span);
                log_push("sys", "calendar ping: meeting (%d turn%s)",
                         p.status_turns, p.status_turns == 1 ? "" : "s");
            }
        }
    }

    int final_offset = log_total_count();
    char sid[80];
    snprintf(sid, sizeof(sid), "%s", log_session_id());
    log_close_session();
    kafka_producer_close();
    kafka_consumer_close();
    ui_shutdown();
    if (!g_follow_mode) {
        meta_record_run(seed, difficulty ? difficulty : "devhell",
                        "quit", p.floor, p.tickets, final_offset, sid);
    }
    printf("Seed: %llu  Session: %s  Final offset: %d\n",
           (unsigned long long)seed, sid, final_offset);
    return 0;
}
