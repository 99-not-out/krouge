#include "meta.h"

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static const char *home_dir(void) {
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    return pw ? pw->pw_dir : ".";
}

static void ensure_meta_dir(char *out_path, size_t cap) {
    snprintf(out_path, cap, "%s/.krouge", home_dir());
    mkdir(out_path, 0755);
}

static void runs_path(char *out, size_t cap) {
    char dir[256];
    ensure_meta_dir(dir, sizeof(dir));
    snprintf(out, cap, "%s/runs.jsonl", dir);
}

static void unlocks_path(char *out, size_t cap) {
    char dir[256];
    ensure_meta_dir(dir, sizeof(dir));
    snprintf(out, cap, "%s/unlocks.txt", dir);
}

void meta_record_run(uint64_t seed, const char *mode, const char *outcome,
                     int floor, int tickets, int turns, const char *session_id) {
    char path[256];
    runs_path(path, sizeof(path));
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f,
            "{\"seed\":%llu,\"mode\":\"%s\",\"outcome\":\"%s\","
            "\"floor\":%d,\"tickets\":%d,\"turns\":%d,\"session\":\"%s\"}\n",
            (unsigned long long)seed,
            mode ? mode : "devhell",
            outcome ? outcome : "?",
            floor, tickets, turns,
            session_id ? session_id : "");
    fclose(f);
}

bool meta_has_unlock(const char *name) {
    if (!name) return false;
    char path[256];
    unlocks_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[128];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcmp(line, name)) { found = true; break; }
    }
    fclose(f);
    return found;
}

bool meta_unlock_first_victory(const char *mode) {
    if (!mode) return false;
    char path[256];
    unlocks_path(path, sizeof(path));

    /* Already unlocked? */
    FILE *r = fopen(path, "r");
    if (r) {
        char line[64];
        while (fgets(line, sizeof(line), r)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (!strcmp(line, mode)) { fclose(r); return false; }
        }
        fclose(r);
    }

    FILE *a = fopen(path, "a");
    if (!a) return true;   /* won, but couldn't persist — caller still informed */
    fprintf(a, "%s\n", mode);
    fclose(a);
    return true;
}

void meta_load_summary(MetaSummary *out) {
    out->recent_n = 0;
    for (int i = 0; i < 3; i++) out->recent_lines[i][0] = '\0';

    char path[256];
    runs_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return;

    /* tail: keep the last 3 lines we encounter. */
    char ring[3][96];
    int n = 0, head = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!*line) continue;
        snprintf(ring[head], sizeof(ring[head]), "%s", line);
        head = (head + 1) % 3;
        if (n < 3) n++;
    }
    fclose(f);

    /* Walk from oldest to newest into out->recent_lines. */
    int start = (head - n + 3) % 3;
    for (int i = 0; i < n; i++) {
        snprintf(out->recent_lines[i], sizeof(out->recent_lines[i]),
                 "%s", ring[(start + i) % 3]);
    }
    out->recent_n = n;
}

static void runbooks_path(char *out, size_t cap) {
    char dir[256];
    ensure_meta_dir(dir, sizeof(dir));
    snprintf(out, cap, "%s/runbooks.txt", dir);
}

/* Pool of named runbooks players can earn. Effects are TBD — for now
 * unlocking just adds the name to the persistent list. */
static const char *RUNBOOK_POOL[] = {
    "idempotence",
    "exactly-once",
    "backwards-compat",
    "observability",
    "vendor-lockin",
    "schema-evolution",
    "consumer-rebalance",
    "leader-election",
};
static const int N_RUNBOOK_POOL =
    (int)(sizeof(RUNBOOK_POOL) / sizeof(RUNBOOK_POOL[0]));

void meta_load_runbooks(RunbookList *out) {
    out->n = 0;
    char path[256];
    runbooks_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f) && out->n < MAX_RUNBOOKS) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!*line) continue;
        snprintf(out->names[out->n], sizeof(out->names[0]), "%s", line);
        out->n++;
    }
    fclose(f);
}

void meta_unlock_random_runbook(void) {
    RunbookList have;
    meta_load_runbooks(&have);

    /* Pick a name we don't already own. */
    int tried[16] = {0};
    for (int attempts = 0; attempts < N_RUNBOOK_POOL * 2; attempts++) {
        int idx = attempts % N_RUNBOOK_POOL;
        if (tried[idx]) continue;
        tried[idx] = 1;
        bool owned = false;
        for (int i = 0; i < have.n; i++) {
            if (!strcmp(have.names[i], RUNBOOK_POOL[idx])) { owned = true; break; }
        }
        if (owned) continue;
        char path[256];
        runbooks_path(path, sizeof(path));
        FILE *f = fopen(path, "a");
        if (!f) return;
        fprintf(f, "%s\n", RUNBOOK_POOL[idx]);
        fclose(f);
        return;
    }
    /* All owned — nothing more to unlock. */
}

int meta_runbook_slots(int total_wins) {
    int slots = total_wins / 3;
    if (slots > 4) slots = 4;
    return slots;
}

int meta_runbook_name_to_flag(const char *name) {
    if (!name) return 0;
    if (!strcmp(name, "idempotence"))         return RB_IDEMPOTENCE;
    if (!strcmp(name, "exactly-once"))        return RB_EXACTLY_ONCE;
    if (!strcmp(name, "consumer-rebalance"))  return RB_CONSUMER_REBALANCE;
    if (!strcmp(name, "leader-election"))     return RB_LEADER_ELECTION;
    if (!strcmp(name, "schema-evolution"))    return RB_SCHEMA_EVOLUTION;
    if (!strcmp(name, "vendor-lockin"))       return RB_VENDOR_LOCKIN;
    if (!strcmp(name, "observability"))       return RB_OBSERVABILITY;
    if (!strcmp(name, "backwards-compat"))    return RB_BACKWARDS_COMPAT;
    return 0;
}

int meta_count_total_wins(void) {
    char path[256];
    runs_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int wins = 0;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "\"outcome\":\"win\"")) wins++;
    }
    fclose(f);
    return wins;
}
