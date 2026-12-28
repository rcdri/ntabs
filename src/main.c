/* nTabs. Copyright (C) 2026 rcdri. Mozilla Public License 2.0. */
#include "ntabs.h"
#include <os.h>
#include <libndls.h>

#define CTRL_TAB 0xED
uint32_t main_depth;                                    /* TI-OS's main loop asks for events from the same depth of the stack, every dialog from further down */
static bool here;
bool at_rest(void) { return here && !MENUS; }

static bool event(struct s_ns_event *e)
{
    static bool held;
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
static void tick(void) { if (pending) layer_call(nudge, NULL); pair_line(); }

extern uint32_t __crt0_savedsp;
static void begin(void)
{
    layer_over_screens(switch_over);
    docs_start();
    if (!progs_start(((uint32_t *)(uintptr_t)__crt0_savedsp)[9])) show_msgbox("nTabs", "Documents work, but this version of Ndless is unknown: programs cannot be paused.");
}
int main(void)
{
    static const LayerApp app = {.id = LAYER_ID('t', 'a', 'b', 's'), .name = "nTabs", .version = "1", .start = begin, .event = event, .tick = tick, .tick_ms = 40, .stop = ti_unhook};
    if (!ti_find()) { show_msgbox("nTabs", "nTabs needs TI-OS 6.4.0.74 on a CX II-T."); return 1; }
    return layer_main(&app);
}
