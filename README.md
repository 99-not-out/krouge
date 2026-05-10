# krouge

A Rogue-style ASCII roguelike where you play the on-call owner of an Apache
Kafka platform. Descend ten floors of increasingly cursed clusters and
decommission "The Original Cluster" before you burn out.

```
###########                          .--------.
#.........#####                      | krouge |
#....@....#...#                      '--------'
#.........#.p.#       you are @. you are tired.
#....>....#...#       you have coffee. you have a terminal.
###########...#       you have a lot of meetings to dodge.
            ###
```

## Build

```
make            # builds ./krouge
make clean
```

Requires a C99 compiler and ncurses. Optional: **librdkafka** enables live
streaming to a Kafka topic (`--bootstrap-server` / `--follow`); the build
auto-detects it via `pkg-config`. To enable:

```
brew install librdkafka pkg-config      # macOS
sudo apt-get install librdkafka-dev pkg-config   # Debian / Ubuntu
```

The build banner tells you which mode you got.

## Run

```
./krouge                              # default mode: devhell
./krouge --difficulty conduktorised   # easy mode (full-tooled)
./krouge --seed 42                    # reproducible run
./krouge --help                       # full reference, bestiary, items
```

The five difficulty modes, from chill to ruinous:

| mode | flavor | rough win rate |
|---|---|---|
| `conduktorised` | full-tooled: the proper Kafka experience | ~90% |
| `rubber-ducked` | cozy local dev loop | ~20% |
| `on-call` | paged but managing | ~8% |
| `devhell` | standard suffering, the default | ~2% |
| `prod-fire` | everything is on fire | ~0% |

## Controls

| key | action |
|---|---|
| `hjkl yubn` or arrows | move (8-direction, vi keys) |
| `.` | wait one turn |
| `,` | pick up the item under your feet |
| `i` | inventory (free action) |
| `w` then `a-z` | wield from inventory |
| `q` then `a-z` | quaff / read from inventory |
| `a` | answer an adjacent product team (`?`) — costs 3 tickets |
| `>` | descend (only on stairs) |
| `Q` | quit |

Combat is bump-to-attack: walk into a mob to hit it.

## How to play

You're `@`. Stairs down are `>`. Items use the glyphs `)` weapon, `[` armor,
`!` potion (coffee, energy drink, broker-restart, energy bar...), `%` scroll
(migration, decline meeting, compliance), `~` wand (runbook, throttling,
kill -9), `/` charged wand (schema registry, tier storage). Mobs are letters
(see `--help` for the full bestiary). Lowercase letters are workload (`p`
producer, `c` consumer); uppercase are systems / people (`H` hot partition,
`A` auditor, `O` OOM killer); symbols are events (`!` incident, `?` product
team).

### Caffeine

Your hunger clock. Drains 1 per turn. At 0 you **burn out** and lose ~5
turns of action — mobs keep moving while you're frozen. Coffee, energy
drink, and the various decaf knockoffs refill it. Don't let it hit zero
near anything dangerous.

### Meetings

In `devhell` / `on-call` / `prod-fire` you get pulled into random meetings.
You lose turns; mobs do not. The `A` (auditor) is the boss of meetings —
its attacks lock you in one. There's a per-auditor cooldown so it can't
chain-lock you, but two auditors in a corridor will still ruin your day.
**Decline Meeting** is a potion that breaks an active one.

### Lag

A per-floor counter that ticks each turn. Past floor 1, every ~40 turns
of lag spawns an extra mob somewhere on the level — and the spawn escalates
the laggier you've been (`p` → `c` → `!` → `R` → `O`). At very high lag
your own swings start to miss. Move with purpose.

### Floors

Ten floors. Floors 1-3 are tutorial-light. Around floor 5 you start seeing
hot partitions and the rebalance storm. Floor 10 is the boss arena: **The
Original Cluster** (`*`) is immobile, surrounded by minions, and spawns
fresh consumers every 5 turns. Kill it to win.

### Tickets

You earn **tickets** for every mob you close (the XP equivalent — score
visible in the HUD). Low-lag descents grant a bonus. They have one
in-game use: spend 3 tickets per **answer** (`a` key, adjacent to a `?`)
to decommission a product team before it mutates into an incident. The
rest of the time tickets are bragging rights, recorded in your run
history.

### Items

There are ~19 items. A handful worth knowing:

- **terminal** `)` — basic wielded weapon, +damage.
- **coffee / energy drink** `!` — restore caffeine.
- **broker-restart** `!` — the admin's secret weapon. Quaff it adjacent
  to a producer/consumer/immobile and they all die. (They'll come back
  later. It's Kafka.)
- **kill -9** `~` — wipes one adjacent mob, including bosses' minions.
- **runbook** `~` — meta item; see "the meta loop" below.
- **decline meeting** `%` — break an active meeting status.

### Classes

Six starter kits, gated by total wins (any mode counts):

| class | unlock | kit |
|---|---|---|
| junior | default | nothing — bare hands |
| duck | 1 win | rubber-duck defence: runbook binder + 2 coffees |
| scribe | 1 win | cursed offence: pager + hoodie + 2 coffees |
| dx | 1 win | balanced: terminal + hoodie + coffee |
| tenured | 3 wins | comfy senior: terminal + hoodie + coffee + bonus HP |
| principal | 5 wins | strong kit: terminal + ADR stack + throttling + 2 coffees |

Pick with `--class <name>`. Locked classes log a warning and fall back to
junior so debugging isn't blocked.

## The meta loop

Wins persist in `~/.krouge/runs.jsonl`. Each win:

- counts toward your total wins (unlocks classes, grows passive boons),
- earns you one **runbook**, drawn from a pool of eight (`~/.krouge/runbooks.txt`),
- marks "first win in this mode" once per mode (`~/.krouge/unlocks.txt`).

Total wins also grant a passive boon per run: **+1 HP and +5 caffeine_max
per prior win**, baked in at game start.

### Runbooks

You can equip earned runbooks as passive perks. Slots = `total_wins / 3`,
capped at 4 — so first slot at win 3, max loadout at win 12. The first N
runbooks in your file get auto-equipped each run; reorder the file to pick
different ones.

| runbook | effect |
|---|---|
| idempotence | 25% chance any incoming hit is "deduplicated" to 0 |
| exactly-once | first kill per run gives +5 bonus tickets |
| consumer-rebalance | consumer crashes do 1 damage instead of 3 |
| leader-election | one extra auto-revive per run |
| schema-evolution | product teams take 2x longer to mutate into incidents |
| vendor-lockin | cursed: +2 damage to all your hits (no downside in-game yet) |
| observability | +25% tickets on every kill |
| backwards-compat | -1 damage from p / c / ! (data-plane workload) |

You collect them randomly, one per win, until you have all eight.

## Stream to Kafka (optional)

If you built with librdkafka, every log event AND every keystroke is
produced to a Kafka topic live. Yes, this is the joke. The game is a
Kafka roguelike that streams to Kafka.

```
./krouge --bootstrap-server localhost:9092 --topic krouge.events
```

On startup the game prints the spectate command — copy/paste it into a
second terminal to watch the run in real time:

```
./krouge --bootstrap-server localhost:9092 --topic krouge.events --follow <seed>
```

**Follow mode is a real replay**, not a log feed. It opens a consumer,
reads the `cfg` event for that seed to recover the producer's starting
stats, regenerates the map deterministically from the seed, and runs the
exact same game loop — pulling each keystroke off the topic and feeding
it through `ui_getch` at 100ms pacing. The replayed game generates its
own map, mobs, combat rolls; they match because the rng is seeded the
same way and the input sequence is identical.

That means:

- live follow and historical replay are the same code path — the consumer
  doesn't care whether the producer is still playing or finished a week
  ago. Kafka retains the run; you press a button and the game re-plays
  itself.
- you can replay your own glorious deaths from any seed that's still in
  the topic.
- the consumer doesn't write to your local meta files (`~/.krouge/`),
  so replaying never inflates your win counter.

Press `Q` in the replay window any time to leave the spectator.

The consumer uses direct partition assignment with `auto.offset.reset =
beginning` and `enable.auto.commit = false`, so it always catches up from
the start and leaves no consumer-group state on the broker.

Wire format (one record per event):

```
key:   "<seed>"
value: {"seed":N,"offset":N,"cat":"key","text":"j"}    # keystroke
value: {"seed":N,"offset":N,"cat":"mob","text":"..."}  # log event
value: {"seed":N,"offset":0,"cat":"cfg","text":"diff=X class=Y hp_max=N caf_max=N"}
```

The topic is auto-created server-side on first produce if your broker
allows it.

### Bonus: connecting to a real cluster unlocks `principal`

The first time you successfully open the producer against a real Kafka
broker, the game writes `principal-kafka` to `~/.krouge/unlocks.txt`.
From then on `--class principal` is available regardless of your win
count. You built it with `librdkafka` and pointed it at a live cluster —
that's principal-grade work.

## License

MIT.
