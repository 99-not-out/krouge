#ifndef KROUGE_UI_H
#define KROUGE_UI_H

#include "types.h"

/* Screen layout (rows, 0-indexed):
 *   0                            : HUD stats
 *   1                            : HUD hints / controls
 *   UI_MAP_ROW_OFFSET..+MAP_H-1  : map
 *   MAP_H + UI_MAP_ROW_OFFSET    : separator (blank)
 *   +1, +2, +3                   : event log (3 rows, newest first)
 */
#define UI_MAP_ROW_OFFSET 2

void ui_init(void);
void ui_shutdown(void);
void ui_render(const Level *lvl, const Player *p, const Mob *mobs, int n_mobs);
int  ui_getch(void);

void ui_inventory(const Player *p);
int  ui_prompt(const char *question);

/* Replace where keys come from (default: ncurses getch). The Kafka follow
 * mode plugs in a function that pulls the next recorded keystroke off the
 * topic, paced at 100ms, so the consumer replays the producer's run by
 * running the same game loop with the same input sequence. */
typedef int (*UiInputFn)(void);
void ui_set_input_source(UiInputFn fn);

/* Subscribe to every keystroke ui_getch returns — used by the producer
 * side to stream key presses to Kafka. Fires AFTER the key is read. */
typedef void (*UiKeySink)(int ch);
void ui_set_input_sink(UiKeySink fn);

/* Replace the topic name shown in the event-log header line. Defaults to
 * the cosmetic "cluster.events"; set to the real --topic when streaming
 * is wired up so the HUD reflects where the events are going. */
void ui_set_topic_label(const char *topic);

/* The HUD shows the current seed (next to the controls hint). The help
 * pop-up surfaces it too — and the kafka spectate command when streaming
 * is active. Setters are no-ops when given NULL / 0 so partial state
 * doesn't break the render. */
void ui_set_seed(uint64_t seed);
void ui_set_bootstrap(const char *bootstrap);

/* Modal help. Renders controls + session info + kafka spectate command
 * (if bootstrap was set). Blocks on ui_getch until any key. */
void ui_show_help(void);

#endif
