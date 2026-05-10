#include "combat.h"

#include "item.h"
#include "log.h"
#include "meta.h"
#include "mob.h"
#include "rng.h"

/* Per-mob attack flavor for the generic melee path (p, c, !, Z and any
 * other kind without a special hit handler in mob_step). Each verb slots
 * into "%c <verb> you [-N]" / "%c <miss>". Mobs that already have their
 * own hit text in mob.c (H burns, R sweeps, A reviews, O instakills,
 * boss summons) never reach here. */
static const char *mob_hit_verb(MobKind k) {
    switch (k) {
        case M_PRODUCER:  return "floods events at";
        case M_CONSUMER:  return "poll-loops on";
        case M_INCIDENT:  return "pages";
        case M_ZOOKEEPER: return "fences";
        default:          return "destabilizes";
    }
}
static const char *mob_miss_verb(MobKind k) {
    switch (k) {
        case M_PRODUCER:  return "NACKs";
        case M_CONSUMER:  return "times out polling";
        case M_INCIDENT:  return "pages someone else";
        case M_ZOOKEEPER: return "phases through nothing";
        default:          return "misses";
    }
}
static const char *mob_armor_verb(MobKind k) {
    switch (k) {
        case M_PRODUCER:  return "is back-pressured by your armor";
        case M_CONSUMER:  return "lags behind your armor";
        case M_INCIDENT:  return "is acked by your armor";
        case M_ZOOKEEPER: return "is fenced off by your armor";
        default:          return "bounces off your armor";
    }
}

static int player_dmg(const Player *p) {
    int base = p->atk;
    if (p->weapon >= 0 && p->weapon < INV_SLOTS) {
        ItemDefId id = p->inv[p->weapon];
        if (id != IT_NONE && ITEM_DEFS[id].kind == IK_WEAPON)
            base = ITEM_DEFS[id].power;
    }
    return base + rng_range(2);
}

/* Reduce incoming damage by worn armor's defense, floored at 0. If the
 * hit would be lethal, two safeties may fire (in order):
 *   1. worn armor with auto_revive (consumes the armor)
 *   2. RB_LEADER_ELECTION runbook (once per run) */
int player_take_dmg(Player *p, int dmg) {
    /* RB_IDEMPOTENCE: 25% chance the hit is "deduplicated" to 0. */
    if ((p->runbooks & RB_IDEMPOTENCE) && rng_range(100) < 25) {
        log_push("dev", "(idempotence) hit deduplicated");
        return 0;
    }

    if (p->armor >= 0 && p->armor < INV_SLOTS) {
        ItemDefId aid = p->inv[p->armor];
        if (aid != IT_NONE && ITEM_DEFS[aid].kind == IK_ARMOR) {
            dmg -= ITEM_DEFS[aid].defense;
            if (dmg < 0) dmg = 0;
        }
    }
    p->hp -= dmg;
    if (p->hp <= 0 && p->armor >= 0 && p->armor < INV_SLOTS) {
        ItemDefId aid = p->inv[p->armor];
        if (aid != IT_NONE && ITEM_DEFS[aid].auto_revive) {
            p->hp = p->hp_max / 2;
            log_push("dev", "your %s saves you (-armor)", ITEM_DEFS[aid].name);
            p->inv[p->armor] = IT_NONE;
            p->armor = -1;
        }
    }
    if (p->hp <= 0 && (p->runbooks & RB_LEADER_ELECTION)
        && !p->leader_election_used) {
        p->hp = p->hp_max / 2;
        p->leader_election_used = true;
        log_push("dev", "(leader-election) cluster votes you back in");
    }
    return dmg;
}

int player_thorns_hit(const Player *p, Mob *attacker) {
    if (!attacker || !attacker->alive) return 0;
    if (p->armor < 0 || p->armor >= INV_SLOTS) return 0;
    ItemDefId aid = p->inv[p->armor];
    if (aid == IT_NONE || ITEM_DEFS[aid].kind != IK_ARMOR) return 0;
    int t = ITEM_DEFS[aid].thorns;
    if (t <= 0) return 0;
    attacker->hp -= t;
    if (attacker->hp <= 0) {
        attacker->alive = false;
        log_push("dev", "%c shattered against your armor", attacker->glyph);
    }
    return t;
}

void combat_player_hits_mob(Player *p, Mob *m) {
    const MobDef *d = &MOB_DEFS[m->kind];
    if (d->flags & MF_INVULN) {
        log_push("dev", "%c waves you away.", d->glyph);
        return;
    }

    /* Lag-induced fumble: above 100 lag, every 10 lag adds 1% miss chance. */
    int lag_miss = 0;
    if (p->lag > 100) {
        lag_miss = (p->lag - 100) / 10;
        if (lag_miss > 25) lag_miss = 25;
    }
    if (lag_miss > 0 && rng_range(100) < lag_miss) {
        log_push("dev", "(lag) you fumble — hit lost");
        return;
    }

    /* RB_VENDOR_LOCKIN: cursed boost — +2 to base atk. */
    int dmg = player_dmg(p);
    if (p->runbooks & RB_VENDOR_LOCKIN) dmg += 2;

    m->hp -= dmg;
    if (m->hp <= 0) {
        m->alive = false;
        int xp = d->xp;
        /* RB_OBSERVABILITY: see what's going on, milk +25% tickets per kill. */
        if (p->runbooks & RB_OBSERVABILITY) xp += xp / 4;
        if ((p->runbooks & RB_EXACTLY_ONCE) && !p->first_kill_used) {
            p->first_kill_used = true;
            xp += 5;
            p->tickets += xp;
            log_push("dev", "you close %c [+%d, exactly-once bonus]",
                     d->glyph, xp);
        } else {
            p->tickets += xp;
            log_push("dev", "you close %c [+%d ticket%s]",
                     d->glyph, xp, xp == 1 ? "" : "s");
        }
    } else {
        log_push("dev", "you patch %c [-%d]", d->glyph, dmg);
    }
}

void combat_mob_hits_player(Mob *m, Player *p) {
    const MobDef *d = &MOB_DEFS[m->kind];
    if (d->miss_pct > 0 && rng_range(100) < d->miss_pct) {
        log_push("mob", "%c %s", d->glyph, mob_miss_verb(m->kind));
        return;
    }
    int var = d->dmg_var > 1 ? rng_range(d->dmg_var) : 0;
    int raw = m->atk + var;
    /* RB_BACKWARDS_COMPAT: -1 incoming from data-plane workload mobs
     * (the classic p/c/! that have stuck around since F1). */
    if ((p->runbooks & RB_BACKWARDS_COMPAT)
        && (m->kind == M_PRODUCER || m->kind == M_CONSUMER
            || m->kind == M_INCIDENT)) {
        if (raw > 0) raw--;
    }
    int dmg = player_take_dmg(p, raw);
    if (p->hp <= 0) {
        p->hp   = 0;
        p->dead = true;
        log_push("mob", "%c crashes the cluster!", d->glyph);
    } else if (dmg == 0) {
        log_push("mob", "%c %s", d->glyph, mob_armor_verb(m->kind));
    } else {
        log_push("mob", "%c %s you [-%d]", d->glyph, mob_hit_verb(m->kind), dmg);
    }
    player_thorns_hit(p, m);
}
