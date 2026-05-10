#include "kafka.h"

#include <stdio.h>
#include <string.h>

#ifdef KROUGE_KAFKA

#include <librdkafka/rdkafka.h>
#include <stdlib.h>

static rd_kafka_t       *g_producer = NULL;
static rd_kafka_topic_t *g_topic    = NULL;
static char              g_seed_key[32] = "";
static int               g_produced   = 0;
static int               g_delivered  = 0;
static int               g_failed     = 0;
static char              g_last_err[256] = "";

static rd_kafka_t *g_consumer = NULL;
static char        g_target_seed_key[32] = "";

/* librdkafka calls this on the background thread when each message
 * succeeds or fails. We just count and stash the most recent error so
 * kafka_producer_close can summarise to stderr — printing during the
 * game would tear up the ncurses canvas. */
static void dr_msg_cb(rd_kafka_t *rk, const rd_kafka_message_t *msg,
                      void *opaque) {
    (void)rk; (void)opaque;
    if (msg->err) {
        g_failed++;
        snprintf(g_last_err, sizeof g_last_err, "%s",
                 rd_kafka_err2str(msg->err));
    } else {
        g_delivered++;
    }
}

bool kafka_is_available(void) { return true; }

/* Locate a needle inside a length-bounded haystack. memmem isn't strictly
 * portable, and the payloads are short so the linear scan is fine. */
static const char *find_substr(const char *hay, size_t hay_len,
                               const char *needle) {
    size_t n_len = strlen(needle);
    if (n_len == 0 || hay_len < n_len) return NULL;
    for (size_t i = 0; i + n_len <= hay_len; i++) {
        if (memcmp(hay + i, needle, n_len) == 0) return hay + i;
    }
    return NULL;
}

bool kafka_producer_open(const char *bootstrap, const char *topic, uint64_t seed) {
    char errstr[512];
    rd_kafka_conf_t *conf = rd_kafka_conf_new();
    if (rd_kafka_conf_set(conf, "bootstrap.servers", bootstrap,
                          errstr, sizeof errstr) != RD_KAFKA_CONF_OK) {
        fprintf(stderr, "kafka: %s\n", errstr);
        rd_kafka_conf_destroy(conf);
        return false;
    }
    rd_kafka_conf_set(conf, "client.id", "krouge", NULL, 0);
    rd_kafka_conf_set(conf, "acks", "1", NULL, 0);
    /* Surface delivery failures — without this, dropped messages are
     * silent and the user just sees a topic with no events. */
    rd_kafka_conf_set_dr_msg_cb(conf, dr_msg_cb);

    g_producer = rd_kafka_new(RD_KAFKA_PRODUCER, conf, errstr, sizeof errstr);
    if (!g_producer) {
        fprintf(stderr, "kafka: %s\n", errstr);
        return false;
    }
    g_topic = rd_kafka_topic_new(g_producer, topic, NULL);
    if (!g_topic) {
        rd_kafka_destroy(g_producer);
        g_producer = NULL;
        return false;
    }
    snprintf(g_seed_key, sizeof g_seed_key, "%llu",
             (unsigned long long)seed);
    return true;
}

/* Shared producer for any {"seed":..,"offset":..,"cat":..,"text":..} event. */
static void produce_json(int offset, const char *cat, const char *text) {
    if (!g_producer || !g_topic) return;
    char payload[512];
    int n = snprintf(payload, sizeof payload,
                     "{\"seed\":%s,\"offset\":%d,\"cat\":\"%s\",\"text\":\"",
                     g_seed_key, offset, cat ? cat : "sys");
    if (n < 0 || n >= (int)sizeof payload - 4) return;

    /* Append text with minimal JSON escaping; drop control chars. */
    size_t cap = sizeof payload - 3;   /* leave room for "}\0 */
    for (const char *q = text; *q && (size_t)n < cap; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == '"' || c == '\\') {
            if ((size_t)n + 2 >= cap) break;
            payload[n++] = '\\';
            payload[n++] = (char)c;
        } else if (c >= 0x20) {
            payload[n++] = (char)c;
        }
    }
    payload[n++] = '"';
    payload[n++] = '}';
    payload[n]   = '\0';

    int rc = rd_kafka_produce(g_topic, RD_KAFKA_PARTITION_UA,
                              RD_KAFKA_MSG_F_COPY,
                              payload, (size_t)n,
                              g_seed_key, strlen(g_seed_key),
                              NULL);
    if (rc == -1) {
        g_failed++;
        snprintf(g_last_err, sizeof g_last_err, "produce queue: %s",
                 rd_kafka_err2str(rd_kafka_last_error()));
    } else {
        g_produced++;
    }
    rd_kafka_poll(g_producer, 0);
}

void kafka_produce_event(int offset, const char *cat, const char *text) {
    produce_json(offset, cat, text);
}

void kafka_produce_cfg(const char *difficulty, const char *class_name,
                       int hp_max, int caf_max) {
    char text[200];
    snprintf(text, sizeof text,
             "diff=%s class=%s hp_max=%d caf_max=%d",
             difficulty ? difficulty : "devhell",
             class_name ? class_name : "junior",
             hp_max, caf_max);
    /* offset 0 = "before the game proper" — consumer reads this before
     * any rng or log-pushed events. */
    produce_json(0, "cfg", text);
}

void kafka_produce_key(int ch) {
    /* Special: arrow keys etc. are ncurses int codes > 0xff. We only
     * record printable / known control chars; the consumer feeds the
     * char back into ui_getch and the game treats it like a real key. */
    if (ch < 0 || ch > 0x10000) return;
    char text[2];
    if (ch >= 0x20 && ch <= 0x7E) {
        text[0] = (char)ch;
        text[1] = '\0';
    } else {
        /* numeric form so ncurses KEY_UP etc. survive round-trip */
        char num[8];
        snprintf(num, sizeof num, "#%d", ch);
        produce_json(0, "key", num);
        return;
    }
    produce_json(0, "key", text);
}

void kafka_producer_close(void) {
    if (!g_producer) return;
    /* 5s upper bound; long enough that a slow first-produce metadata
     * fetch on a fresh topic still drains before we bail. */
    rd_kafka_resp_err_t fr = rd_kafka_flush(g_producer, 5000);
    int outstanding = rd_kafka_outq_len(g_producer);
    if (g_topic) { rd_kafka_topic_destroy(g_topic); g_topic = NULL; }
    rd_kafka_destroy(g_producer);
    g_producer = NULL;

    /* stderr after destroy so this lands AFTER endwin() restores the
     * terminal. The summary tells you exactly what happened. */
    fprintf(stderr,
            "[kafka] enqueued %d, delivered %d, failed %d, outstanding %d%s%s\n",
            g_produced, g_delivered, g_failed, outstanding,
            g_last_err[0] ? ", last error: " : "",
            g_last_err);
    if (fr != RD_KAFKA_RESP_ERR_NO_ERROR) {
        fprintf(stderr, "[kafka] flush did not complete: %s\n",
                rd_kafka_err2str(fr));
    }
}

bool kafka_consumer_open(const char *bootstrap, const char *topic,
                         uint64_t target_seed) {
    char errstr[512];
    rd_kafka_conf_t *conf = rd_kafka_conf_new();

    /* No consumer group — we assign() partitions directly and seek to
     * beginning so we always catch up from the start, and the broker
     * never sees a __consumer_offsets entry to garbage-collect later.
     * group.id is still required by librdkafka for client init, but
     * with enable.auto.commit=false it stays purely local. */
    if (rd_kafka_conf_set(conf, "bootstrap.servers", bootstrap,
                          errstr, sizeof errstr) != RD_KAFKA_CONF_OK
        || rd_kafka_conf_set(conf, "group.id", "krouge-spectator-local",
                             errstr, sizeof errstr) != RD_KAFKA_CONF_OK
        || rd_kafka_conf_set(conf, "enable.auto.commit", "false",
                             errstr, sizeof errstr) != RD_KAFKA_CONF_OK) {
        fprintf(stderr, "kafka: %s\n", errstr);
        rd_kafka_conf_destroy(conf);
        return false;
    }

    g_consumer = rd_kafka_new(RD_KAFKA_CONSUMER, conf, errstr, sizeof errstr);
    if (!g_consumer) {
        fprintf(stderr, "kafka: %s\n", errstr);
        return false;
    }
    rd_kafka_poll_set_consumer(g_consumer);

    /* Discover how many partitions this topic has so we can assign them
     * all. */
    rd_kafka_topic_t *rkt = rd_kafka_topic_new(g_consumer, topic, NULL);
    const struct rd_kafka_metadata *md = NULL;
    rd_kafka_resp_err_t err = rd_kafka_metadata(g_consumer, 0, rkt, &md, 5000);
    rd_kafka_topic_destroy(rkt);
    if (err != RD_KAFKA_RESP_ERR_NO_ERROR) {
        fprintf(stderr, "kafka: metadata: %s\n", rd_kafka_err2str(err));
        rd_kafka_destroy(g_consumer);
        g_consumer = NULL;
        return false;
    }
    int n_part = 0;
    for (int i = 0; i < md->topic_cnt; i++) {
        if (strcmp(md->topics[i].topic, topic) == 0) {
            n_part = md->topics[i].partition_cnt;
            break;
        }
    }
    rd_kafka_metadata_destroy(md);
    if (n_part <= 0) {
        fprintf(stderr,
                "kafka: topic '%s' has 0 partitions — does it exist?\n",
                topic);
        rd_kafka_destroy(g_consumer);
        g_consumer = NULL;
        return false;
    }

    rd_kafka_topic_partition_list_t *tpl =
        rd_kafka_topic_partition_list_new(n_part);
    for (int i = 0; i < n_part; i++) {
        rd_kafka_topic_partition_t *tp =
            rd_kafka_topic_partition_list_add(tpl, topic, i);
        tp->offset = RD_KAFKA_OFFSET_BEGINNING;
    }
    err = rd_kafka_assign(g_consumer, tpl);
    rd_kafka_topic_partition_list_destroy(tpl);
    if (err != RD_KAFKA_RESP_ERR_NO_ERROR) {
        fprintf(stderr, "kafka: assign: %s\n", rd_kafka_err2str(err));
        rd_kafka_destroy(g_consumer);
        g_consumer = NULL;
        return false;
    }

    snprintf(g_target_seed_key, sizeof g_target_seed_key, "%llu",
             (unsigned long long)target_seed);
    return true;
}

static void copy_field(const char *payload, size_t len,
                       const char *needle,
                       char *out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    const char *p = find_substr(payload, len, needle);
    if (!p) return;
    p += strlen(needle);
    const char *end = payload + len;
    const char *e = p;
    while (e < end && *e != '"') e++;
    size_t n = (size_t)(e - p);
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

bool kafka_consumer_poll(int timeout_ms, int *offset_out,
                         char *cat_out, size_t cat_cap,
                         char *text_out, size_t text_cap) {
    if (!g_consumer) return false;
    rd_kafka_message_t *msg = rd_kafka_consumer_poll(g_consumer, timeout_ms);
    if (!msg) return false;
    bool got = false;
    if (!msg->err && msg->key && msg->key_len > 0) {
        size_t tlen = strlen(g_target_seed_key);
        if (msg->key_len == tlen
            && memcmp(msg->key, g_target_seed_key, tlen) == 0) {
            const char *payload = (const char *)msg->payload;
            size_t len = msg->len;
            const char *p = find_substr(payload, len, "\"offset\":");
            *offset_out = p ? atoi(p + strlen("\"offset\":")) : 0;
            copy_field(payload, len, "\"cat\":\"",  cat_out,  cat_cap);
            copy_field(payload, len, "\"text\":\"", text_out, text_cap);
            got = true;
        }
    }
    rd_kafka_message_destroy(msg);
    return got;
}

void kafka_consumer_close(void) {
    if (g_consumer) {
        rd_kafka_consumer_close(g_consumer);
        rd_kafka_destroy(g_consumer);
        g_consumer = NULL;
    }
}

#else  /* !KROUGE_KAFKA — no librdkafka at build time, stubs only. */

bool kafka_is_available(void) { return false; }

bool kafka_producer_open(const char *bootstrap, const char *topic, uint64_t seed) {
    (void)bootstrap; (void)topic; (void)seed;
    return false;
}
void kafka_produce_event(int offset, const char *cat, const char *text) {
    (void)offset; (void)cat; (void)text;
}
void kafka_produce_cfg(const char *difficulty, const char *class_name,
                       int hp_max, int caf_max) {
    (void)difficulty; (void)class_name; (void)hp_max; (void)caf_max;
}
void kafka_produce_key(int ch) { (void)ch; }
void kafka_producer_close(void) {}

bool kafka_consumer_open(const char *bootstrap, const char *topic, uint64_t target_seed) {
    (void)bootstrap; (void)topic; (void)target_seed;
    return false;
}
bool kafka_consumer_poll(int timeout_ms, int *offset_out,
                         char *cat_out, size_t cat_cap,
                         char *text_out, size_t text_cap) {
    (void)timeout_ms; (void)offset_out;
    (void)cat_out; (void)cat_cap; (void)text_out; (void)text_cap;
    return false;
}
void kafka_consumer_close(void) {}

#endif
