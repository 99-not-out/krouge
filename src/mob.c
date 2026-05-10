#include "mob.h"

#include "combat.h"
#include "log.h"
#include "map.h"
#include "meta.h"
#include "params.h"
#include "rng.h"

#include <stddef.h>

MobDef MOB_DEFS[M_KIND_COUNT];

static const char *STAKEHOLDER_LINES[] = {
    "S: \"do you have an ETA?\"",
    "S: \"any update? checking in.\"",
    "S: \"why is this slower than last week?\"",
    "S: \"we need this in prod by Friday\"",
    "S: \"have you seen my message?\"",
    "S: \"circling back on the topic from Tuesday\"",
    "S: \"quick question — actually three\"",
    "S: \"shouldn't this just work?\"",
};
static const int N_STAKEHOLDER_LINES =
    (int)(sizeof(STAKEHOLDER_LINES) / sizeof(STAKEHOLDER_LINES[0]));

static const char *PRODUCT_TEAM_LINES[] = {
    "?: \"what's the SLA?\"",
    "?: \"does Kafka do exactly-once?\"",
    "?: \"can we add a new partition strategy?\"",
    "?: \"is this scalable?\"",
    "?: \"how do we handle schema evolution?\"",
    "?: \"can it go faster?\"",
    "?: \"why does this need a broker?\"",
    "?: \"what's our consumer lag SLO?\"",
};
static const int N_PRODUCT_TEAM_LINES =
    (int)(sizeof(PRODUCT_TEAM_LINES) / sizeof(PRODUCT_TEAM_LINES[0]));

void mob_init(Mob *m, MobKind kind, int x, int y) {
    const MobDef *d = &MOB_DEFS[kind];
    m->kind    = kind;
    m->glyph   = d->glyph;
    m->x       = x;
    m->y       = y;
    m->hp      = d->hp;
    m->hp_max  = d->hp;
    m->atk     = d->atk;
    m->alive   = true;
    m->counter = 0;
}

void mob_init_at(Mob *m, MobKind kind, int x, int y, int floor) {
    mob_init(m, kind, x, y);
    const MobDef *d = &MOB_DEFS[kind];
    int scale = g_params.spawn.depth_scale_pct;
    if (scale < 0) scale = 0;
    int offset = floor - 1;
    if (offset < 0) offset = 0;
    int add_hp  = (offset * d->hp_per_floor  * scale) / 100;
    int add_atk = (offset * d->atk_per_floor * scale) / 100;
    m->hp_max += add_hp;
    m->hp      = m->hp_max;
    m->atk    += add_atk;
}

static int sgn(int v) { return (v > 0) - (v < 0); }

static bool occupied(const Mob *all, int n, const Mob *self, int x, int y,
                     const Player *p) {
    if (p->x == x && p->y == y) return true;
    for (int i = 0; i < n; i++) {
        if (&all[i] == self) continue;
        if (!all[i].alive)   continue;
        if (all[i].x == x && all[i].y == y) return true;
    }
    return false;
}

static void mob_mutate(Mob *m) {
    const MobDef *d = &MOB_DEFS[m->kind];
    MobKind new_kind = d->mutate_to;
    const MobDef *nd = &MOB_DEFS[new_kind];
    m->kind    = new_kind;
    m->glyph   = nd->glyph;
    m->hp_max  = nd->hp;
    m->hp      = nd->hp;
    m->counter = 0;
}

static void mob_chase_step(Mob *m, const Player *p, const Level *lvl,
                           Mob *all, int n) {
    const MobDef *d = &MOB_DEFS[m->kind];
    bool phasing = (d->flags & MF_PHASING) != 0;
    int dx = p->x - m->x;
    int dy = p->y - m->y;
    int sx = sgn(dx), sy = sgn(dy);
    int candidates[3][2] = {
        { m->x + sx, m->y + sy },
        { m->x + sx, m->y      },
        { m->x,      m->y + sy },
    };
    for (int i = 0; i < 3; i++) {
        int nx = candidates[i][0], ny = candidates[i][1];
        if (nx == m->x && ny == m->y) continue;
        if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
        if (!phasing && !tile_walkable(lvl->tiles[ny][nx])) continue;
        if (occupied(all, n, m, nx, ny, p)) continue;
        m->x = nx;
        m->y = ny;
        return;
    }
}

/* Damage adjacent mobs (used by MF_AOE). Friendly fire, not killable in
 * one hit usually; the storm pulses through everyone in range. */
static void aoe_neighbors(Mob *src, Mob *all, int n, int dmg) {
    for (int i = 0; i < n; i++) {
        if (&all[i] == src) continue;
        if (!all[i].alive) continue;
        int adx = all[i].x - src->x, ady = all[i].y - src->y;
        if (adx < 0) adx = -adx;
        if (ady < 0) ady = -ady;
        if (adx <= 1 && ady <= 1) {
            all[i].hp -= dmg;
            if (all[i].hp <= 0) {
                all[i].alive = false;
                log_push("mob", "%c is swept up by %c", all[i].glyph, src->glyph);
            }
        }
    }
}

void mob_step(Mob *m, Player *p, const Level *lvl, Mob *all, int n_mobs) {
    if (!m->alive || p->dead) return;
    const MobDef *d = &MOB_DEFS[m->kind];

    /* Auditor meeting cooldown ticks down here; see MF_APPLY_MEETING below. */
    if ((d->flags & MF_APPLY_MEETING) && m->counter > 0) m->counter--;

    /* Passive regen (T): heals each turn while alive, capped at hp_max. */
    if ((d->flags & MF_REGEN) && d->regen > 0) {
        m->hp += d->regen;
        if (m->hp > m->hp_max) m->hp = m->hp_max;
    }

    /* Boss: every 5 turns, spawn a consumer in an empty adjacent tile by
     * recycling a dead slot in the array. */
    if (d->flags & MF_BOSS) {
        m->counter++;
        if (m->counter >= 5) {
            m->counter = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (!dx && !dy) continue;
                    int nx = m->x + dx, ny = m->y + dy;
                    if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
                    if (!tile_walkable(lvl->tiles[ny][nx])) continue;
                    if (occupied(all, n_mobs, m, nx, ny, p)) continue;
                    for (int i = 0; i < n_mobs; i++) {
                        if (!all[i].alive) {
                            mob_init(&all[i], M_CONSUMER, nx, ny);
                            log_push("mob", "%c re-elects a consumer", d->glyph);
                            goto boss_summon_done;
                        }
                    }
                }
            }
        }
    }
boss_summon_done:;

    int dx = p->x - m->x;
    int dy = p->y - m->y;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    bool adj = (adx <= 1 && ady <= 1);

    /* Lag accumulation: consumers self-destruct on a fixed timer.
     * Thorns don't apply — the consumer is already dying anyway. */
    if (d->flags & MF_LAG_ACCUM) {
        m->counter++;
        if (m->counter >= d->crash_at) {
            m->alive = false;
            if (adj) {
                int crash_raw = (p->runbooks & RB_CONSUMER_REBALANCE) ? 1 : 3;
                int dmg = player_take_dmg(p, crash_raw);
                if (p->hp <= 0) {
                    p->hp = 0;
                    p->dead = true;
                    log_push("mob", "%c crashes the cluster!", d->glyph);
                } else {
                    log_push("mob", "%c crashes [-%d]", d->glyph, dmg);
                }
            } else {
                log_push("mob", "%c crashes (out of range)", d->glyph);
            }
            return;
        }
    }

    if (adj) {
        if (d->flags & MF_MUTATES) {
            m->counter++;
            int threshold = d->mutate_at;
            if (p->runbooks & RB_SCHEMA_EVOLUTION) threshold *= 2;
            if (m->counter >= threshold) {
                MobKind to = d->mutate_to;
                log_push("sys", "%c escalates -> %c",
                         d->glyph, MOB_DEFS[to].glyph);
                mob_mutate(m);
            } else if (m->kind == M_PRODUCT_TEAM && rng_range(2) == 0) {
                log_push("mob", "%s",
                         PRODUCT_TEAM_LINES[rng_range(N_PRODUCT_TEAM_LINES)]);
            }
            return;
        }

        if (d->flags & MF_BURNS_ADJ) {
            int raw = m->atk + (d->dmg_var > 1 ? rng_range(d->dmg_var) : 0);
            int dmg = player_take_dmg(p, raw);
            if (p->hp <= 0) {
                p->hp = 0;
                p->dead = true;
                log_push("mob", "%c burns the cluster down!", d->glyph);
            } else {
                log_push("mob", "%c burns you [-%d]", d->glyph, dmg);
            }
            player_thorns_hit(p, m);
            return;
        }

        if (d->flags & MF_INSTAKILL) {
            log_push("mob", "%c kills the cluster process. -9!", d->glyph);
            p->hp = 0;
            p->dead = true;
            return;
        }

        if (d->flags & MF_AOE) {
            int raw = m->atk + (d->dmg_var > 1 ? rng_range(d->dmg_var) : 0);
            int dmg = player_take_dmg(p, raw);
            if (p->hp <= 0) {
                p->hp = 0;
                p->dead = true;
                log_push("mob", "%c rebalances the cluster into oblivion!", d->glyph);
                return;
            }
            log_push("mob", "%c sweeps through [-%d]", d->glyph, dmg);
            aoe_neighbors(m, all, n_mobs, raw);
            player_thorns_hit(p, m);
            return;
        }

        if (d->flags & MF_APPLY_MEETING) {
            int raw = m->atk + (d->dmg_var > 1 ? rng_range(d->dmg_var) : 0);
            int dmg = player_take_dmg(p, raw);
            if (p->hp <= 0) {
                p->hp = 0;
                p->dead = true;
                log_push("mob", "%c writes you up. cluster is dead.", d->glyph);
                return;
            }
            int t = d->meeting_turns > 0 ? d->meeting_turns : 3;
            /* Cooldown so the auditor can't immediately re-meeting us the
             * turn after one ends — that locked the player out of every
             * other turn forever. counter ticks down each mob_step (see
             * top of this function via the AOE/regen path siblings). */
            if (p->status == SS_NONE && m->counter <= 0) {
                p->status = SS_IN_MEETING;
                p->status_turns = t;
                m->counter = t + 4;   /* 4 free turns post-meeting */
                log_push("mob", "%c calls a review [-%d, mtg %dt]", d->glyph, dmg, t);
            } else {
                log_push("mob", "%c writes you up [-%d]", d->glyph, dmg);
            }
            player_thorns_hit(p, m);
            return;
        }

        if (d->flags & MF_NOATK) {
            if (m->kind == M_STAKEHOLDER && rng_range(2) == 0) {
                log_push("mob", "%s",
                         STAKEHOLDER_LINES[rng_range(N_STAKEHOLDER_LINES)]);
            }
            return;
        }

        combat_mob_hits_player(m, p);
        return;
    }

    if (d->flags & MF_IMMOBILE) return;
    mob_chase_step(m, p, lvl, all, n_mobs);
}
