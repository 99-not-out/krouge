CC      ?= cc
CFLAGS  ?= -Wall -Wextra -Wpedantic -std=c99 -O2 -Isrc
LDFLAGS ?=
LDLIBS  ?= -lncurses

# Optional librdkafka — gates the --bootstrap-server / --topic / --follow
# flags. Auto-detected via pkg-config; force on/off with KAFKA=1 or KAFKA=0.
ifeq ($(KAFKA),)
  KAFKA := $(shell pkg-config --exists rdkafka 2>/dev/null && echo 1 || echo 0)
endif
ifeq ($(KAFKA),1)
  CFLAGS += -DKROUGE_KAFKA $(shell pkg-config --cflags rdkafka 2>/dev/null)
  LDLIBS += $(shell pkg-config --libs rdkafka 2>/dev/null || echo -lrdkafka)
endif

SRCS = src/main.c src/rng.c src/map.c src/ui.c src/util.c src/mob.c src/combat.c src/item.c src/params.c src/log.c src/meta.c src/kafka.c
OBJS = $(SRCS:.c=.o)
DEPS = $(OBJS:.o=.d)
TARGET = krouge

SIM_SRCS = sim.c src/rng.c src/combat.c src/mob.c src/item.c src/util.c src/map.c src/params.c src/log.c
SIM_OBJS = $(SIM_SRCS:.c=.o)

all: $(TARGET) kafka-banner

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(LDLIBS)

sim: $(SIM_OBJS)
	$(CC) $(CFLAGS) -o $@ $(SIM_OBJS)

src/%.o: src/%.c
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

-include $(DEPS)

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(SIM_OBJS) sim

run: $(TARGET)
	./$(TARGET)

.PHONY: all clean run kafka-banner

kafka-banner:
ifeq ($(KAFKA),1)
	@echo "[krouge] kafka streaming: ON (librdkafka detected)"
else
	@echo "[krouge] kafka streaming: OFF (--bootstrap-server / --follow disabled)"
	@echo "         to enable, install librdkafka + pkg-config and rebuild:"
	@echo "             macOS:   brew install librdkafka pkg-config"
	@echo "             debian:  sudo apt-get install librdkafka-dev pkg-config"
endif
