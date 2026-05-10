#include "params.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GameParams g_params;

void params_defaults(GameParams *gp) {
    memset(gp, 0, sizeof(*gp));

    gp->player.hp_max         = 20;
    gp->player.atk            = 1;
    gp->player.caffeine_max   = 100;
    gp->spawn.n_mobs_base     = 3;
    gp->spawn.depth_scale_pct = 100;

    gp->status.meeting_chance_per_1000 = 5;     /* 0.5% per turn */
    gp->status.meeting_min_turns       = 2;
    gp->status.meeting_max_turns       = 4;
    gp->status.burnout_turns           = 5;
    gp->status.burnout_caffeine_after  = 50;
    gp->status.caffeine_warn_at        = 30;
    gp->status.caffeine_low_at         = 10;

    gp->mobs[M_PRODUCER] = (MobDef){
        .name = "producer", .glyph = 'p',
        .hp = 4, .atk = 1, .dmg_var = 2, .miss_pct = 25, .xp = 2,
        .min_floor = 1, .max_floor = 10,
        .hp_per_floor = 0, .atk_per_floor = 0,    /* iconic intro mob — flat */
    };
    gp->mobs[M_CONSUMER] = (MobDef){
        .name = "consumer", .glyph = 'c',
        .hp = 5, .atk = 1, .dmg_var = 2, .miss_pct = 25, .xp = 3,
        .flags = MF_LAG_ACCUM, .crash_at = 10,
        .min_floor = 1, .max_floor = 10,
        .hp_per_floor = 0, .atk_per_floor = 0,
    };
    gp->mobs[M_HOT_PARTITION] = (MobDef){
        .name = "hot partition", .glyph = 'H',
        .hp = 15, .atk = 3, .dmg_var = 0, .miss_pct = 0, .xp = 6,
        .flags = MF_IMMOBILE | MF_BURNS_ADJ,
        .min_floor = 5, .max_floor = 10,
        .hp_per_floor = 1,
    };
    gp->mobs[M_PRODUCT_TEAM] = (MobDef){
        .name = "product team", .glyph = '?',
        .hp = 6, .atk = 0, .dmg_var = 0, .miss_pct = 0, .xp = 4,
        .flags = MF_NOATK | MF_MUTATES,
        .mutate_at = 5, .mutate_to = M_INCIDENT,
        .min_floor = 3, .max_floor = 10,
        .hp_per_floor = 1,
    };
    gp->mobs[M_INCIDENT] = (MobDef){
        .name = "incident", .glyph = '!',
        .hp = 8, .atk = 3, .dmg_var = 2, .miss_pct = 10, .xp = 5,
        .hp_per_floor = 1, .atk_per_floor = 0,
        /* min_floor = 0: never spawned directly; born from ? mutation. */
    };
    gp->mobs[M_STAKEHOLDER] = (MobDef){
        .name = "stakeholder", .glyph = 'S',
        .hp = 8, .atk = 0, .dmg_var = 0, .miss_pct = 0, .xp = 1,
        .flags = MF_NOATK,
        .min_floor = 2, .max_floor = 10,
        /* harmless filler — no scaling */
    };
    /* Late-game introductions, staggered one-per-floor so the
     * difficulty curve doesn't cliff. */
    gp->mobs[M_REBALANCE_STORM] = (MobDef){
        .name = "rebalance storm", .glyph = 'R',
        /* AoE is the trick; HP is low so it CAN be melee'd down. */
        .hp = 8, .atk = 2, .dmg_var = 2, .miss_pct = 30, .xp = 12,
        .flags = MF_AOE,
        .min_floor = 7, .max_floor = 10,
        .hp_per_floor = 1,
    };
    gp->mobs[M_TECH_DEBT] = (MobDef){
        .name = "tech debt", .glyph = 'T',
        .hp = 30, .atk = 1, .dmg_var = 0, .miss_pct = 0, .xp = 7,
        .flags = MF_IMMOBILE | MF_REGEN,
        .regen = 2,
        .min_floor = 8, .max_floor = 10,
        .hp_per_floor = 2,
    };
    gp->mobs[M_AUDITOR] = (MobDef){
        .name = "auditor", .glyph = 'A',
        .hp = 22, .atk = 3, .dmg_var = 1, .miss_pct = 10, .xp = 11,
        .flags = MF_APPLY_MEETING,
        .meeting_turns = 2,
        .min_floor = 9, .max_floor = 10,
        .hp_per_floor = 1,
    };
    gp->mobs[M_OOMKILLER] = (MobDef){
        .name = "oomkiller", .glyph = 'O',
        /* Tuned from the design's true instakill to a 1-2-shot threat
         * so adjacency isn't a guaranteed game-end. */
        .hp = 10, .atk = 12, .dmg_var = 2, .miss_pct = 5, .xp = 8,
        .min_floor = 10, .max_floor = 10,
        /* atk already huge — no scaling */
    };
    gp->mobs[M_ZOOKEEPER] = (MobDef){
        .name = "zookeeper ghost", .glyph = 'Z',
        .hp = 18, .atk = 3, .dmg_var = 2, .miss_pct = 20, .xp = 10,
        .flags = MF_PHASING,
        .min_floor = 10, .max_floor = 10,
        .hp_per_floor = 1,
    };
    gp->mobs[M_TOPIC_BOSS] = (MobDef){
        .name = "the original cluster", .glyph = '*',
        .hp = 25, .atk = 2, .dmg_var = 1, .miss_pct = 30, .xp = 100,
        .flags = MF_IMMOBILE | MF_BOSS,
        /* min_floor / max_floor = 0: never spawned via spawn_mobs;
         * placed directly by main.c on F10 via spawn_boss. */
    };

    gp->items[IT_NONE] = (ItemDef){
        .name = "(empty)",  .kind = IK_KIND_COUNT, .glyph = ' ', .power = 0,
    };
    gp->items[IT_TERMINAL] = (ItemDef){
        .name = "terminal", .kind = IK_WEAPON,     .glyph = ')', .power = 2,
    };
    gp->items[IT_COFFEE] = (ItemDef){
        .name = "coffee",   .kind = IK_POTION,     .glyph = '!',
        .power = 5, .caffeine_restore = 50,
    };
    gp->items[IT_HOODIE] = (ItemDef){
        .name = "hoodie",   .kind = IK_ARMOR,      .glyph = '[',
        .defense = 2,
    };
    gp->items[IT_ENERGY_DRINK] = (ItemDef){
        .name = "energy drink", .kind = IK_POTION, .glyph = '!',
        .power = 0, .caffeine_restore = 80,
    };
    gp->items[IT_BACKPRESSURE] = (ItemDef){
        /* The admin's secret weapon: just turn it off and on again.
         * Wipes producers, consumers, hot partitions and tech debt
         * from the level — but only because they'll come back later. */
        .name = "broker-restart", .kind = IK_POTION, .glyph = '!',
        .power = 0, .caffeine_restore = 0,
        .quaff_kills = KT_BROKER_RESTART,
    };
    gp->items[IT_RUNBOOK] = (ItemDef){
        .name = "runbook", .kind = IK_POTION, .glyph = '~',
        .kills_room_on_quaff = true,
    };
    gp->items[IT_MUG_SHIELD] = (ItemDef){
        .name = "mug shield", .kind = IK_ARMOR, .glyph = '[',
        .defense = 1, .thorns = 1,
    };
    gp->items[IT_ENERGY_BAR] = (ItemDef){
        .name = "energy bar", .kind = IK_POTION, .glyph = '!',
        .power = 8, .caffeine_restore = 30,
    };
    gp->items[IT_WHITEBOARD_MARKER] = (ItemDef){
        .name = "whiteboard", .kind = IK_WEAPON, .glyph = ')',
        .power = 2, .weapon_aoe = true,
    };
    gp->items[IT_PAGER] = (ItemDef){
        .name = "pager", .kind = IK_WEAPON, .glyph = ')',
        .power = 4, .cursed_meeting_chance = 8,
    };
    gp->items[IT_ADR_STACK] = (ItemDef){
        .name = "adr stack", .kind = IK_ARMOR, .glyph = '[',
        .defense = 3,
    };
    gp->items[IT_RUNBOOK_BINDER] = (ItemDef){
        .name = "runbook binder", .kind = IK_ARMOR, .glyph = '[',
        .defense = 1, .auto_revive = true,
    };
    gp->items[IT_THROTTLING] = (ItemDef){
        .name = "throttling", .kind = IK_POTION, .glyph = '~',
        .kills_adjacent_on_quaff = true,
    };
    gp->items[IT_KILL_9] = (ItemDef){
        .name = "kill -9", .kind = IK_POTION, .glyph = '~',
        .kills_one_on_quaff = true,
    };

    /* Scrolls (use ? glyph but spawn as items, distinct from product team). */
    gp->items[IT_MIGRATION] = (ItemDef){
        .name = "migration",       .kind = IK_POTION, .glyph = '%',
        .quaff_kills = KT_PHASING,
    };
    gp->items[IT_DECLINE_MEETING] = (ItemDef){
        .name = "decline meeting", .kind = IK_POTION, .glyph = '%',
        .clears_meeting_on_quaff = true,
    };
    gp->items[IT_COMPLIANCE] = (ItemDef){
        .name = "compliance",      .kind = IK_POTION, .glyph = '%',
        .quaff_kills = KT_APPLY_MEETING,
    };

    /* Wands ('/' glyph — classic Rogue). */
    gp->items[IT_SCHEMA_REGISTRY] = (ItemDef){
        .name = "schema registry", .kind = IK_POTION, .glyph = '/',
        .quaff_kills = KT_PRODUCERS,
    };
    gp->items[IT_TIER_STORAGE] = (ItemDef){
        .name = "tier storage",    .kind = IK_POTION, .glyph = '/',
        .quaff_kills = KT_IMMOBILE,
    };
}

void params_apply(const GameParams *gp) {
    g_params = *gp;
    memcpy(MOB_DEFS,  gp->mobs,  sizeof(gp->mobs));
    memcpy(ITEM_DEFS, gp->items, sizeof(gp->items));
}

/* ------------------------------------------------------------------ */
/*  INI loader                                                         */
/* ------------------------------------------------------------------ */

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    char *end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) *end-- = '\0';
    return s;
}

static int parse_flags(const char *s) {
    int f = 0;
    char buf[256];
    strncpy(buf, s, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char *save = NULL;
    for (char *tok = strtok_r(buf, ", \t", &save); tok;
         tok = strtok_r(NULL, ", \t", &save)) {
        if      (!strcmp(tok, "immobile"))      f |= MF_IMMOBILE;
        else if (!strcmp(tok, "burns_adj"))     f |= MF_BURNS_ADJ;
        else if (!strcmp(tok, "lag_accum"))     f |= MF_LAG_ACCUM;
        else if (!strcmp(tok, "mutates"))       f |= MF_MUTATES;
        else if (!strcmp(tok, "noatk"))         f |= MF_NOATK;
        else if (!strcmp(tok, "invuln"))        f |= MF_INVULN;
        else if (!strcmp(tok, "aoe"))           f |= MF_AOE;
        else if (!strcmp(tok, "phasing"))       f |= MF_PHASING;
        else if (!strcmp(tok, "instakill"))     f |= MF_INSTAKILL;
        else if (!strcmp(tok, "regen"))         f |= MF_REGEN;
        else if (!strcmp(tok, "apply_meeting")) f |= MF_APPLY_MEETING;
        else if (!strcmp(tok, "boss"))          f |= MF_BOSS;
        else if (!strcmp(tok, "none"))          ;
        else fprintf(stderr, "params: unknown flag '%s'\n", tok);
    }
    return f;
}

static int parse_mob_kind(const char *s) {
    if (!strcmp(s, "producer"))         return M_PRODUCER;
    if (!strcmp(s, "consumer"))         return M_CONSUMER;
    if (!strcmp(s, "hot_partition"))    return M_HOT_PARTITION;
    if (!strcmp(s, "product_team"))     return M_PRODUCT_TEAM;
    if (!strcmp(s, "incident"))         return M_INCIDENT;
    if (!strcmp(s, "stakeholder"))      return M_STAKEHOLDER;
    if (!strcmp(s, "rebalance_storm"))  return M_REBALANCE_STORM;
    if (!strcmp(s, "zookeeper"))        return M_ZOOKEEPER;
    if (!strcmp(s, "oomkiller"))        return M_OOMKILLER;
    if (!strcmp(s, "tech_debt"))        return M_TECH_DEBT;
    if (!strcmp(s, "auditor"))          return M_AUDITOR;
    if (!strcmp(s, "topic_boss"))       return M_TOPIC_BOSS;
    return -1;
}

static int parse_item_id(const char *s) {
    if (!strcmp(s, "terminal"))         return IT_TERMINAL;
    if (!strcmp(s, "coffee"))           return IT_COFFEE;
    if (!strcmp(s, "hoodie"))           return IT_HOODIE;
    if (!strcmp(s, "energy_drink"))     return IT_ENERGY_DRINK;
    if (!strcmp(s, "backpressure"))     return IT_BACKPRESSURE;
    if (!strcmp(s, "runbook"))          return IT_RUNBOOK;
    if (!strcmp(s, "mug_shield"))       return IT_MUG_SHIELD;
    if (!strcmp(s, "energy_bar"))       return IT_ENERGY_BAR;
    if (!strcmp(s, "whiteboard"))       return IT_WHITEBOARD_MARKER;
    if (!strcmp(s, "pager"))            return IT_PAGER;
    if (!strcmp(s, "adr_stack"))        return IT_ADR_STACK;
    if (!strcmp(s, "runbook_binder"))   return IT_RUNBOOK_BINDER;
    if (!strcmp(s, "throttling"))       return IT_THROTTLING;
    if (!strcmp(s, "kill_9"))           return IT_KILL_9;
    if (!strcmp(s, "migration"))        return IT_MIGRATION;
    if (!strcmp(s, "decline_meeting"))  return IT_DECLINE_MEETING;
    if (!strcmp(s, "compliance"))       return IT_COMPLIANCE;
    if (!strcmp(s, "schema_registry"))  return IT_SCHEMA_REGISTRY;
    if (!strcmp(s, "tier_storage"))     return IT_TIER_STORAGE;
    return -1;
}

static void apply_kv(GameParams *gp, const char *section, const char *key,
                     const char *val) {
    if (!strcmp(section, "player")) {
        if      (!strcmp(key, "hp"))           gp->player.hp_max       = atoi(val);
        else if (!strcmp(key, "atk"))          gp->player.atk          = atoi(val);
        else if (!strcmp(key, "caffeine_max")) gp->player.caffeine_max = atoi(val);
        return;
    }
    if (!strcmp(section, "spawn")) {
        if      (!strcmp(key, "n_mobs_base"))     gp->spawn.n_mobs_base = atoi(val);
        else if (!strcmp(key, "depth_scale_pct")) gp->spawn.depth_scale_pct = atoi(val);
        else if (!strcmp(key, "restore_on_descend")) gp->spawn.restore_on_descend = atoi(val) != 0;
        return;
    }
    if (!strcmp(section, "status")) {
        if      (!strcmp(key, "meeting_chance_per_1000")) gp->status.meeting_chance_per_1000 = atoi(val);
        else if (!strcmp(key, "meeting_min_turns"))       gp->status.meeting_min_turns = atoi(val);
        else if (!strcmp(key, "meeting_max_turns"))       gp->status.meeting_max_turns = atoi(val);
        else if (!strcmp(key, "burnout_turns"))           gp->status.burnout_turns = atoi(val);
        else if (!strcmp(key, "burnout_caffeine_after")) gp->status.burnout_caffeine_after = atoi(val);
        else if (!strcmp(key, "caffeine_warn_at"))       gp->status.caffeine_warn_at = atoi(val);
        else if (!strcmp(key, "caffeine_low_at"))        gp->status.caffeine_low_at = atoi(val);
        return;
    }
    if (!strncmp(section, "mob.", 4)) {
        int k = parse_mob_kind(section + 4);
        if (k < 0) return;
        MobDef *m = &gp->mobs[k];
        if      (!strcmp(key, "hp"))         m->hp        = atoi(val);
        else if (!strcmp(key, "atk"))        m->atk       = atoi(val);
        else if (!strcmp(key, "dmg_var"))    m->dmg_var   = atoi(val);
        else if (!strcmp(key, "miss_pct"))   m->miss_pct  = atoi(val);
        else if (!strcmp(key, "xp"))         m->xp        = atoi(val);
        else if (!strcmp(key, "flags"))      m->flags     = parse_flags(val);
        else if (!strcmp(key, "crash_at"))   m->crash_at  = atoi(val);
        else if (!strcmp(key, "mutate_at"))  m->mutate_at = atoi(val);
        else if (!strcmp(key, "mutate_to")) {
            int mk = parse_mob_kind(val);
            if (mk >= 0) m->mutate_to = (MobKind)mk;
        }
        else if (!strcmp(key, "regen"))         m->regen = atoi(val);
        else if (!strcmp(key, "meeting_turns")) m->meeting_turns = atoi(val);
        else if (!strcmp(key, "min_floor"))     m->min_floor = atoi(val);
        else if (!strcmp(key, "max_floor"))     m->max_floor = atoi(val);
        else if (!strcmp(key, "hp_per_floor"))  m->hp_per_floor = atoi(val);
        else if (!strcmp(key, "atk_per_floor")) m->atk_per_floor = atoi(val);
        return;
    }
    if (!strncmp(section, "item.", 5)) {
        int it = parse_item_id(section + 5);
        if (it < 0) return;
        ItemDef *i = &gp->items[it];
        if      (!strcmp(key, "power"))            i->power = atoi(val);
        else if (!strcmp(key, "caffeine_restore")) i->caffeine_restore = atoi(val);
        else if (!strcmp(key, "defense"))          i->defense = atoi(val);
        else if (!strcmp(key, "thorns"))           i->thorns = atoi(val);
        else if (!strcmp(key, "weapon_aoe"))       i->weapon_aoe = atoi(val) != 0;
        else if (!strcmp(key, "auto_revive"))      i->auto_revive = atoi(val) != 0;
        else if (!strcmp(key, "cursed_meeting"))   i->cursed_meeting_chance = atoi(val);
        else if (!strcmp(key, "quaff_kills")) {
            if      (!strcmp(val, "broker_restart")) i->quaff_kills = KT_BROKER_RESTART;
            else if (!strcmp(val, "phasing"))        i->quaff_kills = KT_PHASING;
            else if (!strcmp(val, "apply_meeting"))  i->quaff_kills = KT_APPLY_MEETING;
            else if (!strcmp(val, "producers"))      i->quaff_kills = KT_PRODUCERS;
            else if (!strcmp(val, "immobile"))       i->quaff_kills = KT_IMMOBILE;
            else                                     i->quaff_kills = KT_NONE;
        }
        else if (!strcmp(key, "kills_room"))       i->kills_room_on_quaff = atoi(val) != 0;
        else if (!strcmp(key, "kills_adjacent"))   i->kills_adjacent_on_quaff = atoi(val) != 0;
        else if (!strcmp(key, "kills_one"))        i->kills_one_on_quaff = atoi(val) != 0;
        else if (!strcmp(key, "clears_meeting"))   i->clears_meeting_on_quaff = atoi(val) != 0;
        return;
    }
}

bool params_load(GameParams *gp, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "params: cannot open '%s'\n", path);
        return false;
    }

    char line[256];
    char section[64] = "";
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        for (char *p = s; *p; p++) {
            if (*p == '#' || *p == ';') { *p = '\0'; break; }
        }
        s = trim(s);
        if (!*s) continue;

        if (*s == '[') {
            char *end = strchr(s, ']');
            if (!end) continue;
            *end = '\0';
            strncpy(section, s + 1, sizeof(section) - 1);
            section[sizeof(section) - 1] = '\0';
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim(s);
        char *val = trim(eq + 1);
        apply_kv(gp, section, key, val);
    }
    fclose(f);
    return true;
}

const char *params_difficulty_path(const char *name) {
    static char buf[256];
    snprintf(buf, sizeof(buf), "params/%s.ini", name);
    return buf;
}

