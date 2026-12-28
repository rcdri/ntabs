/* An Ndless program runs inside one call of Ndless's loader, with interrupts off: TI-OS stands still until it returns. Here it gets a stack of its own. So it can be
 * left in the middle, as if it had returned (as a "resident" one, whose memory stays), and gone on with later from TI-OS's main loop.
 *
 * What notices Ctrl+Tab in it: the watchdog's timer, which nobody uses, as a fast interrupt (FIQ), which programs leave on. It only acts in the program's own code, not
 * in the middle of something that TI-OS does for it.
 *
 * What a program changes in the hardware goes with it: display, timers, interrupt controller, page table, exception vectors, SRAM. */
#include "ntabs.h"
#include <os.h>
#include <libndls.h>
#include <stdlib.h>
#include <string.h>

#define STACK (192u * 1024u)
#define FB 0xA8000000u
#define FB_SIZE 153600u
#define SRAM 0xA4000000u
#define SRAM_SIZE 0x40000u
#define VIC(n) R32(0xDC000000u + 4 * (n))
#define VEC(n) R32(4 * (n))
#define WDT 3u

typedef struct {
    uint32_t lcd[7], cursor, palette[128], timer[6][3], vic_select, vic_on, vectors[16], ttb;
    uint32_t *l1;                                       /* 4096 */
    uint8_t *sram;                                      /* NULL: as TI-OS has it */
    uint8_t *screen;                                    /* NULL: not in the display's memory */
} Hw;
typedef struct Prog {
    struct Prog *parent;
    uint32_t sp, host_sp;                               /* where each of the two goes on */
    uint8_t *stack;
    void *base;                                         /* its image */
    int (*entry)(int, char **);
    int argc, ret;
    char **argv;
    bool started_by_us, done, busy, fixed;
    Hw hw, host;
    Item *item;
} Prog;

bool in_program;
static volatile uint32_t prog_ticks;
static Prog *volatile cur;
static volatile bool want, leaving;                     /* leaving: out of all of them, TI-OS is wanted */
static uint32_t entry_reg, own_from, own_to, ndless_from, ndless_to, flag;    /* FLAG: Ndless's "is the program resident?" */
extern bool layer_dummy;

extern void prog_gate(void), prog_first(void), prog_break(void), prog_fiq_entry(void);
extern void prog_co(uint32_t *save, uint32_t to);
uint32_t prog_brk_pc, prog_brk_psr, prog_fiq_stack[512] __attribute__((aligned(8)));

__asm__(".text\n.arm\n.balign 4\n"
"prog_co: .global prog_co\n"
"    stmfd sp!, {r4-r12, lr}\n    str sp, [r0]\n    mov sp, r1\n    ldmfd sp!, {r4-r12, pc}\n"
/* in place of the loader's "blx rN" */
"prog_gate: .global prog_gate\n"
"    stmfd sp!, {r0-r12, lr}\n    mov r0, sp\n    bl prog_launch\n    add sp, sp, #4\n    ldmfd sp!, {r1-r12, pc}\n"
"prog_first: .global prog_first\n"
"    msr cpsr_c, #0x93\n    b prog_main\n"
/* where the interrupt lets a program go on when Ctrl+Tab has been pressed */
"prog_break: .global prog_break\n"
"    stmfd sp!, {r0-r12, lr, pc}\n    ldr r0, =prog_brk_pc\n    ldr r1, [r0]\n    str r1, [sp, #56]\n    ldr r0, =prog_brk_psr\n    ldr r4, [r0]\n"
"    mov r5, sp\n    bic sp, sp, #7\n    bl prog_stop\n    mov sp, r5\n    msr spsr_cxsf, r4\n    ldmfd sp!, {r0-r12, lr, pc}^\n"
"prog_fiq_entry: .global prog_fiq_entry\n"
"    sub lr, lr, #4\n    ldr sp, =prog_fiq_stack + 2048\n    stmfd sp!, {r0-r7, lr}\n    mrs r0, spsr\n    stmfd sp!, {r0}\n    mov r0, sp\n    bl prog_fiq\n"
"    ldmfd sp!, {r0}\n    msr spsr_cxsf, r0\n    ldmfd sp!, {r0-r7, pc}^\n"
"    .ltorg\n");

/* -------------------------------------------------------------------------------------- hardware */
static void clean_all(void)
{
    __asm__ volatile("1: mrc p15, 0, r15, c7, c10, 3\n bne 1b\n mov r0, #0\n mcr p15, 0, r0, c7, c10, 4\n mcr p15, 0, r0, c7, c5, 0\n mcr p15, 0, r0, c8, c7, 0" ::: "r0", "cc", "memory");
}
static uint32_t ttb_get(void) { uint32_t t; __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(t)); return t; }
static void ttb_set(uint32_t t) { __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" :: "r"(t)); }
static volatile uint32_t *timer_at(int k) { static const uint32_t at[3] = {0x90010000u, 0x900C0000u, 0x900D0000u}; return (volatile uint32_t *)(uintptr_t)(at[k / 2] + (k & 1 ? 0x20u : 0)); }

static void hw_save(Hw *h, bool screen)
{
    for (int i = 0; i < 7; ++i) h->lcd[i] = R32(0xC0000000u + 4 * i);
    h->cursor = R32(0xC0000C00u);
    for (int i = 0; i < 128; ++i) h->palette[i] = R32(0xC0000200u + 4 * i);
    for (int k = 0; k < 6; ++k) { volatile uint32_t *t = timer_at(k); h->timer[k][0] = t[0]; h->timer[k][1] = t[1]; h->timer[k][2] = t[2]; }
    h->vic_select = VIC(3) & ~(1u << WDT);
    h->vic_on = VIC(4) & ~(1u << WDT);
    for (int i = 0; i < 16; ++i) h->vectors[i] = VEC(i);
    h->ttb = ttb_get();
    h->l1 = malloc(16384);
    if (h->l1) memcpy(h->l1, (const void *)(uintptr_t)(h->ttb & ~0x3FFFu), 16384);
    h->sram = malloc(SRAM_SIZE);
    if (h->sram) memcpy(h->sram, (const void *)(uintptr_t)SRAM, SRAM_SIZE);
    h->screen = screen ? malloc(FB_SIZE) : NULL;
    if (h->screen) memcpy(h->screen, (const void *)(uintptr_t)FB, FB_SIZE);
}
static void hw_forget(Hw *h)
{
    free(h->l1);
    free(h->sram);
    free(h->screen);
    h->l1 = NULL;
    h->sram = h->screen = NULL;
}
static bool in_table(const Hw *h, uint32_t a) { uint32_t t = h->ttb & ~0x3FFFu; return a >= t && a < t + 16384; }
static void hw_load(Hw *h)
{
    uint32_t t = h->ttb & ~0x3FFFu;
    clean_all();
    if (h->sram) for (uint32_t i = 0; i < SRAM_SIZE; i += 4) if (!in_table(h, SRAM + i)) R32(SRAM + i) = *(uint32_t *)(h->sram + i);
    if (h->l1) for (uint32_t i = 0; i < 4096; ++i) if (R32(t + 4 * i) != h->l1[i]) R32(t + 4 * i) = h->l1[i];
    clean_all();
    if (ttb_get() != h->ttb) { ttb_set(h->ttb); clean_all(); }
    for (int i = 0; i < 16; ++i) VEC(i) = h->vectors[i];
    clean_all();
    for (int k = 0; k < 6; ++k) {
        volatile uint32_t *r = timer_at(k);
        r[2] = 0;
        r[3] = 1;
        r[0] = h->timer[k][1];                          /* it goes on from where it was */
        r[2] = h->timer[k][2];
    }
    for (int n = 0; n < 1000; ++n) (void)R32(0x900D0004u);              /* the timers take that with their own, slow clock */
    for (int k = 0; k < 6; ++k)                         /* and those that begin again by themselves do so from here */
        if ((h->timer[k][2] & 0xC0u) == 0xC0u && h->timer[k][0] != h->timer[k][1]) timer_at(k)[6] = h->timer[k][0];
    if (h->screen) memcpy((void *)(uintptr_t)FB, h->screen, FB_SIZE);
    for (int i = 0; i < 4; ++i) if (R32(0xC0000000u + 4 * i) != h->lcd[i]) R32(0xC0000000u + 4 * i) = h->lcd[i];
    for (int i = 0; i < 128; ++i) R32(0xC0000200u + 4 * i) = h->palette[i];
    R32(0xC0000010u) = h->lcd[4];
    R32(0xC0000018u) = h->lcd[6];
    R32(0xC0000C00u) = h->cursor;
    VIC(5) = ~0u;
    VIC(3) = h->vic_select;
    VIC(4) = h->vic_on;
}
/* A program that has hardly touched the SRAM has not used it: what is different is TI-OS's own */
static void sram_or_not(Hw *mine, Hw *host)
{
    unsigned n = 0;
    if (!mine->sram || !host->sram) return;
    for (uint32_t i = 0; i < SRAM_SIZE; i += 4) n += !in_table(mine, SRAM + i) && *(uint32_t *)(mine->sram + i) != *(uint32_t *)(host->sram + i);
    if (n >= 2048) return;
    free(mine->sram);
    free(host->sram);
    mine->sram = host->sram = NULL;
}

/* Time, while TI-OS stands still but its tick timer runs (32768 a second, 10 ms round): asked for often enough it adds up */
uint32_t prog_ms(void)
{
    static uint32_t last, sum;                          /* 1/32768 s */
    uint32_t now = R32(0x900D0004u), load = R32(0x900D0000u);
    unsigned slower = R32(0x900D0008u) >> 2 & 3u;        /* it counts every one, 16th or 256th */
    sum += (last >= now ? last - now : last + load - now) << (slower == 1 ? 4 : slower == 2 ? 8 : 0);
    last = now;
    return (uint32_t)((uint64_t)sum * 1000u >> 15);
}
static bool any_key(void)
{
    for (uint32_t a = 0x900E0010u; a < 0x900E0020u; a += 4) if (R32(a)) return true;
    return false;
}

/* ------------------------------------------------------------------------------- the interrupt */
static uint32_t wdt_load;                               /* 10 ms of the watchdog's clock */
static void wdt(uint32_t load, uint32_t control)
{
    R32(0x90060C00u) = 0x1ACCE551u;
    R32(0x90060008u) = 0;
    R32(0x90060000u) = load;
    R32(0x9006000Cu) = 1;
    R32(0x90060008u) = control;
    R32(0x90060C00u) = 0;
}
static bool wdt_measure(void)
{
    uint32_t vic = VIC(4), was = layer_lock();
    VIC(5) = 1u << WDT;
    wdt(~0u, 1);
    prog_ms();
    uint32_t t0 = prog_ms(), v0 = R32(0x90060004u);
    while (prog_ms() - t0 < 5) {}
    uint32_t n = v0 - R32(0x90060004u);
    wdt(~0u, 0);
    if (vic & 1u << WDT) VIC(4) = 1u << WDT;
    layer_unlock(was);
    wdt_load = n * 2;
    return n > 100 && n < 0x20000000u;
}
#define KEYS(row) (*(volatile uint16_t *)(uintptr_t)(0x900E0000u + (row)))
static uint32_t old_fiq, old_fiq_at;
static void watch_on(void)
{
    if (VEC(15) != (uint32_t)(uintptr_t)prog_fiq_entry) { old_fiq = VEC(15); old_fiq_at = 1; VEC(15) = (uint32_t)(uintptr_t)prog_fiq_entry; clean_all(); }
    wdt(wdt_load, 1);
    VIC(3) |= 1u << WDT;
    VIC(4) = 1u << WDT;
}
static void watch_off(void)
{
    wdt(wdt_load, 0);
    VIC(5) = 1u << WDT;
    VIC(3) &= ~(1u << WDT);
    if (old_fiq_at) { VEC(15) = old_fiq; old_fiq_at = 0; clean_all(); }
}
/* R: spsr, r0-r7, pc */
__attribute__((used)) void prog_fiq(uint32_t *r)
{
    static bool was;
    bool ctrl = KEYS(0x1E) & 0x200u;
    R32(0x90060C00u) = 0x1ACCE551u;
    R32(0x9006000Cu) = 1;
    uint32_t load = ctrl || want ? wdt_load / 20 : wdt_load;        /* with Ctrl down every 0.5 ms: the program may use Tab itself and must not see it first */
    if (R32(0x90060000u) != load) R32(0x90060000u) = load;
    R32(0x90060C00u) = 0;
    ++prog_ticks;
    Prog *p = cur;
    if (!p || p->busy || p->fixed) return;
    bool both = ctrl && (KEYS(0x1C) & 0x200u);
    if (both && !was) want = true;
    was = both;
    if (!want && !leaving) return;
    if ((r[0] & 0x1Fu) != 0x13u) return;
    uint32_t pc = r[9], sp;
    if (pc < 0x11000000u || pc >= 0x14000000u || pc - own_from < own_to - own_from || pc - ndless_from < ndless_to - ndless_from) return;
    __asm__ volatile("mrs r2, cpsr\n msr cpsr_c, #0xD3\n mov r1, sp\n msr cpsr_c, r2\n mov %0, r1" : "=r"(sp) :: "r1", "r2");
    if (sp - (uint32_t)(uintptr_t)p->stack >= STACK) return;
    /* nMedia reads the flash chip itself. In the middle of that TI-OS could not use it: a moment later, but not for ever, if it hangs there */
    static unsigned waited;
    if (((R32(0xB8000020u) & 3u) || (R32(0xB8000010u) & 0x100100u)) && ++waited < 2000) return;
    waited = 0;
    p->busy = true;
    prog_brk_pc = pc;
    prog_brk_psr = r[0];
    r[0] = 0xD3u;
    r[9] = (uint32_t)(uintptr_t)prog_break;
}

/* ----------------------------------------------------------------------------------- the two sides */
static void stack_is(uint8_t *at, uint32_t *keep)       /* TI-OS looks whether the stack pointer is within it */
{
    uint32_t task = ti->task();
    if (keep) { keep[0] = R32(task + 36); keep[1] = R32(task + 40); }
    R32(task + 36) = (uint32_t)(uintptr_t)at;
    R32(task + 40) = (uint32_t)(uintptr_t)at + STACK - 8;
}
static bool picture(const Hw *h, uint16_t *to);

/* On the host's stack. Comes back when the program has ended or has been put aside */
static void run(Prog *p)
{
    uint32_t keep[2];
    p->parent = cur;
    if (p->parent) p->parent->busy = true;
    stack_is(p->stack, keep);
    cur = p;
    in_program = true;
    p->busy = false;
    want = false;
    watch_on();
    prog_co(&p->host_sp, p->sp);
    watch_off();
    cur = p->parent;
    in_program = cur != NULL;
    uint32_t task = ti->task();
    R32(task + 36) = keep[0];
    R32(task + 40) = keep[1];
    if (cur) { cur->busy = false; watch_on(); }
}
__attribute__((used, noreturn)) void prog_main(void)
{
    Prog *p = cur;
    int ret = p->entry(p->argc, p->argv);
    __asm__ volatile("msr cpsr_c, #0xD3");
    p = cur;
    p->ret = ret;
    p->done = true;
    prog_co(&p->sp, p->host_sp);
    for (;;) {}
}
static void put_aside(Prog *p)                          /* on the program's stack; TI-OS's hardware is back */
{
    R8(flag) = 1;                                       /* the loader leaves its memory alone */
    prog_co(&p->sp, p->host_sp);
    /* ... and here it goes on, some time later */
}
__attribute__((used)) void prog_stop(void)
{
    Prog *p = cur;
    want = false;
    hw_save(&p->hw, false);
    if (p->hw.lcd[4] >= FB && p->hw.lcd[4] < FB + FB_SIZE && (p->hw.screen = malloc(FB_SIZE))) memcpy(p->hw.screen, (const void *)(uintptr_t)FB, FB_SIZE);
    sram_or_not(&p->hw, &p->host);
    hw_load(&p->host);
    R32(0xC0000C00u) &= ~1u;
    watch_on();
    if (picture(&p->hw, (uint16_t *)(uintptr_t)FB)) thumb_from(p->item, (const uint16_t *)(uintptr_t)FB);
    Item *to = p->item;
    if (leaving) to = NULL;
    else {
        __asm__ volatile("msr cpsr_c, #0x93");
        to = switch_in_program(p->item);
        for (uint32_t t0 = prog_ms(); prog_ms() - t0 < 1500 && (KEYS(0x1C) & 0x200u);) {}
        __asm__ volatile("msr cpsr_c, #0xD3");
    }
    if (to != p->item) {
        if (to) leaving = true;
        put_aside(p);
        prog_ms();
        for (uint32_t t0 = prog_ms(); prog_ms() - t0 < 1500 && ((KEYS(0x1C) & 0x200u) || (KEYS(0x1E) & 0x200u));) {}
    }
    hw_load(&p->hw);
    hw_forget(&p->hw);
    if (cur == p) watch_on();
    want = false;
    p->busy = false;
}

/* --------------------------------------------------------------------------- started by the loader */
static Resident residents[12];
static unsigned nresidents;
static bool block_of(uint32_t at, uint32_t *from, uint32_t *to) { extern bool os_heap_block(uintptr_t, uintptr_t *, uintptr_t *); uintptr_t f, t; if (!os_heap_block(at, &f, &t)) return false; *from = f; *to = t; return true; }

__attribute__((used)) int prog_launch(uint32_t *r)
{
    int (*entry)(int, char **) = (int (*)(int, char **))(uintptr_t)r[entry_reg];
    int argc = (int)r[0];
    char **argv = (char **)(uintptr_t)r[1];
    size_t n = 0;
    for (int i = 0; i < argc; ++i) n += strlen(argv[i]) + 1;
    Item *it = nitems < MOST ? item_new(PROG) : NULL;
    Prog *p = it ? calloc(1, sizeof *p + ((size_t)argc + 1) * sizeof(char *) + n) : NULL;
    uint32_t from, to;
    if (p) p->stack = malloc(STACK);
    if (!p || !p->stack || argc < 1 || !block_of((uint32_t)(uintptr_t)entry, &from, &to)) {
        if (p) free(p->stack);
        free(p);
        if (it) item_drop(it);
        return entry(argc, argv);
    }
    p->base = (void *)(uintptr_t)(from + 16);
    p->entry = entry;
    p->argc = argc;
    p->argv = (char **)(p + 1);
    char *s = (char *)(p->argv + argc + 1);
    for (int i = 0; i < argc; ++i) { p->argv[i] = s; strcpy(s, argv[i]); s += strlen(s) + 1; }     /* the loader's are on its stack */
    p->item = it;
    it->prog = p;
    const char *slash = strrchr(argv[0], '/');
    strncpy(it->name, slash ? slash + 1 : argv[0], sizeof it->name - 1);
    char *dot = strrchr(it->name, '.');
    if (dot) *dot = 0;
    uint32_t *sp = (uint32_t *)(uintptr_t)(((uint32_t)(uintptr_t)p->stack + STACK - 64) & ~7u) - 10;
    memset(sp, 0, 40);
    sp[9] = (uint32_t)(uintptr_t)prog_first;
    p->sp = (uint32_t)(uintptr_t)sp;
    /* a program made for the old display: Ndless translates for it, and stops that when it "returns" */
    p->fixed = (R32((ttb_get() & ~0x3FFFu) + 4 * 0xC00u) >> 20) != 0xC00u;
    hw_save(&p->host, false);
    item_use(it);
    run(p);
    int ret = p->ret;
    if (!p->done) {
        if (!cur) go_on();
        R8(flag) = 1;                                   /* even if it has ended by now: its memory is not the loader's any more */
        return 0;
    }
    if (R8(flag) && nresidents < sizeof residents / sizeof *residents) {
        Resident *q = &residents[nresidents++];
        q->from = from;
        q->to = to;
        strncpy(q->name, it->name, sizeof q->name - 1);
        strncpy(q->path, p->argv[0], sizeof q->path - 1);
    }
    hw_forget(&p->host);
    free(p->stack);
    free(p);
    item_drop(it);
    return ret;
}
const Resident *resident_running(uint32_t stack_top)
{
    for (uint32_t a = (uint32_t)(uintptr_t)__builtin_frame_address(0) & ~3u; a < stack_top; a += 4) {
        uint32_t w = R32(a);
        if (w - own_from < own_to - own_from) continue;
        for (unsigned k = nresidents; k--;) if (w - residents[k].from < residents[k].to - residents[k].from) return &residents[k];
    }
    return NULL;
}

/* ------------------------------------------------------------------------------------- from TI-OS */
void prog_resume(Item *it)
{
    Prog *p = it->prog;
    if (cur || !p) return;
    uint32_t was = layer_lock();
    leaving = false;
    item_use(it);
    hw_forget(&p->host);
    hw_save(&p->host, true);
    R32(0xC0000C00u) &= ~1u;
    R8(flag) = 0;
    run(p);
    if (p->done) {
        hw_load(&p->host);
        bool stays = R8(flag);
        hw_forget(&p->host);
        free(p->stack);
        if (!stays) ti->free(p->base);
        free(p);
        item_drop(it);
    } else R32(0xC0000C00u) = p->host.cursor;
    prog_ms();
    for (uint32_t t0 = prog_ms(), quiet = t0; prog_ms() - quiet < 50 && prog_ms() - t0 < 1500;) if (any_key()) quiet = prog_ms();
    layer_unlock(was);
    ti->invalidate(MAIN, 0, 0, 0, 320, 240);
}
void prog_kill(Item *it)
{
    Prog *p = it->prog;
    if (!p || p == cur) return;
    hw_forget(&p->hw);
    hw_forget(&p->host);
    free(p->stack);
    ti->free(p->base);
    free(p);
    item_drop(it);
}

/* what it shows, in TI-OS's format */
static bool picture(const Hw *h, uint16_t *to)
{
    uint32_t at = h->lcd[4], bpp = h->lcd[6] >> 1 & 7u, bits = bpp < 4 ? 1u << bpp : bpp == 5 ? 32 : 16;
    const uint8_t *pic = h->screen && at >= FB && at < FB + FB_SIZE ? h->screen + (at - FB) : at >= 0x10000000u && at < 0x13F00000u ? (const uint8_t *)(uintptr_t)at : NULL;
    if (!pic) return false;
    const uint16_t *pal = (const uint16_t *)h->palette;
    for (uint32_t n = 0; n < 320 * 240; ++n) {
        uint32_t c;
        if (bits == 32) { uint32_t v = ((const uint32_t *)(const void *)pic)[n]; c = (v >> 8 & 0xF800u) | (v >> 5 & 0x7E0u) | (v >> 3 & 31u); }
        else if (bpp == 6) c = ((const uint16_t *)(const void *)pic)[n];
        else if (bpp == 7) { uint32_t v = ((const uint16_t *)(const void *)pic)[n]; c = (v << 4 & 0xF000u) | (v << 3 & 0x780u) | (v << 1 & 0x1Eu); }
        else {
            uint32_t v = bpp == 4 ? ((const uint16_t *)(const void *)pic)[n] : pal[pic[n * bits / 8] >> (n * bits % 8) & ((1u << bits) - 1)];
            c = (v << 1 & 0xFFC0u) | (v & 31u);
        }
        to[n] = (uint16_t)c;
    }
    return true;
}

/* RETURNED_TO: where this program itself returns to, right behind the loader's call */
bool progs_start(uint32_t returned_to)
{
    uint32_t site = returned_to - 4, call = R32(site), from, to;
    if ((call & 0xFFFFFFF0u) != 0xe12fff30u) return false;                             /* blx rN */
    entry_reg = call & 15u;
    if (!block_of(site, &ndless_from, &ndless_to) || !block_of((uint32_t)(uintptr_t)&prog_gate, &own_from, &own_to)) return false;
    /* the first "is it resident?" after the call: ldr r3, [pc, #x]; ldrb r3, [r3, #3] is its neighbour, "redraw the screen?" */
    for (uint32_t a = site; a < site + 0x80 && !flag; a += 4)
        if ((R32(a) & 0xFFFFF000u) == 0xe59f3000u && R32(a + 4) == 0xe5d33003u) flag = R32(a + 8 + (R32(a) & 0xFFFu));
    if (!flag || !wdt_measure()) return false;
    int32_t far = (int32_t)((uint32_t)(uintptr_t)prog_gate - (site + 8));
    if (far >= 0x2000000 || far < -0x2000000) return false;
    (void)from; (void)to;
    ti_poke(site, 0xeb000000u | ((uint32_t)far >> 2 & 0xFFFFFFu));
    ti_poke(ti->irq_control + 4, 0xe2001080u);                                         /* TI-OS's "all interrupts off" leaves the fast one on */
    return true;
}
void prog_arrived(void) { leaving = false; }
