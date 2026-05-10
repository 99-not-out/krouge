#ifndef KROUGE_LOG_H
#define KROUGE_LOG_H

#include <stdbool.h>
#include <stdint.h>

#define LOG_TEXT_LEN 96

typedef struct {
    int         offset;
    const char *cat;            /* "dev" / "mob" / "sys" — static literal */
    char        text[LOG_TEXT_LEN];
    bool        used;
} LogEntry;

void log_clear(void);
int  log_total_count(void);

void log_push(const char *cat, const char *fmt, ...);
const LogEntry *log_get(int n_back);     /* 0 = newest */

/* Game-only: streams every event to ./sessions/<sid>.jsonl as
 *   <sid>\t{"offset":N,"cat":"X","text":"..."}\n
 * which is a kcat-loadable record stream:
 *   kcat -P -t cluster.events -K $'\t' -l sessions/<sid>.jsonl
 */
void        log_open_session(uint64_t seed);
void        log_close_session(void);
const char *log_session_id(void);

/* Sim-only: when set, every log_push is also written as
 *   <context>\t<cat>\t<text>\n
 * to the given file. The context is whatever the caller most recently
 * passed to log_set_trace_context (e.g. "seed=42 f=3 t=120 hp=58/75 caf=210 lag=18").
 * Pass NULL to disable. */
void log_trace_open(const char *path);
void log_trace_close(void);
void log_set_trace_context(const char *ctx);

/* Generic sink hook. If set, fires on every log_push with the assigned
 * monotonic offset, category, and rendered text. Used by the Kafka
 * producer; safe to leave unset (no-op). */
typedef void (*LogSink)(int offset, const char *cat, const char *text);
void log_set_sink(LogSink fn);

#endif
