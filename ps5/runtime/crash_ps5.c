/* Crash logging on the console, in place of runtime/win32/crash.c (which needs Linux or macOS): everything goes to the
 * title's log, code addresses as offsets into the image (look them up in work/llvm-pie.elf with llvm-symbolizer). */
#include "w32.h"
#include <signal.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <pthread.h>
#include <string.h>

const char *w32_thunk_name(uint32_t index);

extern char __ehdr_start __attribute__((weak));
static __thread const char *thread_name = "?";

void w32_crash_init(const char *data_dir, const char *build) { (void)data_dir; fprintf(stderr, "[crash] build %s\n", build); }
/* What every game thread did last, for the watchdog (w32_stall_report). */
typedef struct { pthread_t thread; char name[24]; unsigned long calls; uint32_t import; int waiting; uint32_t object, ms; } Slot;
static Slot slots[64];
static int nslots;
static __thread Slot *mine;
static Slot *slot(void)
{
    if (!mine) {
        const int n = __atomic_fetch_add(&nslots, 1, __ATOMIC_RELAXED);
        if (n >= 64) return 0;
        slots[n].thread = pthread_self(); slots[n].import = ~0u;
        snprintf(slots[n].name, sizeof slots[n].name, "%s", thread_name);
        mine = &slots[n];
    }
    return mine;
}
void w32_crash_thread(const char *name) { thread_name = strdup(name); if (mine) snprintf(mine->name, sizeof mine->name, "%s", name); }
void w32_dbg_register(void) {}
void w32_crash_thread_at(uint32_t start) { fprintf(stderr, "[thread] new game thread at x86 %08x\n", start); thread_name = "game thread"; }
void w32_crash_wait_begin(int kind, uint32_t obj, uint32_t ms) { Slot *t = slot(); if (t) { t->object = obj; t->ms = ms; t->waiting = kind; } }
void w32_crash_wait_end(void) { if (mine) mine->waiting = 0; }
void w32_crash_record_call(uint32_t index) { Slot *t = slot(); if (t) { t->import = index; t->calls++; } }
void w32_crash_heartbeat(int which) { (void)which; }

/* where a thread is: runs on that thread; offsets are into the image (llvm-symbolizer on work/llvm-pie.elf) */
static void where(int sig, siginfo_t *si, void *uc_)
{
    (void)sig; (void)si;
    const ucontext_t *uc = uc_;
    const uintptr_t base = (uintptr_t)&__ehdr_start;
    uintptr_t rbp = uc->uc_mcontext.mc_rbp;
    const uintptr_t rsp = uc->uc_mcontext.mc_rsp;
    fprintf(stderr, "[stall]   '%s' at +%lx", mine ? mine->name : thread_name, (unsigned long)(uc->uc_mcontext.mc_rip - base));
    for (int k = 0; k < 16 && rbp >= rsp && rbp < rsp + (8u << 20) && !(rbp & 7); k++) {
        const uintptr_t *frame = (const uintptr_t *)rbp;
        if (!frame[1]) break;
        fprintf(stderr, " <- +%lx", (unsigned long)(frame[1] - base));
        if (frame[0] <= rbp) break;
        rbp = frame[0];
    }
    fprintf(stderr, "\n");
}
void w32_stall_report(void)
{
    static int armed;
    if (!armed) {
        struct sigaction sa; memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = where; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask);
        sigaction(SIGUSR1, &sa, 0);
        armed = 1;
    }
    const int n = __atomic_load_n(&nslots, __ATOMIC_RELAXED);
    for (int k = 0; k < n && k < 64; k++) {
        const Slot *t = &slots[k];
        fprintf(stderr, "[stall] thread %d '%s': %lu calls, last %s, waiting %d (object %08x, %u ms)\n", k, t->name, t->calls,
                t->import == ~0u ? "-" : w32_thunk_name(t->import), t->waiting, t->object, t->ms);
        const int rc = pthread_kill(t->thread, SIGUSR1);
        if (rc) fprintf(stderr, "[stall]   not signalled: %d\n", rc);
        usleep(50 * 1000);
    }
}
/* The last files the game looked for, printed with a crash (runtime/win32/files.c calls ps5_note_path). */
static struct { char win[200]; int mode; } paths[80];
static unsigned npaths;
void ps5_note_path(const char *win, const char *host, int mode)
{
    (void)host;
    const unsigned k = __atomic_fetch_add(&npaths, 1, __ATOMIC_RELAXED) % 80;
    snprintf(paths[k].win, sizeof paths[k].win, "%s", win);
    paths[k].mode = mode;
}
static void crash_context(Ctx *c)
{
    for (unsigned n = npaths < 80 ? npaths : 80, i = 0; i < n; i++) {
        const unsigned k = (npaths - n + i) % 80;
        fprintf(stderr, "[crash] file %s (mode %d)\n", paths[k].win, paths[k].mode);
    }
    if (!c || !G_MEM) return;
    int found = 0;   /* the game's call chain: return addresses on its stack */
    for (uint32_t a = c->esp; a < c->esp + 0x3000 && found < 40; a += 4) {
        const uint32_t v = rt_r32(G_MEM, a);
        if (v >= 0x401000 && v < 0x980000) { fprintf(stderr, "[crash] stack %08x: %08x\n", a, v); found++; }
    }
}

const char *w32_crash_last_path(void) { return 0; }
const char *w32_crash_report(const char *kind, const char *reason, Ctx *c, uint32_t guest_pc)
{
    fprintf(stderr, "[crash] %s: %s (thread '%s', x86 pc %08x)\n", kind, reason, thread_name, guest_pc);
    if (c) fprintf(stderr, "[crash] eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x\n",
                   c->eax, c->ebx, c->ecx, c->edx, c->esi, c->edi, c->ebp, c->esp);
    static int once;
    if (!once++) crash_context(c);
    fflush(stderr);
    return 0;
}
void rt_fault_hook(Ctx *c, uint32_t pc, const char *what) { w32_crash_report("fault", what, c, pc); }
void w32_crash_runtime_fault(Ctx *c, const char *what) { w32_crash_report("runtime fault", what, c, 0); }
void w32_crash_signal_from_seh(int sig, siginfo_t *si, void *uc_)
{
    const ucontext_t *uc = uc_;
    const uintptr_t image = (uintptr_t)&__ehdr_start;
    fprintf(stderr, "[crash] signal %d at %p in thread '%s', rip offset %lx\n", sig, si ? si->si_addr : NULL, thread_name,
            uc ? (unsigned long)((uintptr_t)uc->uc_mcontext.mc_rip - image) : 0ul);
    if (uc) {
        const uintptr_t *sp = (const uintptr_t *)uc->uc_mcontext.mc_rsp;
        for (int i = 0, shown = 0; i < 512 && shown < 32; i++)
            if (sp[i] >= image && sp[i] < image + 0x10000000ul) { fprintf(stderr, "[crash]   stack %lx\n", (unsigned long)(sp[i] - image)); shown++; }
    }
    fflush(stderr);
    signal(sig, SIG_DFL);
    raise(sig);
}
void w32_dbg_on_siginfo(void) {}   /* no Ctrl-T on the console */
