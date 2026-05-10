#ifndef KROUGE_META_H
#define KROUGE_META_H

#include <stdbool.h>
#include <stdint.h>

/* Persistent meta-progression: runs are appended to ~/.krouge/runs.jsonl
 * and unlocks are tracked in ~/.krouge/unlocks.txt (one mode per line
 * for first victories). */

typedef struct {
    int  recent_n;          /* 0..3 */
    char recent_lines[3][96];   /* short summary per recent run */
    bool first_victory[8];   /* by an internal mode index */
} MetaSummary;

/* Append a run record on game over. Outcome strings: "win" / "died" / "stalled". */
void meta_record_run(uint64_t seed, const char *mode, const char *outcome,
                     int floor, int tickets, int turns, const char *session_id);

/* Mark this mode as having had at least one victory. Returns true iff this
 * was the first time. */
bool meta_unlock_first_victory(const char *mode);

/* Check if a named unlock marker exists in unlocks.txt. Used for one-off
 * grants like the Kafka principal class unlock. */
bool meta_has_unlock(const char *name);

/* Pull the last 3 lines from the runs log into a printable form. */
void meta_load_summary(MetaSummary *out);

/* Count total runs whose outcome is "win" across the whole runs log.
 * Used to grant a small permanent boon to the next attempt. */
int  meta_count_total_wins(void);

/* Runbook slots and unlocks — per-victory persistent items. */
#define MAX_RUNBOOKS 8

typedef enum {
    RB_NONE               = 0,
    RB_IDEMPOTENCE        = 1 << 0,  /* 25% mob hits do 0 dmg */
    RB_EXACTLY_ONCE       = 1 << 1,  /* first kill per floor +5 tickets */
    RB_CONSUMER_REBALANCE = 1 << 2,  /* consumer crash dmg halved */
    RB_LEADER_ELECTION    = 1 << 3,  /* one extra resurrect this run */
    RB_SCHEMA_EVOLUTION   = 1 << 4,  /* product team mutate_at doubled */
    RB_VENDOR_LOCKIN      = 1 << 5,  /* +2 base atk; small meeting bump */
    RB_OBSERVABILITY      = 1 << 6,  /* stairs location logged at floor start */
    RB_BACKWARDS_COMPAT   = 1 << 7,  /* +1 hp on every quaff effect */
} RunbookFlags;

typedef struct {
    int  n;
    char names[MAX_RUNBOOKS][32];
} RunbookList;

void meta_load_runbooks(RunbookList *out);
void meta_unlock_random_runbook(void);            /* called on victory */
int  meta_runbook_slots(int total_wins);          /* slots = wins / 3, capped */
int  meta_runbook_name_to_flag(const char *name); /* RunbookFlags or 0 */

#endif
