#include "ntabs.h"
#include "tios.h"
#include <string.h>

static const Ti t_640_t = {
    .gui = 0x113c66cc, .home = (void *)0x10336548, .show_page = (void *)0x10336210, .set_file = (void *)0x10025b34, .free_doc = (void *)0x10046810,
    .card = (void *)0x10057b9c, .changed = (void *)0x10041e44, .set_parent = (void *)0x100655d0, .set_pos = (void *)0x10066d70,
    .invalidate = (void *)0x10020760, .command = (void *)0x10020eac, .refresh = (void *)0x10006db8, .display = 0x113c1b48,
    .close = 0x1002864c, .ask = 0x10027cbc, .open = 0x10028454, .arrange = 0x105d5670,
    .close_sites = {0x1030ff74, 0x1030ffc8, 0x10310f68, 0x10337480, 0x1033774c, 0x1033785c}, .ask_sites = {0x1030ffa4, 0x10311070, 0x103376b4, 0x103378b0},
    .irq_control = 0x1042b490, .exam = 0x10021c48,
    .free = (void *)0x10a0a1d0, .task = (void *)0x10429278};
static const uint32_t marks[][2] = {{0x1002864c, 0xe92d4010}, {0x10028454, 0xe92d41f0}, {0x105d5670, 0xe92d4010},
    {0x1042b494, 0xe20010c0}, {0x1030ff70, 0xebf461b5}};
const Ti *ti;
const char *ti_check_os(void)
{
    /* The same OS identifier used by Ndless for the non-CAS CX II-T. */
    if (R32(0x10000020) != 0x1042a600) return "nTabs needs the non-CAS CX II-T with TI-OS 6.4.0.74.";
    if (!layer_supported()) return "CX II-T 6.4.0.74 detected. nLayer could not verify the TI-OS functions it needs.";
    return NULL;
}

/* Ndless r2023's persistency.c installs all three hooks together. Only
 * accept jumps into the loader's own allocation. Leave its dialog alone. */
static bool persistent_ndless(uint32_t loader_return)
{
    const uint32_t sites[] = {t_640_t.ask, 0x10031e5c, 0x10031afc};
    uintptr_t from, to;
    if (!os_heap_block(loader_return, &from, &to)) return false;
    for (unsigned i = 0; i < sizeof sites / sizeof *sites; ++i) {
        uint32_t target = R32(sites[i] + 4);
        if (R32(sites[i]) != 0xe51ff004 || (target & 3u) || target < from || target >= to) return false;
    }
    return true;
}

uint32_t ti_find(uint32_t loader_return)
{
    for (unsigned i = 0; i < sizeof marks / sizeof *marks; ++i) if (R32(marks[i][0]) != marks[i][1]) return marks[i][0];
    if (R32(t_640_t.ask) != 0xe92d4ff0 && !persistent_ndless(loader_return)) return t_640_t.ask;
    ti = &t_640_t;
    return 0;
}

static void sync_code(uint32_t a, uint32_t n)
{
    uint32_t end = a + n;
    a &= ~31u;
    for (uint32_t p = a; p < end; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" ::"r"(p) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory");
    for (uint32_t p = a; p < end; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" ::"r"(p) : "memory");
}
static struct { uint32_t at, was; } done[16];
static unsigned ndone;
void ti_poke(uint32_t at, uint32_t word)
{
    if (ndone == sizeof done / sizeof *done) return;
    done[ndone].at = at;
    done[ndone++].was = R32(at);
    R32(at) = word;
    sync_code(at, 4);
}
void ti_unhook(void)
{
    while (ndone) { --ndone; R32(done[ndone].at) = done[ndone].was; sync_code(done[ndone].at, 4); }
}
/* The first two instructions move into a trampoline; "ldr rN, [pc, #x]" gets its word there */
void *ti_hook(uint32_t at, void *fn)
{
    static uint32_t tramp[4][8] __attribute__((aligned(32)));
    static unsigned used;
    if (used == 4) return NULL;
    uint32_t *t = tramp[used++], lit = 6;
    for (int k = 0; k < 2; ++k) {
        uint32_t i = R32(at + 4 * k);
        if ((i & 0x0F7F0000u) == 0x051F0000u) {
            uint32_t from = at + 4 * k + 8, off = i & 0xFFFu;
            t[lit] = R32(i & 0x00800000u ? from + off : from - off);
            i = (i & 0xFF7FF000u) | 0x00800000u | (lit * 4 - (k * 4 + 8));
            ++lit;
        }
        t[k] = i;
    }
    t[2] = 0xe51ff004u;                                 /* ldr pc, [pc, #-4] */
    t[3] = at + 8;
    sync_code((uint32_t)(uintptr_t)t, 32);
    uint32_t was = layer_lock();
    ti_poke(at + 4, (uint32_t)(uintptr_t)fn);
    ti_poke(at, 0xe51ff004u);
    layer_unlock(was);
    return t;
}
