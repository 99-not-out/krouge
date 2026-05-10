#include "map.h"
#include "rng.h"

#include <stdlib.h>
#include <string.h>

#define BSP_MIN_LEAF 8     /* min cell size before we stop splitting */
#define ROOM_PAD     1     /* min margin from cell edge to room edge */
#define ROOM_MIN_W   4
#define ROOM_MIN_H   3

typedef struct BSPNode {
    int x, y, w, h;
    struct BSPNode *l, *r;
    Room room;
    bool has_room;
} BSPNode;

bool tile_walkable(Tile t) {
    return t == T_FLOOR || t == T_CORRIDOR || t == T_DOOR || t == T_STAIRS_DOWN;
}

void room_center(const Room *r, int *cx, int *cy) {
    *cx = r->x + r->w / 2;
    *cy = r->y + r->h / 2;
}

static BSPNode *bsp_new(int x, int y, int w, int h) {
    BSPNode *n = (BSPNode *)calloc(1, sizeof(BSPNode));
    n->x = x; n->y = y; n->w = w; n->h = h;
    return n;
}

static void bsp_free(BSPNode *n) {
    if (!n) return;
    bsp_free(n->l);
    bsp_free(n->r);
    free(n);
}

static void bsp_split(BSPNode *n, int depth) {
    if (depth <= 0) return;

    int min2 = BSP_MIN_LEAF * 2;
    bool can_h = n->h >= min2;
    bool can_v = n->w >= min2;
    if (!can_h && !can_v) return;

    bool split_h;
    if (can_h && can_v) {
        if (n->w * 4 > n->h * 5)      split_h = false;
        else if (n->h * 4 > n->w * 5) split_h = true;
        else                          split_h = rng_bool();
    } else {
        split_h = can_h;
    }

    if (split_h) {
        int s = BSP_MIN_LEAF + rng_range(n->h - min2 + 1);
        n->l = bsp_new(n->x, n->y, n->w, s);
        n->r = bsp_new(n->x, n->y + s, n->w, n->h - s);
    } else {
        int s = BSP_MIN_LEAF + rng_range(n->w - min2 + 1);
        n->l = bsp_new(n->x, n->y, s, n->h);
        n->r = bsp_new(n->x + s, n->y, n->w - s, n->h);
    }

    bsp_split(n->l, depth - 1);
    bsp_split(n->r, depth - 1);
}

static void carve_room(Level *lvl, Room r) {
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            lvl->tiles[y][x] = T_FLOOR;
}

static void place_rooms(BSPNode *n, Level *lvl) {
    if (!n) return;
    if (n->l || n->r) {
        place_rooms(n->l, lvl);
        place_rooms(n->r, lvl);
        return;
    }

    int max_w = n->w - 2 * ROOM_PAD;
    int max_h = n->h - 2 * ROOM_PAD;
    if (max_w < ROOM_MIN_W || max_h < ROOM_MIN_H) return;

    int rw = ROOM_MIN_W + rng_range(max_w - ROOM_MIN_W + 1);
    int rh = ROOM_MIN_H + rng_range(max_h - ROOM_MIN_H + 1);
    int rx = n->x + ROOM_PAD + rng_range(n->w - 2 * ROOM_PAD - rw + 1);
    int ry = n->y + ROOM_PAD + rng_range(n->h - 2 * ROOM_PAD - rh + 1);

    Room r = { rx, ry, rw, rh };
    n->room = r;
    n->has_room = true;
    carve_room(lvl, r);

    if (lvl->n_rooms < MAX_ROOMS)
        lvl->rooms[lvl->n_rooms++] = r;
}

static void carve_h(Level *lvl, int x1, int x2, int y) {
    int from = x1 < x2 ? x1 : x2;
    int to   = x1 < x2 ? x2 : x1;
    for (int x = from; x <= to; x++)
        if (lvl->tiles[y][x] == T_VOID)
            lvl->tiles[y][x] = T_CORRIDOR;
}

static void carve_v(Level *lvl, int y1, int y2, int x) {
    int from = y1 < y2 ? y1 : y2;
    int to   = y1 < y2 ? y2 : y1;
    for (int y = from; y <= to; y++)
        if (lvl->tiles[y][x] == T_VOID)
            lvl->tiles[y][x] = T_CORRIDOR;
}

static void connect(Level *lvl, int x1, int y1, int x2, int y2) {
    if (rng_bool()) {
        carve_h(lvl, x1, x2, y1);
        carve_v(lvl, y1, y2, x2);
    } else {
        carve_v(lvl, y1, y2, x1);
        carve_h(lvl, x1, x2, y2);
    }
}

static void connect_rooms(Level *lvl) {
    for (int i = 1; i < lvl->n_rooms; i++) {
        int ax, ay, bx, by;
        room_center(&lvl->rooms[i - 1], &ax, &ay);
        room_center(&lvl->rooms[i],     &bx, &by);
        connect(lvl, ax, ay, bx, by);
    }
}

static void place_stairs(Level *lvl) {
    /* Drop the down-stairs in the last-placed room — by BSP order this is
     * usually the room furthest from room 0 where the player spawns. */
    if (lvl->n_rooms < 2) return;
    const Room *r = &lvl->rooms[lvl->n_rooms - 1];
    int sx = r->x + rng_range(r->w);
    int sy = r->y + rng_range(r->h);
    lvl->tiles[sy][sx] = T_STAIRS_DOWN;
}

void map_mark_walls(Level *lvl) {
    /* Anything VOID adjacent (8-way) to FLOOR or (4-way) to CORRIDOR becomes WALL. */
    for (int y = 0; y < MAP_H; y++) {
        for (int x = 0; x < MAP_W; x++) {
            if (lvl->tiles[y][x] != T_VOID) continue;
            bool adj = false;
            for (int dy = -1; dy <= 1 && !adj; dy++) {
                for (int dx = -1; dx <= 1 && !adj; dx++) {
                    if (!dx && !dy) continue;
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || nx >= MAP_W || ny < 0 || ny >= MAP_H) continue;
                    Tile t = lvl->tiles[ny][nx];
                    if (t == T_FLOOR) { adj = true; break; }
                    if (t == T_CORRIDOR && (dx == 0 || dy == 0)) { adj = true; break; }
                }
            }
            if (adj) lvl->tiles[y][x] = T_WALL;
        }
    }
}

void map_generate(Level *lvl) {
    memset(lvl, 0, sizeof(*lvl));

    BSPNode *root = bsp_new(0, 0, MAP_W, MAP_H);
    bsp_split(root, 4);
    place_rooms(root, lvl);
    bsp_free(root);

    connect_rooms(lvl);
    place_stairs(lvl);
    map_mark_walls(lvl);
}

/* F10 — single hand-laid room. No stairs (this is the bottom). */
void map_generate_boss(Level *lvl) {
    memset(lvl, 0, sizeof(*lvl));
    Room r = { 4, 2, MAP_W - 8, MAP_H - 4 };
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            lvl->tiles[y][x] = T_FLOOR;
    lvl->rooms[0] = r;
    lvl->n_rooms = 1;
    map_mark_walls(lvl);
}
