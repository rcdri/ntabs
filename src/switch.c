/* What is open, and the little window with it: Ctrl+Tab goes to the last one at once; with Ctrl held down it shows them all. */
#include "ntabs.h"
#include "own.h"                                        /* nLayer's own: which programs there are, and whose screen is open */
#include <os.h>
#include <libndls.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Item *items[MOST], home_item = {.kind = HOME, .name = "Home"};
int nitems;
Item *volatile pending;
static Item *doomed;                                    /* to be closed as soon as TI-OS is back */
static uint32_t since;
static void wish(Item *i) { pending = i; since = layer_ms(); }
static void close_item(Item *i) { if (i->kind == PROG) prog_kill(i); else if (i->kind == DOC) doc_close(i); else if (i->app) ((HubApp *)i->app)->leave(i->app); }
void switch_rest(void)                                  /* TI-OS's main loop */
{
    prog_arrived();
    if (doomed) { Item *i = doomed; doomed = NULL; bool doc = i->kind == DOC; if (pending == i) pending = NULL; close_item(i); if (doc) return; }
    if (!pending) return;
    Item *i = pending;
    pending = NULL;
    if (layer_ms() - since < 5000) go_to(i);
}
static uint32_t clock_;

Item *item_new(int kind)
{
    if (nitems == MOST) return NULL;
    Item *i = calloc(1, sizeof *i);
    if (!i) return NULL;
    i->kind = kind;
    items[nitems++] = i;
    return i;
}
void item_drop(Item *i)
{
    for (int n = 0; n < nitems; ++n) if (items[n] == i) { memmove(items + n, items + n + 1, (size_t)(--nitems - n) * sizeof *items); break; }
    if (pending == i) pending = NULL;
    if (doomed == i) doomed = NULL;
    free(i);
}
Item *item_of_doc(uint32_t doc) { for (int n = 0; n < nitems; ++n) if (doc && items[n]->kind == DOC && items[n]->doc == doc) return items[n]; return NULL; }
void item_use(Item *i) { i->used = ++clock_; }

static void flush_picture(const uint16_t *p);
void thumb_from(Item *i, const uint16_t *p)
{
    for (int y = 0; y < THUMB_H; ++y)
        for (int x = 0; x < THUMB_W; ++x) {
            unsigned r = 0, g = 0, b = 0;
            for (int k = 0; k < 16; ++k) { uint16_t c = p[(y * 4 + (k >> 2)) * 320 + x * 4 + (k & 3)]; r += c >> 11; g += c >> 5 & 63; b += c & 31; }
            i->thumb[y * THUMB_W + x] = (uint16_t)(r / 16 << 11 | g / 16 << 5 | b / 16);
        }
    i->has_thumb = true;
    flush_picture(p);
}
static void flush_picture(const uint16_t *p)            /* TI-OS's display is fed from memory past the cache: nothing of its picture may stay in there */
{
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)31; a < (uintptr_t)(p + 320 * 240); a += 32) __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" ::"r"(a) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory");
}

/* ---- the keypad itself: the same in TI-OS and in a program */
#define KEYS(row) (*(volatile uint16_t *)(uintptr_t)(0x900E0000u + (row)))
enum { K_CTRL = 1, K_TAB = 2, K_SHIFT = 4, K_ESC = 8, K_S = 16, K_DEL = 32 };
static unsigned keys(void)
{
    unsigned k = 0;
    if (KEYS(0x1E) & 0x200u) k |= K_CTRL;
    if (KEYS(0x1C) & 0x200u) k |= K_TAB;
    if (KEYS(0x1C) & 0x080u) k |= K_ESC;
    if (KEYS(0x1E) & 0x100u) k |= K_SHIFT;
    if (KEYS(0x12) & 0x040u) k |= K_S;
    if (KEYS(0x1A) & 0x200u) k |= K_DEL;
    return k;
}

/* ---- the window */
#define BACK LAYER_RGB(24, 26, 32)
#define BLUE LAYER_RGB(70, 150, 255)
#define PURE LAYER_RGB(255, 255, 255)
#define GREY LAYER_RGB(150, 156, 170)
#define CARD_W 96
#define SHOWN 3
static uint16_t behind[320 * 240];
extern uint16_t *layer_target;
static int make_list(Item **list, Item *now);

static void card(const Item *i, int x, int y, bool chosen)
{
    if (chosen) layer_round(x, y, CARD_W - 4, 84, 7, BLUE, 256);
    else layer_round(x, y, CARD_W - 4, 84, 7, LAYER_RGB(44, 48, 58), 256);
    int tx = x + (CARD_W - 4 - THUMB_W) / 2, ty = y + 5;
    if (i->has_thumb) {
        uint16_t *c = layer_target;
        for (int r = 0; r < THUMB_H; ++r) memcpy(c + (ty + r) * 320 + tx, i->thumb + r * THUMB_W, THUMB_W * 2);
    } else {
        layer_rect(tx, ty, THUMB_W, THUMB_H, i->kind == HOME ? 0 : LAYER_RGB(70, 76, 90), 256);
        if (i->kind == HOME) for (int k = 0; k < 2; ++k) for (int j = 0; j < 4; ++j) layer_round(tx + 9 + j * 17, ty + 14 + k * 19, 12, 12, 3, (j + k) & 1 ? BLUE : GREY, 256);
    }
    int w = layer_text_width(&layer_small, i->name), room = CARD_W - 12;
    layer_text(&layer_small, x + (w < room ? (CARD_W - 4 - w) / 2 : 4), y + 68, i->name, chosen ? PURE : LAYER_RGB(214, 218, 228), room);
}
static void draw(Item **list, int n, int at, bool can_pair)
{
    static int first;
    int shown = n < SHOWN ? n : SHOWN;
    if (at < first) first = at;
    if (at >= first + shown) first = at - shown + 1;
    if (first > n - shown) first = n - shown;
    if (first < 0) first = 0;
    int w = shown * CARD_W + 12, h = 120, x = (320 - w) / 2, y = (240 - h) / 2;
    if (w < 204) { w = 204; x = 58; }
    uint16_t *c = layer_target;
    for (int k = 0; k < 320 * 240; ++k) c[k] = layer_mix(behind[k], 0, 110);
    layer_round(x, y, w, h, 12, BACK, 256);
    int left = (320 - (shown * CARD_W - 4)) / 2;
    for (int k = 0; k < shown; ++k) card(list[first + k], left + k * CARD_W, y + 9, first + k == at);
    if (first > 0) layer_text(&layer_medium, x + 1, y + 42, "<", PURE, 0);
    if (first + shown < n) layer_text(&layer_medium, x + w - 8, y + 42, ">", PURE, 0);
    const char *hint = can_pair && list[at]->kind == DOC && at ? "Tab: next   S: split screen   Del: close" : list[at]->kind == HOME || list[at]->path ? "Tab: next" : "Tab: next   Del: close";
    layer_text(&layer_small, x + (w - layer_text_width(&layer_small, hint)) / 2, y + 100, hint, GREY, 0);
}
static int by_use(const void *a, const void *b)
{
    uint32_t x = (*(Item *const *)a)->used, y = (*(Item *const *)b)->used;
    return x < y ? 1 : x > y ? -1 : 0;
}
/* nLayer's programs whose screen has been open. Those without one, like a clock on the home screen, are nothing to switch to */
static void live_sync(void)
{
    for (int n = nitems; n--;) {
        if (items[n]->kind != LIVE || !items[n]->app) continue;
        HubApp *a = hub->first;
        while (a && (a != items[n]->app || a->gone)) a = a->next;
        if (!a) item_drop(items[n]);
    }
}
static Item *live_item(HubApp *a)
{
    for (int n = 0; n < nitems; ++n) if (items[n]->kind == LIVE && items[n]->app == a) return items[n];
    Item *i = item_new(LIVE);
    if (!i) return NULL;
    i->app = a;
    snprintf(i->name, sizeof i->name, "%s", a->name ? a->name : "?");
    return i;
}
static int make_list(Item **list, Item *now)            /* NOW first, then the others, the last used first, Home at the end */
{
    int n = 0;
    live_sync();
    if (now) list[n++] = now;
    int from = n;
    for (int k = 0; k < nitems; ++k) if (items[k] != now) list[n++] = items[k];
    qsort(list + from, (size_t)(n - from), sizeof *list, by_use);
    if (now != &home_item) list[n++] = &home_item;
    return n;
}

typedef struct { void (*show)(void); bool (*pause)(void); uint32_t (*ms)(void); void (*open)(void); } Where;
enum { GO, PAIR, CLOSE, NOTHING };
static int choose(const Where *w, Item **list, int *n, int start, bool can_pair, int *at)
{
    unsigned was = keys() | K_TAB;
    uint32_t t0 = w->ms();
    bool open = false, dirty = true;
    *at = start;
    for (;;) {
        unsigned now = keys(), hit = now & ~was;
        was = now;
        if (!(now & K_CTRL)) return GO;
        if (hit && !open) { w->open(); open = true; }           /* it also takes what is typed meanwhile */
        if (hit & K_TAB) { *at = (*at + (now & K_SHIFT ? *n - 1 : 1)) % *n; dirty = true; }
        if (hit & K_ESC) return NOTHING;
        if ((hit & K_S) && can_pair && *at && list[*at]->kind == DOC) return PAIR;
        if ((hit & K_DEL) && list[*at]->kind != HOME && !list[*at]->path) return CLOSE;
        if (!open && w->ms() - t0 >= 180) { w->open(); open = true; }
        if (open && dirty) { draw(list, *n, *at, can_pair); w->show(); dirty = false; }
        if (!w->pause()) return NOTHING;
    }
}

/* ---- in TI-OS */
static bool opened;
static void os_open(void)
{
    if (!layer_open()) return;
    opened = true;
    memcpy(behind, layer_under(), sizeof behind);
}
static bool os_pause(void)
{
    if (!opened) { layer_sleep(10); return true; }
    return layer_input(10).what != LAYER_LEAVE;
}
void go_to(Item *i)
{
    for (;;) {
        if (i->kind == HOME) { if (VIEW != 0) ti->home(); }
        else if (i->kind == DOC) doc_show(i);
        else if (i->kind == LIVE) { item_use(i); if (i->app) ((HubApp *)i->app)->show(i->app); else nl_exec(i->path, 0, NULL); }
        else {
            prog_resume(i);                             /* left for something else? Go there at once: TI-OS would read its list of files first, and show it */
            prog_arrived();
            if (!pending || doomed) return;
            i = pending;
            pending = NULL;
            continue;
        }
        return;
    }
}
void go_on(void)                                        /* a program was put aside for another one, and its loader is not through yet */
{
    while (pending && pending->kind == PROG && !doomed) { Item *i = pending; pending = NULL; prog_resume(i); }
}
bool switch_key(void)
{
    static const Where os = {layer_show, os_pause, layer_ms, os_open};
    Item *list[MOST + 2], *now;
    docs_sync();
    now = VIEW == 1 || VIEW == 3 ? item_of_doc(MAIN) : &home_item;
    if (VIEW == 2 || VIEW == 4) now = NULL;
    int n = make_list(list, now), start = now ? 1 : 0, at;
    if (n < 2 || list[start]->kind == HOME) return false;                               /* nothing else is open */
    if (now && now->kind == DOC) thumb_from(now, (const uint16_t *)(uintptr_t)R32(ti->display + 4));
    opened = false;
    int what = choose(&os, list, &n, start, now && now->kind == DOC && VIEW == 1, &at);
    if (opened) layer_close();
    Item *to = list[at];
    if (what == NOTHING || (what == GO && to == now)) return true;
    if (what == PAIR) pair_next(now, to);
    else if (what == CLOSE) close_item(to);
    else go_to(to);
    return true;
}

/* ---- over an nLayer program's screen. That program goes on: its screen is only asked to close */
static uint16_t *os_pic(void) { return (uint16_t *)(uintptr_t)R32(ti->display + 4); }
static void ov_put(const uint16_t *p)
{
    memcpy(os_pic(), p, sizeof behind);
    flush_picture(os_pic());
    ti->refresh((void *)(uintptr_t)ti->display);
}
static void ov_open(void)
{
    opened = true;
    memcpy(behind, os_pic(), sizeof behind);
    flush_picture(os_pic());
    layer_target = layer_canvas();
    layer_noclip();
}
static void ov_show(void) { ov_put(layer_canvas()); }
static bool ov_pause(void) { layer_sleep(10); layer_pump(); return true; }
bool switch_over(struct s_ns_event *e)
{
    static const Where ov = {ov_show, ov_pause, layer_ms, ov_open};
    static bool busy, held;
    static HubApp *last;
    unsigned type = e->type & 0xFFu, key = e->key & 0xFFFFu;
    if (busy) return key != 0xAA && key != 0xAB && (type == 2 || type == 4 || type == 8 || type == 0x10);      /* TI-OS has to know when Ctrl goes up */
    HubApp *a = hub->first;
    while (a && !a->screen) a = a->next;
    if (!a || a == &own) return false;
    Item *now = live_item(a), *list[MOST + 2];
    if (!now) return false;
    if (last != a || !now->used) item_use(now);
    last = a;
    if (type == 0x10 && key == 0xED && held) { held = false; return true; }
    if (type != 8 || key != 0xED || (e->modifiers & 3u)) return false;
    held = busy = true;
    item_use(now);
    docs_sync();
    thumb_from(now, os_pic());
    int n = make_list(list, now), at;
    opened = false;
    int what = choose(&ov, list, &n, 1, false, &at);
    if (opened) ov_put(behind);
    for (int k = 0; k < 5; ++k) ov_pause();             /* the last keys are not for the program, either */
    busy = false;
    Item *to = list[at];
    if (what == CLOSE && to->kind == PROG) { prog_kill(to); return true; }
    if (what == CLOSE) doomed = to;
    else if (what != GO || to == now) return true;
    if (to != now) wish(to);
    hub->leave = 1;
    return true;
}

/* ---- in a program: interrupts are off, TI-OS stands still */
static void pg_open(void)
{
    memcpy(behind, (const void *)0xA8000000, sizeof behind);
    layer_target = layer_canvas();
    layer_noclip();
}
static void pg_show(void) { memcpy((void *)0xA8000000, layer_canvas(), 320 * 240 * 2); }
static bool pg_pause(void) { for (uint32_t t = prog_ms(); prog_ms() - t < 5;) {} return true; }
Item *switch_in_program(Item *self)
{
    static const Where pg = {pg_show, pg_pause, prog_ms, pg_open};
    Item *list[MOST + 2];
    int n = make_list(list, self), at;
    int what = choose(&pg, list, &n, 1, false, &at);
    Item *to = what == GO || what == CLOSE ? list[at] : self;
    if (what == CLOSE) {
        if (to->kind == PROG && to != self) { prog_kill(to); return self; }
        doomed = to;                                    /* itself, even if it hangs; or a document: TI-OS asks whether to save that */
        if (to == self) to = list[1];
    }
    if (to != self) wish(to);
    return to;
}
/* A resident program has the screen, with TI-OS's events in a loop of its own: Home closes it, and then... */
bool switch_resident(struct s_ns_event *e)
{
    Item *list[MOST + 2];
    docs_sync();
    const Resident *r = resident_running(main_depth);
    Item *now = NULL;
    for (int k = 0; r && k < nitems; ++k) if (items[k]->path == r->path) now = items[k];
    if (r && !now && (now = item_new(LIVE))) { now->path = r->path; snprintf(now->name, sizeof now->name, "%s", r->name); }
    if (now) { item_use(now); thumb_from(now, (const uint16_t *)(uintptr_t)R32(ti->display + 4)); }
    make_list(list, now);
    wish(list[now ? 1 : 0]);
    e->key = LAYER_KEY_HOME;
    e->ascii = 0;
    e->modifiers = 0;
    return true;
}
