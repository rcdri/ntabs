/* nTabs: several documents and Ndless programs open at once, Ctrl+Tab between them, and two documents on one screen (TI-Nspire CX II, Ndless).
 * Copyright (C) 2026 rcdri. Mozilla Public License 2.0. */
#pragma once
#include "layer.h"
#include "layer_draw.h"
#include <stdbool.h>
#include <stdint.h>
struct s_ns_event;

#define R32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define R8(a) (*(volatile uint8_t *)(uintptr_t)(a))

/* ---- TI-OS (ti.c). Its widgets: + 4 x, y, w, h, + 0x20 the document, + 0x28 parent, first child, next sibling. A page is a widget as wide as the screen;
 * its (up to four) apps are its children */
typedef struct {
    uint32_t gui;                                       /* points to the GUI's state: + 0 a byte, + 4 the document, + 8 its folder, + 0x308 its name, + 0x6e4 the frames */
    void (*home)(void);
    void (*show_page)(uint32_t doc);
    void (*set_file)(const char *);                     /* and paints the title */
    void (*free_doc)(uint32_t doc);
    uint32_t (*card)(uint32_t doc);                     /* the page that is shown */
    uint32_t (*changed)(uint32_t doc);
    void (*set_parent)(uint32_t widget, uint32_t parent);
    void (*set_pos)(uint32_t widget, int x, int y);
    void (*invalidate)(uint32_t doc, uint32_t, int x, int y, int w, int h);
    void (*command)(uint32_t doc, uint32_t cmd, uint32_t);
    void (*refresh)(void *display);
    uint32_t display;
    uint32_t close, ask, open, arrange;                 /* functions that are hooked */
    uint32_t close_sites[6], ask_sites[4];              /* where TI-OS calls them because another document is about to be opened: return addresses */
    uint32_t irq_control;                               /* + 4: "and r1, r0, #0xC0" */
    void (*free)(void *);                               /* for what the loader has got from malloc: this program's own free() is another one */
    uint32_t (*task)(void);
    uint32_t exam;                                      /* bool (*)(void) */
} Ti;
extern const Ti *ti;
const char *ti_check_os(void);
uint32_t ti_find(uint32_t loader_return);               /* address of a conflicting instruction, or zero */
void *ti_hook(uint32_t at, void *fn);                   /* returns what calls the original */
void ti_poke(uint32_t at, uint32_t word);               /* in code; undone by ti_unhook */
void ti_unhook(void);
#define GUI   R32(ti->gui)
#define MENUS R32(ti->gui + 4)
#define FRAMES R32(GUI + 0x6e4)
#define VIEW  R8(FRAMES + 0x1c)                         /* 0 home, 1 document, 2 Scratchpad, 3 page sorter, 4 file browser */
#define MAIN  R32(GUI + 4)

/* ---- what is open (switch.c) */
#define THUMB_W 80
#define THUMB_H 60
enum { DOC, PROG, HOME, LIVE };                          /* LIVE: stays beside TI-OS and runs all the time; only its screen comes and goes */
struct Prog;
typedef struct Item {
    int kind;
    uint32_t used;                                      /* the last one has the highest number */
    char name[40];
    uint16_t thumb[THUMB_W * THUMB_H];
    bool has_thumb;
    /* a document, while it is not TI-OS's current one */
    uint32_t doc, frame;
    uint8_t state0;
    char dir[0x300], file[0x300];
    struct Prog *prog;
    void *app;                                          /* LIVE: nLayer's HubApp, or */
    const char *path;                                   /* another resident program: opening its file again shows its screen */
} Item;
#define MOST 12
extern Item *items[MOST], home_item;
extern int nitems;
Item *item_new(int kind);
void item_drop(Item *i);
Item *item_of_doc(uint32_t doc);
void item_use(Item *i);
void thumb_from(Item *i, const uint16_t *picture);
bool switch_key(void);                                  /* Ctrl+Tab in TI-OS. False: nothing to switch to */
Item *switch_in_program(Item *self);                    /* the same in a program: where to */
extern Item *volatile pending;                          /* as soon as TI-OS is back */
void switch_rest(void);
bool switch_resident(struct s_ns_event *e);
bool switch_over(struct s_ns_event *e);                 /* while an nLayer program's screen is open */
void go_to(Item *i);
void go_on(void);

/* ---- documents (docs.c), all in TI-OS's GUI task */
void docs_start(void);
void docs_sync(void);                                   /* TI-OS's current document has an item */
void doc_show(Item *i);
void doc_close(Item *i);
void pair_next(Item *a, Item *b);                       /* side by side, one above the other, off */
bool pair_with(const Item *a, const Item *b);
bool pair_event(struct s_ns_event *e);                  /* true: not for TI-OS */
extern uint32_t main_depth;
bool at_rest(void);                                     /* TI-OS's main loop, no menu, no dialog */
void pair_line(void);                                   /* in tick: a line under the half that has the keys */
void pair_shown(void);                                  /* the page of the other document is there again after Home and back */

/* ---- programs (progs.c) */
bool progs_start(uint32_t returned_to);
void prog_arrived(void);                                /* TI-OS is back: programs that are started from now on stay */
void prog_resume(Item *i);
void prog_kill(Item *i);
typedef struct { uint32_t from, to; char name[40], path[200]; } Resident;
const Resident *resident_running(uint32_t stack_top);  /* whose code TI-OS's events are asked for by */
uint32_t prog_ms(void);                                 /* for programs' side of the switcher: TI-OS's own time stands still */
extern bool in_program;
