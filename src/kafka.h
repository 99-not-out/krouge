#ifndef KROUGE_KAFKA_H
#define KROUGE_KAFKA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All functions are safe to call even when the binary was built without
 * librdkafka — they return false / do nothing and the caller continues
 * without streaming. Check kafka_is_available() to print a hint. */
bool kafka_is_available(void);

/* Open a producer publishing to `topic` on `bootstrap`. `seed` becomes
 * the message key so consumers can filter to a single run. Returns true
 * on success; on failure the caller should warn and proceed. */
bool kafka_producer_open(const char *bootstrap, const char *topic, uint64_t seed);

/* Build a {"seed":N,"offset":N,"cat":"X","text":"Y"} JSON payload and
 * enqueue it. Non-blocking — librdkafka's background thread sends it.
 * Wire as a log sink via log_set_sink. */
void kafka_produce_event(int offset, const char *cat, const char *text);

/* One-off "config" event the producer sends at game start so the consumer
 * follow mode can reproduce the player's starting stats before any rng
 * is consumed. */
void kafka_produce_cfg(const char *difficulty, const char *class_name,
                       int hp_max, int caf_max);

/* Stream a single keystroke. cat="key", text is the raw character so the
 * consumer can feed it back through the input override. */
void kafka_produce_key(int ch);

void kafka_producer_close(void);

/* Subscribe a consumer to `topic` on `bootstrap`, filtering messages by
 * key = target_seed. Uses a unique group.id so we always see history
 * from the earliest available offset. */
bool kafka_consumer_open(const char *bootstrap, const char *topic, uint64_t target_seed);

/* Block up to timeout_ms for one matching message. Returns true if a
 * message was read; fills offset_out, cat_out, text_out (NUL-terminated,
 * truncated to capacity). */
bool kafka_consumer_poll(int timeout_ms, int *offset_out,
                         char *cat_out, size_t cat_cap,
                         char *text_out, size_t text_cap);

void kafka_consumer_close(void);

#endif
