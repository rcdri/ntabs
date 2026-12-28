/* TI-OS shows one document. It keeps everything that belongs to one behind a few words of its GUI's state: the document, its folder and name, and the frame
 * that shows it. So a document can be put aside, whole, as it is, and TI-OS thinks that none is open; and it can come back.
 *
 * Two on one screen: every page is as wide as the screen and has its apps in it. Those of a paired document get only their half of it, wherever TI-OS arranges
 * them. The page of the other document hangs in the same frame next to this one's, so TI-OS paints both. */
#include "ntabs.h"
#include <os.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int (*orig_open)(const char *, const char *, int);
static void (*orig_arrange)(uint32_t);
static int unsaved;

/* ---- the pair */
#define TOP 0x17
#define FULL_W 320
#define FULL_H 217
static Item *pair[2];
static bool stacked;
static uint32_t beside;                                 /* the page of the other document, in the frame of the one that TI-OS shows */
typedef struct { int x, y, w, h; } Rect;
static Rect half(int side)
{
    if (stacked) return side ? (Rect){0, 108, FULL_W, FULL_H - 108} : (Rect){0, 0, FULL_W, 108};
    return side ? (Rect){160, 0, 160, FULL_H} : (Rect){0, 0, 160, FULL_H};
}
static int side_of(uint32_t doc)
{
    if (pair[0] && doc) for (int s = 0; s < 2; ++s) if (pair[s]->doc == doc) return s;
    return -1;
}
bool pair_with(const Item *a, const Item *b) { return pair[0] && ((pair[0] == a && pair[1] == b) || (pair[0] == b && pair[1] == a)); }

static void arrange_in(uint32_t card, int w, int h, int dx, int dy)
{
    uint32_t was_w = R32(card + 0xc), was_h = R32(card + 0x10);
    R32(card + 0xc) = (uint32_t)w;
    R32(card + 0x10) = (uint32_t)h;
    orig_arrange(card);
    R32(card + 0xc) = was_w;
    R32(card + 0x10) = was_h;
    if (!dx && !dy) return;
    for (int k = 0; k < 4; ++k) {
        uint32_t app = R32(card + 0xcc + 4 * k);
        bool seen = !app;
        for (int j = 0; j < k; ++j) seen |= R32(card + 0xcc + 4 * j) == app;
        if (!seen) ti->set_pos(app, (int)R32(app + 4) + dx, (int)R32(app + 8) + dy);
    }
}
/* TI-OS arranges the apps of a page */
static void on_arrange(uint32_t card)
{
    int s = card ? side_of(R32(card + 0x20)) : -1;
    if (s < 0) { orig_arrange(card); return; }
    Rect r = half(s);
    if (card == beside) arrange_in(card, r.w, r.h, 0, 0);
    else arrange_in(card, r.w, r.h, r.x, r.y);
}
static void arrange_all(uint32_t doc)
{
    for (uint32_t problem = R32(R32(doc + 8) + 8); problem; problem = R32(problem + 0x10))
        for (uint32_t card = R32(problem + 8); card && R32(card + 0xe0) == problem; card = R32(card + 0xe4)) {
            uint32_t keep = R32(card + 0x20);
            if (keep != doc) R32(card + 0x20) = doc;
            on_arrange(card);
        }
}
static void beside_off(void)
{
    if (!beside) return;
    uint32_t card = beside, parent = R32(card + 0x28);
    beside = 0;
    for (volatile uint32_t *at = parent ? &R32(parent + 0x2c) : NULL; at && *at; at = &R32(*at + 0x30))
        if (*at == card) { *at = R32(card + 0x30); break; }
    R32(card + 0x30) = 0;
    ti->set_parent(card, 0);
    R32(card + 0x14) &= ~0x400u;
    R32(card + 4) = R32(card + 8) = 0;
    R32(card + 0xc) = FULL_W;
    R32(card + 0x10) = FULL_H;
    on_arrange(card);
}
static void repaint(void) { ti->invalidate(MAIN, 0, 0, 0, 320, 240); }
static void beside_on(void)
{
    int s = side_of(MAIN);
    if (s < 0 || beside || VIEW != 1) return;
    uint32_t frame = R32(FRAMES + 4), other = pair[!s]->doc, card = ti->card(other);
    if (!frame || !card) return;
    Rect r = half(!s);
    beside = card;
    ti->set_parent(card, frame);
    R32(card + 0x20) = other;                           /* set_parent has given it the frame's document */
    R32(card + 4) = (uint32_t)r.x;
    R32(card + 8) = (uint32_t)(TOP + r.y);
    on_arrange(card);
    R32(card + 0xc) = (uint32_t)r.w;
    R32(card + 0x10) = (uint32_t)r.h;
    repaint();
}
static void pair_end(void)
{
    if (!pair[0]) return;
    Item *a = pair[0], *b = pair[1];
    beside_off();
    pair[0] = pair[1] = NULL;
    arrange_all(a->doc);
    arrange_all(b->doc);
    if (MAIN) repaint();
}
void pair_next(Item *a, Item *b)
{
    if (a->kind != DOC || b->kind != DOC || a == b || VIEW != 1 || a->doc != MAIN) return;
    if (pair_with(a, b)) {
        if (stacked) { pair_end(); return; }
        beside_off();
        stacked = true;
    } else {
        pair_end();
        stacked = false;
        pair[0] = a;
        pair[1] = b;
    }
    arrange_all(a->doc);
    arrange_all(b->doc);
    beside_on();
}
bool pair_event(struct s_ns_event *e)
{
    unsigned type = e->type & 0xFFu;
    if (!beside || VIEW != 1 || MENUS || (type != 1 && type != 2)) return false;
    int s = side_of(MAIN), x = (int)e->cursor_x, y = (int)e->cursor_y - TOP;
    if (s < 0) return false;
    Rect r = half(!s);
    if (x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h) return false;
    if (type == 1) return true;                         /* the other one's apps do not follow the pointer */
    if (at_rest()) doc_show(pair[!s]);                  /* and the click is for it */
    return false;
}

/* a line under the half that has the keys */
static LayerPatch line = {.w = 160, .h = 2, .where = LAYER_DOCUMENT, .behind = true};
static void draw_line(void) { layer_rect(line.x, line.y, line.w, line.h, LAYER_RGB(20, 120, 255), 256); }
void pair_line(void)
{
    int s = beside ? side_of(MAIN) : -1;
    if (s < 0 || VIEW != 1) { if (line.draw) layer_patch_off(&line); return; }
    Rect r = half(s);
    if (line.draw && (line.x != r.x || line.y != TOP + r.y + r.h - 2 || line.w != r.w)) layer_patch_off(&line);
    line.x = (int16_t)r.x;
    line.y = (int16_t)(TOP + r.y + r.h - 2);
    line.w = (int16_t)r.w;
    layer_patch(&line, draw_line);
}

/* ---- put aside, and back */
static void copy(char *to, uint32_t from) { memcpy(to, (const void *)(uintptr_t)from, 0x300); to[0x2ff] = 0; }
static void name_it(Item *i, const char *file)
{
    if (!*file) { if (!i->name[0]) snprintf(i->name, sizeof i->name, "Unsaved %d", ++unsaved); return; }
    snprintf(i->name, sizeof i->name, "%s", file);
    char *dot = strrchr(i->name, '.');
    if (dot && !strcmp(dot, ".tns")) *dot = 0;
}
void docs_sync(void)
{
    uint32_t doc = MAIN;
    if (!doc) return;                                   /* (its item goes when TI-OS closes it) */
    Item *i = item_of_doc(doc);
    if (!i) {
        if (!(i = item_new(DOC))) return;
        i->doc = doc;
        item_use(i);
    }
    name_it(i, (const char *)(uintptr_t)(GUI + 0x308));
}
static void put_aside(void)
{
    docs_sync();
    uint32_t doc = MAIN, gui = GUI;
    Item *i = item_of_doc(doc);
    if (!i) return;
    beside_off();
    if (VIEW == 1 || VIEW == 3) ti->home();
    i->frame = R32(FRAMES + 4);
    i->state0 = R8(gui);
    copy(i->dir, gui + 8);
    copy(i->file, gui + 0x308);
    MAIN = 0;
    R32(FRAMES + 4) = 0;
    R8(gui) = 0;
    R8(gui + 8) = 0;
    ti->set_file(NULL);
}
static void bring_back(Item *i)
{
    uint32_t gui = GUI;
    memcpy((void *)(uintptr_t)(gui + 8), i->dir, 0x300);
    memcpy((void *)(uintptr_t)(gui + 0x308), i->file, 0x300);
    R8(gui) = i->state0;
    R32(FRAMES + 4) = i->frame;
    MAIN = i->doc;
    item_use(i);
}
void doc_show(Item *i)
{
    if (MAIN != i->doc) {
        if (MAIN) put_aside();
        bring_back(i);
    }
    item_use(i);
    if (VIEW != 1) ti->show_page(i->doc);
    beside_on();
}
void doc_close(Item *i)
{
    doc_show(i);
    ti->command(i->doc, 0x7f1, 0);                      /* TI-OS asks whether to save it */
}

/* ---- TI-OS opens and closes */
static bool exam(void) { return ((int (*)(void))(uintptr_t)ti->exam)() != 0; }
static bool keep(uint32_t doc)                          /* not a new one with nothing in it */
{
    return doc && nitems < MOST - 1 && !exam() && (R8(GUI + 0x308) || ti->changed(doc));
}
static bool one_of(uint32_t a, const uint32_t *list, unsigned n) { while (n--) if (list[n] == a) return true; return false; }
static uint32_t not_asked;                             /* the document that TI-OS wanted to ask about */
static int on_close(void)
{
    uint32_t from = (uint32_t)(uintptr_t)__builtin_return_address(0), doc = MAIN;
    bool stays = (one_of(from, ti->close_sites, 6) && keep(doc)) || (doc && doc == not_asked);
    not_asked = 0;
    if (stays) { put_aside(); return 0; }
    Item *i = item_of_doc(doc);
    if (i && (pair[0] == i || pair[1] == i)) pair_end();
    MAIN = 0;
    ti->set_file(NULL);
    if (doc) ti->free_doc(doc);
    if (i) item_drop(i);
    return 0;
}
/* "Do you want to save...?" No need to: it stays open */
static int (*orig_ask)(int *, int *, int *);
static int on_ask(int *cancelled, int *saved_as, int *saved)
{
    if (!one_of((uint32_t)(uintptr_t)__builtin_return_address(0), ti->ask_sites, 4) || !keep(MAIN)) { not_asked = 0; return orig_ask(cancelled, saved_as, saved); }
    not_asked = MAIN;
    if (cancelled) *cancelled = 0;
    if (saved_as) *saved_as = 0;
    if (saved) *saved = 0;
    return 0x13f2;                                      /* "No" */
}
static void plain(const char *dir, const char *file, char *to, size_t n)
{
    if (*dir == '/') ++dir;
    if (!strncasecmp(dir, "documents/", 10)) dir += 10;
    size_t k = strlen(dir);
    while (k && dir[k - 1] == '/') --k;
    snprintf(to, n, "%.*s/%s", (int)k, dir, file);
}
static int on_open(const char *dir, const char *file, int show)
{
    if (dir && file && *file) {
        char want[512], has[512];
        plain(dir, file, want, sizeof want);
        for (int n = 0; n < nitems; ++n) {
            Item *i = items[n];
            if (i->kind != DOC || i->doc == MAIN || !i->file[0]) continue;
            plain(i->dir, i->file, has, sizeof has);
            if (strcasecmp(want, has)) continue;
            if (MAIN) put_aside();
            bring_back(i);
            if (show == 1) { ti->show_page(i->doc); beside_on(); }
            return 1;
        }
    }
    return orig_open(dir, file, show);
}
void docs_start(void)
{
    orig_open = ti_hook(ti->open, on_open);
    if (R32(ti->ask) != 0xe51ff004) orig_ask = ti_hook(ti->ask, on_ask);  /* persistent Ndless owns the dialog */
    orig_arrange = ti_hook(ti->arrange, on_arrange);
    ti_hook(ti->close, on_close);                       /* always done here: nothing goes back */
}
void pair_shown(void) { if (!beside && pair[0]) beside_on(); }
