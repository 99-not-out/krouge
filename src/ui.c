#include "ui.h"

#include "item.h"
#include "log.h"

#include <ncurses.h>
#include <stdio.h>
#include <string.h>

enum {
    PAIR_WALL = 1,
    PAIR_FLOOR,
    PAIR_CORRIDOR,
    PAIR_DOOR,
    PAIR_STAIRS,
    PAIR_PLAYER,
    PAIR_MOB,
    PAIR_ITEM,
    PAIR_STATUS,
    PAIR_MSG_DEV,
    PAIR_MSG_MOB,
    PAIR_MSG_SYS,
    PAIR_HINT,
};

static bool       g_color    = true;
static UiInputFn  g_input_fn = NULL;   /* NULL = ncurses getch */
static UiKeySink  g_input_sink = NULL; /* fires after every key read */
static char       g_topic_label[64] = "cluster.events";
static uint64_t   g_seed = 0;
static char       g_bootstrap[64] = "";

void ui_set_input_source(UiInputFn fn) { g_input_fn = fn; }
void ui_set_input_sink(UiKeySink fn)   { g_input_sink = fn; }
void ui_set_topic_label(const char *topic) {
    if (!topic || !*topic) return;
    snprintf(g_topic_label, sizeof g_topic_label, "%s", topic);
}
void ui_set_seed(uint64_t seed) { g_seed = seed; }
void ui_set_bootstrap(const char *bootstrap) {
    if (!bootstrap || !*bootstrap) { g_bootstrap[0] = '\0'; return; }
    snprintf(g_bootstrap, sizeof g_bootstrap, "%s", bootstrap);
}

void ui_init(void) {
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);

    g_color = has_colors() && start_color() == OK;
    if (g_color) {
        bool dflt = (use_default_colors() == OK);
        short bg = dflt ? -1 : COLOR_BLACK;
        short fg = dflt ? -1 : COLOR_WHITE;
        init_pair(PAIR_WALL,     fg,           bg);
        init_pair(PAIR_FLOOR,    fg,           bg);
        init_pair(PAIR_CORRIDOR, COLOR_YELLOW, bg);
        init_pair(PAIR_DOOR,     COLOR_YELLOW, bg);
        init_pair(PAIR_STAIRS,   COLOR_YELLOW, bg);
        init_pair(PAIR_PLAYER,   fg,           bg);
        init_pair(PAIR_MOB,      COLOR_GREEN,  bg);
        init_pair(PAIR_ITEM,     COLOR_MAGENTA, bg);
        init_pair(PAIR_STATUS,   COLOR_CYAN,   bg);
        init_pair(PAIR_MSG_DEV,  fg,           bg);
        init_pair(PAIR_MSG_MOB,  COLOR_GREEN,  bg);
        init_pair(PAIR_MSG_SYS,  COLOR_CYAN,   bg);
        init_pair(PAIR_HINT,     fg,           bg);
    }
}

void ui_shutdown(void) { endwin(); }

int ui_getch(void) {
    int ch = g_input_fn ? g_input_fn() : getch();
    if (g_input_sink) g_input_sink(ch);
    return ch;
}

/* ------------------------------------------------------------------ */
/*  Tile glyphs (pure ASCII)                                           */
/* ------------------------------------------------------------------ */

static char wall_glyph(const Level *lvl, int x, int y) {
    bool fa = y > 0         && lvl->tiles[y - 1][x] == T_FLOOR;
    bool fb = y < MAP_H - 1 && lvl->tiles[y + 1][x] == T_FLOOR;
    bool fl = x > 0         && lvl->tiles[y][x - 1] == T_FLOOR;
    bool fr = x < MAP_W - 1 && lvl->tiles[y][x + 1] == T_FLOOR;
    bool fne = y > 0         && x < MAP_W - 1 && lvl->tiles[y - 1][x + 1] == T_FLOOR;
    bool fnw = y > 0         && x > 0         && lvl->tiles[y - 1][x - 1] == T_FLOOR;
    bool fse = y < MAP_H - 1 && x < MAP_W - 1 && lvl->tiles[y + 1][x + 1] == T_FLOOR;
    bool fsw = y < MAP_H - 1 && x > 0         && lvl->tiles[y + 1][x - 1] == T_FLOOR;
    bool ca = y > 0         && lvl->tiles[y - 1][x] == T_CORRIDOR;
    bool cb = y < MAP_H - 1 && lvl->tiles[y + 1][x] == T_CORRIDOR;
    bool cl = x > 0         && lvl->tiles[y][x - 1] == T_CORRIDOR;
    bool cr = x < MAP_W - 1 && lvl->tiles[y][x + 1] == T_CORRIDOR;

    if (fa || fb || fl || fr) {
        bool h = fa || fb;
        bool v = fl || fr;
        if (h && !v) return '-';
        if (v && !h) return '|';
        return '+';
    }
    if (fse || fsw || fne || fnw) return '+';
    if (cl || cr) return '|';
    if (ca || cb) return '-';
    return '-';
}

static void tile_glyph_attr(const Level *lvl, int x, int y, char *ch,
                            attr_t *attr, short *pair) {
    Tile t = lvl->tiles[y][x];
    *attr = A_NORMAL;
    *pair = 0;
    switch (t) {
        case T_VOID:        *ch = ' '; break;
        case T_FLOOR:       *ch = '.'; *attr = A_DIM;  *pair = PAIR_FLOOR;    break;
        case T_CORRIDOR:    *ch = '#'; *attr = A_DIM;  *pair = PAIR_CORRIDOR; break;
        case T_DOOR:        *ch = '+'; *attr = A_BOLD; *pair = PAIR_DOOR;     break;
        case T_STAIRS_DOWN: *ch = '>'; *attr = A_BOLD; *pair = PAIR_STAIRS;   break;
        case T_WALL:        *ch = wall_glyph(lvl, x, y);                     *pair = PAIR_WALL; break;
        default:            *ch = '?'; break;
    }
}

static void put_char(int y, int x, char c, attr_t attr, short pair) {
    short use_pair = g_color ? pair : 0;
    attr_t old_attr;  short old_pair;
    attr_get(&old_attr, &old_pair, NULL);
    attr_set(attr, use_pair, NULL);
    mvaddch(y, x, (chtype)(unsigned char)c);
    attr_set(old_attr, old_pair, NULL);
}

static void draw_line(int y, int x, const char *s, attr_t attr, short pair) {
    short use_pair = g_color ? pair : 0;
    attr_t old_attr;  short old_pair;
    attr_get(&old_attr, &old_pair, NULL);
    attr_set(attr, use_pair, NULL);
    int max = COLS - x;
    if (max < 0) max = 0;
    mvaddnstr(y, x, s, max);
    /* clear to end of line */
    int written = (int)strnlen(s, (size_t)max);
    for (int i = x + written; i < COLS; i++) mvaddch(y, i, ' ');
    attr_set(old_attr, old_pair, NULL);
}

/* ------------------------------------------------------------------ */
/*  Event log rendering                                                */
/* ------------------------------------------------------------------ */

/* Log entries are tagged with semantic categories ("dev"/"mob"/"sys") at
 * the call site, but the rendered topic uses Kafka-y partition names. */
static const char *partition_name(const char *cat) {
    if (!cat)                  return "infra";
    if (!strcmp(cat, "dev"))   return "ops";
    if (!strcmp(cat, "mob"))   return "alerts";
    return "infra";
}

static short pair_for_cat(const char *cat) {
    if (!cat) return PAIR_MSG_SYS;
    if (!strcmp(cat, "dev")) return PAIR_MSG_DEV;
    if (!strcmp(cat, "mob")) return PAIR_MSG_MOB;
    return PAIR_MSG_SYS;
}

static void render_log(int top_row, int n_lines) {
    for (int i = 0; i < n_lines; i++) {
        const LogEntry *e = log_get(i);
        int y = top_row + i;
        if (!e) {
            move(y, 0);
            clrtoeol();
            continue;
        }
        char line[160];
        snprintf(line, sizeof(line), "[offset %5d]  %-6s : %s",
                 e->offset, partition_name(e->cat), e->text);
        attr_t attr = (i == 0) ? A_BOLD : A_DIM;
        draw_line(y, 0, line, attr, pair_for_cat(e->cat));
    }
}

/* ------------------------------------------------------------------ */
/*  HUD + map                                                          */
/* ------------------------------------------------------------------ */

void ui_render(const Level *lvl, const Player *p, const Mob *mobs, int n_mobs) {
    erase();

    /* Row 0 — HUD stats + loadout. */
    const char *status_tag =
        p->status == SS_IN_MEETING ? " [MTG]"  :
        p->status == SS_BURNED_OUT ? " [OUT]"  : "";
    const char *wpn_name = (p->weapon >= 0 && p->inv[p->weapon] != IT_NONE)
                          ? ITEM_DEFS[p->inv[p->weapon]].name : "fists";
    const char *arm_name = (p->armor  >= 0 && p->inv[p->armor]  != IT_NONE)
                          ? ITEM_DEFS[p->inv[p->armor]].name  : "—";
    char hud[160];
    snprintf(hud, sizeof(hud),
             "F%d  HP:%d/%d  Caf:%d  Lag:%d  Tic:%d  Wpn:%s  Arm:%s%s",
             p->floor, p->hp, p->hp_max, p->caffeine, p->lag,
             p->tickets, wpn_name, arm_name, status_tag);
    draw_line(0, 0, hud, A_BOLD, PAIR_STATUS);

    /* Row 1 — controls + session seed. */
    char hint[200];
    snprintf(hint, sizeof hint,
             "hjkl move  , pick  i inv  w wield  q quaff  a answer  > down  ? help  Q quit    seed:%llu",
             (unsigned long long)g_seed);
    draw_line(1, 0, hint, A_DIM, PAIR_HINT);

    /* Map. */
    for (int y = 0; y < MAP_H; y++) {
        for (int x = 0; x < MAP_W; x++) {
            char ch; attr_t at; short pr;
            tile_glyph_attr(lvl, x, y, &ch, &at, &pr);
            put_char(y + UI_MAP_ROW_OFFSET, x, ch, at, pr);
        }
    }

    /* Items. */
    for (int i = 0; i < lvl->n_items; i++) {
        const GroundItem *gi = &lvl->items[i];
        if (gi->taken) continue;
        char gly = ITEM_DEFS[gi->id].glyph;
        put_char(gi->y + UI_MAP_ROW_OFFSET, gi->x, gly, A_BOLD, PAIR_ITEM);
    }

    /* Mobs. */
    for (int i = 0; i < n_mobs; i++) {
        if (!mobs[i].alive) continue;
        put_char(mobs[i].y + UI_MAP_ROW_OFFSET, mobs[i].x,
                 mobs[i].glyph, A_NORMAL, PAIR_MOB);
    }

    /* Player. */
    put_char(p->y + UI_MAP_ROW_OFFSET, p->x, '@', A_BOLD, PAIR_PLAYER);

    /* Kafka-flavoured event log. Topic label tracks --topic when streaming. */
    int log_label_row = MAP_H + UI_MAP_ROW_OFFSET;
    char hdr[160];
    snprintf(hdr, sizeof hdr,
             "--- $ kafka-console-consumer --topic %s --tail 5 ---",
             g_topic_label);
    draw_line(log_label_row, 0, hdr, A_DIM, PAIR_HINT);
    render_log(log_label_row + 1, 5);

    move(p->y + UI_MAP_ROW_OFFSET, p->x);
    refresh();
}

/* ------------------------------------------------------------------ */
/*  Pop-ups                                                            */
/* ------------------------------------------------------------------ */

/* Compact one-screen help. No scrolling — every line is hand-trimmed to
 * fit within 24 rows and roughly 80 cols. Mirrors enough of `./krouge
 * --help` for in-game reference plus the live spectate command when
 * streaming to Kafka. */
void ui_show_help(void) {
    erase();
    int r = 0;
    char line[200];

    snprintf(line, sizeof line,
             "=== krouge ===   seed:%llu   topic:%s",
             (unsigned long long)g_seed, g_topic_label);
    mvaddstr(r++, 2, line);
    r++;
    mvaddstr(r++, 2, "CONTROLS");
    mvaddstr(r++, 2, "  hjkl yubn / arrows  move (8-dir)    .  wait     ,  pickup");
    mvaddstr(r++, 2, "  i inventory   w<a-z> wield   q<a-z> quaff   a  answer ? (3 tickets)");
    mvaddstr(r++, 2, "  >  descend on stairs    ?  this help    Q  quit");
    r++;
    mvaddstr(r++, 2, "MOBS");
    mvaddstr(r++, 2, "  p producer   c consumer (crashes at lag)   H hot partition (burns adj)");
    mvaddstr(r++, 2, "  ? product team (mutates to !)   ! incident   S stakeholder (chats)");
    mvaddstr(r++, 2, "  R rebalance storm (AoE)   T tech debt (regen, blocks)   A auditor (mtg)");
    mvaddstr(r++, 2, "  O OOMkiller (instakill adj)   Z zk ghost (phasing)   * THE ORIGINAL CLUSTER");
    r++;
    mvaddstr(r++, 2, "ITEMS  )  weapon   [ armor   !  potion   %  scroll   ~ wand   /  charged wand");
    r++;
    mvaddstr(r++, 2, "STATUS  caf drains 1/turn; 0 = burnout 5 turns.   lag spawns + miss past 100.");
    mvaddstr(r++, 2, "        tickets are score; spend 3 to 'a' answer a product team.");

    if (g_bootstrap[0]) {
        r++;
        snprintf(line, sizeof line,
                 "STREAMING to %s  topic=%s.  spectate this run from another terminal:",
                 g_bootstrap, g_topic_label);
        mvaddstr(r++, 2, line);
        snprintf(line, sizeof line,
                 "  ./krouge --bootstrap-server %s --topic %s --follow %llu",
                 g_bootstrap, g_topic_label, (unsigned long long)g_seed);
        mvaddstr(r++, 2, line);
    }

    r++;
    mvaddstr(r++, 2, "(any key to return)");
    refresh();
    (void)ui_getch();
}

int ui_prompt(const char *question) {
    move(0, 0);
    clrtoeol();
    short pair = g_color ? PAIR_STATUS : 0;
    attr_t old_attr;  short old_pair;
    attr_get(&old_attr, &old_pair, NULL);
    attr_set(A_BOLD, pair, NULL);
    mvaddnstr(0, 0, question, COLS);
    attr_set(old_attr, old_pair, NULL);
    refresh();
    return ui_getch();
}

void ui_inventory(const Player *p) {
    erase();
    short pair = g_color ? PAIR_STATUS : 0;
    attr_t old_attr;  short old_pair;
    attr_get(&old_attr, &old_pair, NULL);
    attr_set(A_BOLD, pair, NULL);
    mvaddstr(0, 0, "Inventory  (any key to dismiss)");
    attr_set(old_attr, old_pair, NULL);

    int row = 2;
    for (int i = 0; i < INV_SLOTS; i++) {
        if (p->inv[i] == IT_NONE) continue;
        const ItemDef *d = &ITEM_DEFS[p->inv[i]];
        const char *suffix =
            (p->weapon == i) ? " (wielded)" :
            (p->armor  == i) ? " (worn)"    : "";
        char line[80];
        snprintf(line, sizeof(line), "%c) %c  %s%s",
                 (char)('a' + i), d->glyph, d->name, suffix);
        mvaddstr(row++, 2, line);
    }
    if (row == 2) mvaddstr(2, 2, "(empty)");

    refresh();
    (void)ui_getch();
}
