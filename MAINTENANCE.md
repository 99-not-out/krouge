# krouge — maintenance

Technical notes for hacking on krouge: the simulator, debug flags, params
files, file layout, and the persistent meta state.

For the player-facing manual see [README.md](README.md). For the in-game
quick reference run `./krouge --help` (it dumps the full bestiary and
items table at runtime so the binary is always the source of truth).

## File layout

```
krouge/
  Makefile
  README.md
  MAINTENANCE.md
  src/
    main.c       entry, game loop, --help, win/death screens
    types.h      Player / Mob / status / level structs, enums
    rng.[ch]     PCG32
    map.[ch]     BSP procgen + boss-arena layout
    mob.[ch]     bestiary table, AI dispatch, special behaviors
    item.[ch]    item table, ItemKind / KillTargets enums
    combat.[ch]  player <-> mob damage, runbook effects
    params.[ch]  GameParams struct + INI loader, mode lookup
    log.[ch]     ring buffer + JSONL session log + sim trace hook
    meta.[ch]    ~/.krouge persistence: runs, unlocks, runbooks
    ui.[ch]      ncurses render and input
    util.[ch]    small helpers
  sim.c          headless balance simulator (single file)
  params/        per-mode .ini overlays
    conduktorised.ini
    rubber-ducked.ini
    on-call.ini
    devhell.ini
    prod-fire.ini
  sessions/      per-run JSONL session logs (kcat-loadable)
```

There's no header / source split beyond what's shown; everything is C99,
single binary, no external dependencies other than libc and ncurses.

## Build

```
make        # ./krouge
make sim    # ./sim
make clean
```

Default flags: `-Wall -Wextra -Wpedantic -std=c99 -O2 -Isrc`. The build is
clean at those warning levels — keep it that way.

## Params and difficulty modes

Game-tunable values live in `GameParams` (see `src/params.h`). At startup
the binary calls `params_defaults()` (effectively the `devhell` baseline),
then optionally overlays an INI file selected by `--difficulty <mode>` or
`--params <path>`. INI keys silently ignore unknowns so older configs keep
working.

To add a new mode: drop `params/<name>.ini` and run `./krouge --difficulty
<name>`. The INI sections currently supported:

```
[player]      hp, atk, caffeine_max
[spawn]       n_mobs_base, depth_scale_pct, restore_on_descend
[status]      meeting_chance_per_1000, meeting_min/max_turns, burnout_turns,
              burnout_caffeine_after, caffeine_warn_at, caffeine_low_at
[item.<name>] power, defense, caffeine_restore, thorns, etc.
[mob.<name>]  hp, atk, dmg_var, miss_pct, xp, min_floor, max_floor,
              hp_per_floor, atk_per_floor, flags, crash_at, mutate_at,
              meeting_turns, regen
```

`depth_scale_pct` scales how much mob HP / atk grows per floor: `0` is flat
(used by `conduktorised`), `100` is the baseline curve. `n_mobs_base` is
added to the floor number to set the per-floor mob cap, so `-5` means F1-F5
are empty and F10 has 5 mobs.

## Debug flags

The game binary accepts several flags for poking at things without playing
a full run:

| flag | effect |
|---|---|
| `--seed <N>` | force a specific RNG seed (printed on death for replay) |
| `--start-floor <N>` | begin on floor N instead of F1 |
| `--debug-adjacent` | spawn one producer next to you at start |
| `--debug-items` | drop terminal / coffee / hoodie at your feet |
| `--debug-stairs` | spawn next to the stairs on every floor |
| `--debug-mob <g>` | spawn one mob of glyph `g` adjacent (p c H ? ! S R Z O T A) |
| `--class <name>` | start as a class even if locked (logs a warning) |
| `--difficulty <m>` | one of the params/*.ini stems |
| `--params <path>` | load an arbitrary INI on top of defaults |

There's no in-game wizard mode or god-mode toggle — `--class principal`
plus `--debug-items` gives you a fully geared start which is close enough.

## The simulator

`./sim` is a headless, AI-driven balance harness. It uses the same combat
code, the same `mob_step`, and the same INI overlays as the real game,
which is why it's a useful balance signal — divergence between sim and
game is treated as a bug in either the AI or the engine.

Key flags:

```
./sim --help
./sim --difficulty conduktorised --games 1000
./sim --difficulty devhell --games 2000 --turn-limit 800
./sim --floor 7 --games 5000         # single-floor block
./sim --analytical                   # add toy analytical scenarios
./sim --debug-log /tmp/trace.log     # stream every event to a file
```

Output: per-floor death distribution, victory rate, found-terminal rate,
average floors cleared, turn-distribution p5..p95. Use it as a smoke test
when changing combat, AI, or any mob def — large win-rate swings on
unrelated modes mean something broke.

### Sim AI

The AI is a heuristic, not a search. Roughly:

1. Quaff a room-clear item when surrounded and below half HP.
2. Quaff a kind-killer item (broker-restart, etc.) when a qualifying
   threat is within 5 tiles.
3. Quaff a coffee / hoodie potion when HP or caffeine is low.
4. Pick up any item under foot (auto-equip weapons and armor).
5. Retreat from H / O / T or from being surrounded; otherwise melee an
   adjacent mob.
6. Target items, then the boss, then the stairs, then any non-skipped
   mob; BFS path-step toward the target.

It tracks an **idle counter** (`AiStats.idle_turns`) — turns since the last
pickup / kill / quaff. At 60 idle turns the AI ignores items and threats
and rushes the stairs. At 150 it also ignores Hot Partition / Tech Debt
avoidance so it can punch through a stuck corridor. Without this the AI
would oscillate forever around unreachable items.

### Sim debug log

`--debug-log <path>` opens a single trace file. Every `log_push` call —
combat, pickups, quaffs, descends, burnouts, lag-spawns, stalls, deaths —
gets written as:

```
<context>\t<cat>\t<text>
context = s=<seed> f=<floor> t=<turn> hp=<n>/<max> caf=<n> lag=<n>
```

Movement is intentionally not logged (it would drown the trace). Filter
by category (`mob`, `dev`, `sys`) or grep for `STALL` / `DEAD` to triage
specific runs:

```
grep "DEAD" trace.log | head
grep "^s=3405691582 f=8" trace.log
```

The same hook is available to the live game — call `log_trace_open()`
from `main.c` if you want a non-sim trace, though normally the per-run
`sessions/<seed>-<time>.jsonl` file is enough.

## Meta state on disk

All persistent state lives under `~/.krouge/`:

| file | format | purpose |
|---|---|---|
| `runs.jsonl` | one JSON per line | every run's outcome (used to count wins, recap last 3 runs at startup) |
| `unlocks.txt` | one mode name per line | first-victory marker per difficulty |
| `runbooks.txt` | one runbook name per line | order matters — first N get auto-equipped, N = wins/3 capped at 4 |

The `runs.jsonl` schema:

```
{"seed":N,"mode":"devhell","outcome":"win","floor":10,"tickets":N,"turns":N,"session":"<id>"}
```

To reset progress, delete `~/.krouge/`. To force-equip a specific runbook
set, edit `runbooks.txt` — the game just reads them in order.

### Runbook flags

There are eight runbook names. Each maps to one flag in `Player.runbooks`:

| name | flag | effect |
|---|---|---|
| idempotence | `RB_IDEMPOTENCE` | 25% chance an incoming hit is "deduplicated" to 0 (combat.c) |
| exactly-once | `RB_EXACTLY_ONCE` | first kill per run grants +5 bonus tickets (combat.c) |
| consumer-rebalance | `RB_CONSUMER_REBALANCE` | consumer crash damage 3 → 1 (mob.c) |
| leader-election | `RB_LEADER_ELECTION` | second auto-revive after armor's (combat.c) |
| schema-evolution | `RB_SCHEMA_EVOLUTION` | product team mutate threshold ×2 (mob.c) |
| vendor-lockin | `RB_VENDOR_LOCKIN` | +2 player atk on every swing (combat.c) — "cursed" themed but currently strict upside |
| observability | `RB_OBSERVABILITY` | +25% tickets on every kill (combat.c) |
| backwards-compat | `RB_BACKWARDS_COMPAT` | -1 incoming damage from p / c / ! (combat.c) |

If you add a new runbook: append it to `RUNBOOK_POOL[]` in `src/meta.c`,
add a `RB_*` flag in `src/meta.h`, wire it into `meta_runbook_name_to_flag`,
and check the flag at the relevant combat / mob site.

## Kafka streaming (optional)

Build-gated on `librdkafka` via `pkg-config`. The Makefile auto-detects;
force with `KAFKA=1 make` or `KAFKA=0 make`. When enabled the build banner
says `kafka streaming: ON`; without it the same flags are accepted but
print a warning and continue without streaming.

`src/kafka.c` holds both the real impl (under `#ifdef KROUGE_KAFKA`) and
the no-op stubs. The hook into the game has two halves:

1. **Event sink** — `log_set_sink(kafka_produce_event)` in `src/log.c`.
   Every `log_push` fans out to: ring buffer, local
   `sessions/<sid>.jsonl`, any open trace file, and the Kafka topic.
2. **Key sink** — `ui_set_input_sink(kafka_produce_key)` in `src/ui.c`.
   Every `ui_getch` return value (main-loop keys + ui_prompt + ui_inventory)
   is produced to the topic with `cat="key"`. Printable ASCII rides as
   the literal byte; ncurses int codes (arrow keys etc.) are encoded as
   `"#NNN"` and decoded back on the consumer.

A one-off `cfg` event (`cat="cfg"`, offset 0) is produced right after
the kafka producer opens, carrying the producer's chosen difficulty,
class, and final `hp_max` / `caffeine_max`. The follow-mode consumer
drains until it sees the cfg for its target seed and uses it to set up
the same starting stats before any rng is consumed.

Wire format — message key is the seed as a decimal string, partition is
unassigned (broker picks):

```
{"seed":N,"offset":0,"cat":"cfg","text":"diff=X class=Y hp_max=N caf_max=N"}
{"seed":N,"offset":0,"cat":"key","text":"j"}
{"seed":N,"offset":N,"cat":"mob","text":"p NACKs you [-1]"}
```

Follow mode is a real replay, not a passive viewer:

- `kafka_consumer_open` uses direct partition assignment
  (`rd_kafka_assign`) with offset `BEGINNING` and
  `enable.auto.commit=false`. No consumer-group state ever lands on
  `__consumer_offsets`, so spectators don't leave debris.
- `ui_set_input_source(follow_input_next)` plugs Kafka into `ui_getch`.
  Each call blocks 100ms then returns the next `cat="key"` message
  (filtered by seed key). Local `Q` from the spectator's keyboard
  breaks out by returning `'Q'` to the game loop — same byte the game
  would have seen from the producer's quit.
- `g_follow_mode` gates all `meta_record_run` / `meta_unlock_*` calls
  so spectating never inflates the spectator's win counter.

To force a topic create or set retention, do it out-of-band with the
broker tools; the game just produces.

### Kafka-detected principal unlock

When the producer opens successfully against a real broker, the game
calls `meta_unlock_first_victory("principal-kafka")`. The class-gate
check in `main.c` allows `--class principal` if either total wins >= 5
**or** `meta_has_unlock("principal-kafka")` is true. Delete the line
from `~/.krouge/unlocks.txt` to revoke.

## Session log (live game)

Every game opens `sessions/<seed>-<wallclock>.jsonl` and appends one line
per logged event:

```
<session-id>\t{"seed":N,"offset":N,"cat":"mob","text":"..."}
```

The tab between key and value is deliberate — it's a kcat-loadable
record stream:

```
kcat -P -t cluster.events -K $'\t' -l sessions/<file>.jsonl
```

That's the only reason the file format is what it is. Treat it as
append-only forever.

## Testing changes

There's no unit test suite. The smoke test is "all five modes still build
and produce sensible win rates":

```
make && make sim
for m in conduktorised rubber-ducked on-call devhell prod-fire; do
  echo -n "$m: "
  ./sim --difficulty $m --games 1000 --turn-limit 800 | grep "victory rate"
done
```

Expected curve (rough): conduktorised ~90%, rubber-ducked ~20%, on-call
~8%, devhell ~2%, prod-fire ~0%. Big jumps on unrelated modes after an
unrelated change == regression somewhere. Bisect on the params/INI and
on the AI's idle-guard thresholds first; those are the load-bearing knobs.

## What's deliberately not here

- No FOV / line-of-sight. The whole map is always visible.
- No identification system for scrolls / potions (every item shows its
  real name at pickup).
- No ranged weapons. Out of scope; bump-to-attack only.
- No mid-run save. Permadeath, one process per run.
- No mod / Lua / data-driven anything beyond the params INI overlay.
