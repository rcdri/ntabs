/* nTabs. Copyright (C) 2026 rcdri. Mozilla Public License 2.0. */
#include "ntabs.h"
#include <os.h>
#include <libndls.h>
#include <stdio.h>

#define CTRL_TAB 0xED
uint32_t main_depth;                                    /* TI-OS's main loop asks for events from the same depth of the stack, every dialog from further down */
static bool here;
bool at_rest(void) { return here && !MENUS; }

static uint32_t loader_return;
static bool programs;
static volatile bool ready;

static void activate(void)
{
    /* Check the instructions only after nLayer has looked for a running copy.
     * That copy will already have changed them. */
    uint32_t conflict = ti_find(loader_return);
    if (conflict) {
        char text[160];
        snprintf(text, sizeof text, "CX II-T 6.4.0.74 detected. nTabs cannot start because the instruction at %08lx reads %08lx. Ndless r%u.",
                 (unsigned long)conflict, (unsigned long)R32(conflict), nl_ndless_rev());
        show_msgbox("nTabs", text);
        layer_quit();
        return;
    }
    layer_over_screens(switch_over);
    docs_start();
    programs = progs_start(loader_return);
    ready = true;
}

extern uint32_t __crt0_savedsp;
static void begin(void)
{
    /* Ndless runs the startup folder synchronously. Save LR while its stack
     * frame is still ours, then let the installer finish before hooking it. */
    loader_return = ((uint32_t *)(uintptr_t)__crt0_savedsp)[9];
    if (!nl_isstartup()) activate();
}

static void opened(void)
{
    if (!ready) return;
    show_msgbox("nTabs", programs
        ? "nTabs is running. Open two saved documents, then hold Ctrl and press Tab to see both."
        : "Document tabs are running. Open two saved documents and press Ctrl+Tab. Ndless programs cannot be paused.");
}

static bool event(struct s_ns_event *e)
{
    static bool held;
    if (!ready) {
        if (layer_taken() || !layer_where() || layer_menu() || nl_isstartup()) return false;
        activate();
        if (!ready) return false;
    }
    unsigned type = e->type & 0xFFu, key = e->key & 0xFFFFu;
    uint32_t sp = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    if (sp > main_depth) main_depth = sp;
    here = main_depth - sp < 600;
    if (at_rest()) {
        switch_rest();
        if (VIEW == 1) {
            pair_shown();
            if (type == 8 && (key == LAYER_KEY_HOME || (e->modifiers & 4u)) && key != CTRL_TAB && key != 0xAA) {      /* it may be about to go */
                docs_sync();
                Item *i = item_of_doc(MAIN);
                if (i) thumb_from(i, (const uint16_t *)(uintptr_t)R32(ti->display + 4));
            }
        }
    }
    if (type == 0x10 && key == CTRL_TAB && held) { held = false; return true; }
    if (type == 8 && key == CTRL_TAB) {
        if (e->modifiers & 3u) { e->modifiers &= (typeof(e->modifiers))~3u; return false; }     /* with Shift: TI-OS's own Ctrl+Tab, the next app on the page */
        if (at_rest() && switch_key()) { held = true; return true; }
        if (!here && !MENUS && switch_resident(e)) held = true;
        return false;
    }
    return pair_event(e);
}
static void nudge(void *x) { (void)x; }
static void tick(void)
{
    if (!ready) return;
    if (pending) layer_call(nudge, NULL);
    pair_line();
}
int main(void)
{
    static const LayerApp app = {.id = LAYER_ID('t', 'a', 'b', 's'), .name = "nTabs", .version = "1", .start = begin,
        .open = opened, .event = event, .tick = tick, .tick_ms = 40, .stop = ti_unhook};
    const char *error = ti_check_os();
    if (error) {
        if (!nl_isstartup()) {
            char text[160];
            snprintf(text, sizeof text, "%s OS ID %08lx, Ndless r%u.", error, (unsigned long)R32(0x10000020), nl_ndless_rev());
            show_msgbox("nTabs", text);
        }
        return 1;
    }
    return layer_main(&app);
}
