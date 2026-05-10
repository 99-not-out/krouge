#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define LOG_RING 64

static LogEntry g_ring[LOG_RING];
static int      g_head    = -1;
static int      g_offset  = 0;        /* monotonic, last assigned */
static FILE    *g_file    = NULL;
static char     g_sid[80] = "";
static uint64_t g_seed    = 0;        /* recorded so each event carries it */
static FILE    *g_trace   = NULL;
static char     g_trace_ctx[160] = "";
static LogSink  g_sink    = NULL;

void log_clear(void) {
    memset(g_ring, 0, sizeof(g_ring));
    g_head = -1;
    g_offset = 0;
    /* g_sid and g_file deliberately not touched here — session opens
     * once per game and stays open across log_clear() calls if any. */
}

int  log_total_count(void)         { return g_offset; }
const char *log_session_id(void)   { return g_sid; }

void log_open_session(uint64_t seed) {
    /* Session id: <seed>-<wallclock>, both decimal so the seed is
     * recoverable directly from the Kafka key (split on '-'). */
    g_seed = seed;
    snprintf(g_sid, sizeof(g_sid), "%llu-%llu",
             (unsigned long long)seed,
             (unsigned long long)time(NULL));

    mkdir("sessions", 0755);

    char path[256];
    snprintf(path, sizeof(path), "sessions/%s.jsonl", g_sid);
    g_file = fopen(path, "w");
}

void log_close_session(void) {
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
}

static void write_json_string(FILE *f, const char *s) {
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { fputc('\\', f); fputc(c, f); }
        else if (c < 0x20)         { fprintf(f, "\\u%04x", c); }
        else                       { fputc(c, f); }
    }
}

void log_push(const char *cat, const char *fmt, ...) {
    g_offset++;
    g_head = (g_head + 1) % LOG_RING;
    LogEntry *e = &g_ring[g_head];
    e->offset = g_offset;
    e->cat    = cat ? cat : "sys";
    e->used   = true;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->text, sizeof(e->text), fmt, ap);
    va_end(ap);

    if (g_file) {
        fprintf(g_file,
                "%s\t{\"seed\":%llu,\"offset\":%d,\"cat\":\"%s\",\"text\":\"",
                g_sid, (unsigned long long)g_seed, e->offset, e->cat);
        write_json_string(g_file, e->text);
        fprintf(g_file, "\"}\n");
        fflush(g_file);
    }

    if (g_trace) {
        fprintf(g_trace, "%s\t%s\t%s\n", g_trace_ctx, e->cat, e->text);
    }

    if (g_sink) g_sink(e->offset, e->cat, e->text);
}

void log_set_sink(LogSink fn) {
    g_sink = fn;
}

void log_trace_open(const char *path) {
    if (g_trace) fclose(g_trace);
    g_trace = path ? fopen(path, "w") : NULL;
}

void log_trace_close(void) {
    if (g_trace) { fclose(g_trace); g_trace = NULL; }
}

void log_set_trace_context(const char *ctx) {
    if (!ctx) { g_trace_ctx[0] = '\0'; return; }
    size_t n = strlen(ctx);
    if (n >= sizeof(g_trace_ctx)) n = sizeof(g_trace_ctx) - 1;
    memcpy(g_trace_ctx, ctx, n);
    g_trace_ctx[n] = '\0';
}

const LogEntry *log_get(int n_back) {
    if (g_head < 0 || n_back < 0 || n_back >= LOG_RING) return NULL;
    int idx = (g_head - n_back) % LOG_RING;
    if (idx < 0) idx += LOG_RING;
    if (!g_ring[idx].used) return NULL;
    return &g_ring[idx];
}
