# The console changes to the upstream runtime, applied once (patches/sims-ps5.patch is their diff).
import pathlib, sys
root = pathlib.Path(sys.argv[1])

def sub(name, old, new, count=1):
    p = root / name
    s = p.read_text()
    if s.count(old) != count:
        sys.exit(f"{name}: expected {count} of {old!r}, found {s.count(old)}")
    p.write_text(s.replace(old, new))

# fonts
sub("gdi32.c", "typedef CTFontRef HostFont;\n#else\n", "typedef CTFontRef HostFont;\n#elif defined(SIMS_PS5)\ntypedef struct FontFile *HostFont;\n#else\n")
sub("gdi32.c", "int ascent, descent, internal_leading, avg_w, max_w;", "int ascent, descent, internal_leading, avg_w, max_w;\n    float scale;")
sub("gdi32.c", "#else\n        FT_Done_Face(o->font);", "#elif !defined(SIMS_PS5)\n        FT_Done_Face(o->font);")
sub("gdi32.c", "#else\nstatic FT_Library ft_library;", "#elif defined(SIMS_PS5)\nstatic GObj *dc_font(GObj *d);\n#include \"font_ps5.h\"\n#else\nstatic FT_Library ft_library;")
sub("gdi32.c", "#else\nstatic double advance(", "#elif !defined(SIMS_PS5)\nstatic double advance(")
sub("gdi32.c", "#else\nstatic uint32_t rgb_from_colorref", "#elif !defined(SIMS_PS5)\nstatic uint32_t rgb_from_colorref")

# the guest window: reserved, committed where the game allocates
sub("loader.c", "    if (!G_MEM) {\n        void *p = mmap(0, 1ull << 32,", """#ifdef SIMS_PS5
    if (!G_MEM && !(G_MEM = ps5_guest_reserve())) return -1;
#endif
    if (!G_MEM) {
        void *p = mmap(0, 1ull << 32,""")
sub("loader.c", '#include "w32.h"\n', '#include "w32.h"\n#ifdef SIMS_PS5\n#include "guestmem.h"\n#endif\n')

sub("vm.c", '#include "platform.h"\n', """#include "platform.h"
#ifdef SIMS_PS5
#include "guestmem.h"
/* the console has no page protection here and no anonymous remapping: commit backs memory, the rest zeroes it */
#define mmap(at, len, ...) ps5_guest_zero((uint32_t)((uint8_t *)(at) - G_MEM), (len))
#define mprotect(at, len, prot) ((void)0)
#endif
""")
sub("vm.c", "    if (!w32_protect_memory || !n) return;\n", """#ifdef SIMS_PS5
    if (rw && n) ps5_guest_commit(a, n);
#endif
    if (!w32_protect_memory || !n) return;
""")

sub("files.c", '#include <sys/resource.h>\n', """#include <sys/resource.h>
#ifdef SIMS_PS5
#include <sys/mman.h>
#define lstat stat          /* lstat is refused for files in the title folder */
#endif
""")
sub("files.c", "        void *r = mmap(G_MEM + a, sz, PROT_READ | PROT_WRITE, MAP_FIXED | (wr ? MAP_SHARED : MAP_PRIVATE), m->fd, offlo);\n        if (r == MAP_FAILED)", """#ifdef SIMS_PS5
        /* no file mapping into the window: the view is a copy */
        ssize_t got = 0; size_t done = 0; (void)wr;
        while (done < sz && (got = pread(m->fd, G_MEM + a + done, sz - done, (off_t)offlo + (off_t)done)) > 0) done += (size_t)got;
        if (got < 0)
#else
        void *r = mmap(G_MEM + a, sz, PROT_READ | PROT_WRITE, MAP_FIXED | (wr ? MAP_SHARED : MAP_PRIVATE), m->fd, offlo);
        if (r == MAP_FAILED)
#endif
""")

sub("ext.c", "    mprotect(G_MEM + THUNK_BASE, MAX_THUNKS * 16, PROT_READ | PROT_WRITE);\n", """#ifndef SIMS_PS5
    mprotect(G_MEM + THUNK_BASE, MAX_THUNKS * 16, PROT_READ | PROT_WRITE);
#endif
""")

# guest faults
sub("seh.c", "#include <dlfcn.h>\n", """#ifdef SIMS_PS5
typedef struct { const char *dli_sname; void *dli_saddr, *dli_fbase; } Dl_info;
static int dladdr(const void *a, Dl_info *i) { (void)a; (void)i; return 0; }
#else
#include <dlfcn.h>
#endif
""")
sub("seh.c", '#if defined(__linux__) && defined(__x86_64__)\n        ucontext_t *u = uc;', """#ifdef SIMS_PS5
        ucontext_t *u = uc;
        uint32_t write = (u->uc_mcontext.mc_err >> 1) & 1;
        void *host_pc = (void *)u->uc_mcontext.mc_rip, *host_lr = 0;
#elif defined(__linux__) && defined(__x86_64__)
        ucontext_t *u = uc;""")
sub("seh.c", "            if (!ours && vm_page_state(ga) == 1) ours = 1;\n", """            if (!ours && vm_page_state(ga) == 1) ours = 1;
#ifdef SIMS_PS5
            ours = 1;           /* no symbols at run time: every fault inside the window goes to the game's handlers */
            { extern char __ehdr_start; fprintf(stderr, "recomp: %s of guest %08x, host code offset %lx\\n", write ? "write" : "read", ga, (unsigned long)((char *)host_pc - &__ehdr_start)); }
#endif
""")

sub("prof.c", "#ifdef __APPLE__\n    { uint64_t t = 0; pthread_threadid_np(NULL, &t);", """#ifdef SIMS_PS5
    buf[k].tid = (uint32_t)(uintptr_t)pthread_self();
#elif defined(__APPLE__)
    { uint64_t t = 0; pthread_threadid_np(NULL, &t);""")
sub("prof.c", "#if defined(__x86_64__)\n    buf[k].rip = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];", """#ifdef SIMS_PS5
    buf[k].rip = (uint64_t)uc->uc_mcontext.mc_rip;
#elif defined(__x86_64__)
    buf[k].rip = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];""")

# mapped GPU memory: placed inside the guest window, over a range that is reserved and not backed
sub("vulkan.c", "        uint32_t g = e->size < 0xc0000000ull ? vm_alloc(0, gsize, 0x3000, 4) : 0;\n", """#ifdef SIMS_PS5
        uint32_t g = e->size < 0xc0000000ull ? vm_alloc(0, gsize, di && di->placed ? 0x2000 : 0x3000, 4) : 0;
#else
        uint32_t g = e->size < 0xc0000000ull ? vm_alloc(0, gsize, 0x3000, 4) : 0;
#endif
""")
sub("vulkan.c", "        mmap(G_MEM + e->guest, e->gsize, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);   /* ours again */\n", """#ifdef SIMS_PS5
        ps5_guest_forget(e->guest, e->gsize);
#else
        mmap(G_MEM + e->guest, e->gsize, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);   /* ours again */
#endif
""")
sub("vulkan.c", '#include "vulkan_rt.h"\n', '#include "vulkan_rt.h"\n#ifdef SIMS_PS5\n#include "guestmem.h"\n#endif\n')

# the driver is linked in: nothing to load at run time
sub("vulkan.c", "        for (int k = 0; libs[k] && !gipa; k++) { void *h = dlopen(libs[k], RTLD_NOW | RTLD_LOCAL); if (h) gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, \"vkGetInstanceProcAddr\"); }\n", """#ifndef SIMS_PS5
        for (int k = 0; libs[k] && !gipa; k++) { void *h = dlopen(libs[k], RTLD_NOW | RTLD_LOCAL); if (h) gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr"); }
#else
        (void)libs;
#endif
""")

# build fixes for the console's headers; no router port mapping (the routing table is not readable by a title)
sub("portmap.c", "#include <net/route.h>\n", "#ifndef SIMS_PS5\n#include <net/route.h>\n#endif\n")
sub("portmap.c", "#ifdef __linux__\n    FILE *f = fopen(\"/proc/net/route\", \"r\");", "#ifdef SIMS_PS5\n    return 0;\n#elif defined(__linux__)\n    FILE *f = fopen(\"/proc/net/route\", \"r\");")
sub("net_ole.c", "#include <arpa/inet.h>\n", "#include <netinet/in.h>\n#include <arpa/inet.h>\n")
sub("prof.c", "#include <signal.h>\n", "#include <signal.h>\n#include <pthread.h>\n")
sub("dpnet.c", "#include <arpa/inet.h>\n", "#include <sys/socket.h>\n#include <netinet/in.h>\n#include <arpa/inet.h>\n")

# a safety net for memory used before the runtime allocated it
sub("seh.c", "    if (c && G_MEM && a >= G_MEM && a < G_MEM + (1ull << 32)) {\n", "#ifdef SIMS_PS5\n    if (G_MEM && a >= G_MEM && a < G_MEM + (1ull << 32) && ps5_guest_fault((uint32_t)(a - G_MEM))) return;\n#endif\n    if (c && G_MEM && a >= G_MEM && a < G_MEM + (1ull << 32)) {\n")
sub("seh.c", "static struct sigaction old_segv, old_bus;\n", "#ifdef SIMS_PS5\n#include \"guestmem.h\"\n#endif\nstatic struct sigaction old_segv, old_bus;\n")

# the first few hundred Vulkan results go to the log, to see how far start-up gets
sub("vulkan_rt.h", "#define VK_TRACE(name, r) do { if (vk_trace || ", "#ifdef SIMS_PS5\n#define VK_TRACE(name, r) do { static int shown_; if (vk_trace || shown_++ < 8 || ")
sub("vulkan_rt.h", "fprintf(stderr, \"vulkan: %s -> %d\\n\", name, (int32_t)(r)); } while (0)\n", "fprintf(stderr, \"vulkan: %s -> %d\\n\", name, (int32_t)(r)); } while (0)\n#else\n#define VK_TRACE(name, r) do { if (vk_trace || ((int32_t)(r) < 0 && (int32_t)(r) != -1000001004)) fprintf(stderr, \"vulkan: %s -> %d\\n\", name, (int32_t)(r)); } while (0)\n#endif\n")

# file handles cached in memory (ps5/runtime/filecache.h)
def each(path, old, new, count):
    p = pathlib.Path(sys.argv[1]) / path; s = p.read_text()
    assert s.count(old) == count, (path, old, s.count(old)); p.write_text(s.replace(old, new))
sub("files.c", "typedef struct File { int fd; char path[1024]; int is_dir; char win[520]; } File;   /* win: the name it was opened by */\n",
    """typedef struct File { int fd; char path[1024]; int is_dir; char win[520];   /* win: the name it was opened by */
#ifdef SIMS_PS5
    off_t pos, at; uint8_t *block; size_t len; uint64_t generation; int writable, failed; struct Held *held; int pinned; uint64_t used;
#endif
} File;
#ifdef SIMS_PS5
#include "filecache.h"
#endif
""")
# anything that looks files up by name sees what has been written
sub("files.c", "int w32_host_path(const char *win, char *out, size_t cap, int mode)\n{\n",
    "int w32_host_path(const char *win, char *out, size_t cap, int mode)\n{\n#ifdef SIMS_PS5\n    { void fc_flush_all(void); fc_flush_all(); }\n#endif\n")
sub("files.c", "    File *f = calloc(1, sizeof *f); f->fd = fd;",
    "#ifdef SIMS_PS5\n    if (of & (O_TRUNC | O_CREAT)) fc_changed();\n#endif\n    File *f = calloc(1, sizeof *f); f->fd = fd;\n#ifdef SIMS_PS5\n    f->writable = (of & O_ACCMODE) != O_RDONLY;\n#endif\n   ")
sub("files.c", "{ File *f = o->p; close(f->fd); free(f); }", """{ File *f = o->p;
#ifdef SIMS_PS5
        fc_close(f);
#endif
        close(f->fd); free(f); }""")
sub("files.c", "    ssize_t r = read(((File *)o->p)->fd, GP(buf), n);\n",
    "#ifdef SIMS_PS5\n    ssize_t r = fc_read(o->p, GP(buf), n);\n#else\n    ssize_t r = read(((File *)o->p)->fd, GP(buf), n);\n#endif\n")
sub("files.c", "    ssize_t r = write(((File *)o->p)->fd, GP(buf), n);\n",
    "#ifdef SIMS_PS5\n    ssize_t r = fc_write(o->p, GP(buf), n);\n#else\n    ssize_t r = write(((File *)o->p)->fd, GP(buf), n);\n#endif\n")
for var in ("off, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);\n",):
    each("files.c", "    off_t r = lseek(((File *)o->p)->fd, " + var,
         "#ifdef SIMS_PS5\n    off_t r = fc_seek(o->p, off, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);\n#else\n    off_t r = lseek(((File *)o->p)->fd, " + var + "#endif\n", 2)
# every other use of the descriptor writes the cache out first
each("files.c", "fstat(((File *)o->p)->fd, &st)", "fstat(FILE_FD((File *)o->p), &st)", 3)
sub("files.c", "m->fd = dup(((File *)o->p)->fd);", "m->fd = dup(FILE_FD((File *)o->p));")
sub("files.c", "ftruncate(f->fd, (off_t)", "ftruncate(FILE_FD(f), (off_t)")
sub("files.c", "return o ? ((File *)o->p)->fd : -1; }", "return o ? FILE_FD((File *)o->p) : -1; }")
sub("files.c", "#ifdef SIMS_PS5\n#include \"filecache.h\"\n#endif\n", "#ifdef SIMS_PS5\n#include \"filecache.h\"\n#define FILE_FD(f) fc_fd(f)\n#else\n#define FILE_FD(f) ((f)->fd)\n#endif\n")

# a writable mapping is a copy on the console: write it back when the view goes
sub("files.c", "typedef struct View { uint32_t addr, size; } View;", "typedef struct View { uint32_t addr, size; int fd; uint32_t off, len; } View;   /* fd - 1: to write back to */")
sub("files.c", "    if (nviews < 1024) { views[nviews].addr = a; views[nviews++].size = sz; }\n", """    if (nviews < 1024) {
        views[nviews].addr = a; views[nviews].size = sz; views[nviews].fd = 0;
#ifdef SIMS_PS5
        if (m->fd >= 0 && (access & 2) && m->writable) {
            views[nviews].fd = dup(m->fd) + 1; views[nviews].off = offlo;
            views[nviews].len = n;
        }
#endif
        nviews++;
    }
""")
sub("files.c", "        msync(G_MEM + a, views[k].size, MS_ASYNC);\n", """#ifdef SIMS_PS5
        if (views[k].fd) {
            if (pwrite(views[k].fd - 1, G_MEM + a, views[k].len, views[k].off) != (ssize_t)views[k].len) fprintf(stderr, "[files] a mapped file was not written back\\n");
            close(views[k].fd - 1); fc_changed();
        }
#else
        msync(G_MEM + a, views[k].size, MS_ASYNC);
#endif
""")

# the files the game asks for, for the crash report
sub("files.c", "int w32_host_path(const char *win, char *out, size_t cap, int mode)\n{\n#ifdef SIMS_PS5\n    { void fc_flush_all(void); fc_flush_all(); }\n#endif\n    return host_path(win, out, cap, mode, w32_game_overlay, w32_game_layer);\n",
    """int w32_host_path(const char *win, char *out, size_t cap, int mode)
{
#ifdef SIMS_PS5
    const int found = host_path(win, out, cap, mode, w32_game_overlay, w32_game_layer);
    { void fc_flush_path(const char *); void ps5_note_path(const char *, const char *, int); if (!found) { fc_flush_path(out); ps5_note_path(win, out, mode); } }
    return found;
#endif
    return host_path(win, out, cap, mode, w32_game_overlay, w32_game_layer);
""")

# names in the game folder are read once
sub("files.c", "/* find `name` in host directory `dir` ignoring case; writes the real name */\n",
    "#ifdef SIMS_PS5\n#include \"dircache.h\"\n#endif\n/* find `name` in host directory `dir` ignoring case; writes the real name */\n")
sub("files.c", "    char p[2048]; struct stat st;\n    snprintf(p, sizeof p, \"%s/%s\", dir, name);\n    if (!lstat(p, &st))",
    "    char p[2048]; struct stat st;\n#ifdef SIMS_PS5\n    { const int hit = dc_lookup(dir, name, out, cap); if (hit >= 0) return hit; }\n#endif\n    snprintf(p, sizeof p, \"%s/%s\", dir, name);\n    if (!lstat(p, &st))")

# files held in memory: told of each open, asked for sizes, written out by the folder when one is listed
sub("files.c", "    w32_set_last_error(c, (exists && (disp == 2 || disp == 4)) ? 183 : 0);\n    uint32_t h = h_new(H_FILE, f);\n",
    "    w32_set_last_error(c, (exists && (disp == 2 || disp == 4)) ? 183 : 0);\n#ifdef SIMS_PS5\n    fc_opened(f, of & O_TRUNC);\n#endif\n    uint32_t h = h_new(H_FILE, f);\n")
each("files.c", "fstat(FILE_FD((File *)o->p), &st)", "FILE_STAT((File *)o->p, &st)", 3)
sub("files.c", "#define FILE_FD(f) fc_fd(f)\n", "#define FILE_FD(f) fc_fd(f)\n#define FILE_STAT(f, st) fc_stat(f, st)\n")
sub("files.c", "#define FILE_FD(f) ((f)->fd)\n", "#define FILE_FD(f) ((f)->fd)\n#define FILE_STAT(f, st) fstat((f)->fd, st)\n")
sub("files.c", "    char dirs[3][2048]; int nd = w32_host_dirs(dirwin, dirs);\n",
    "    char dirs[3][2048]; int nd = w32_host_dirs(dirwin, dirs);\n#ifdef SIMS_PS5\n    for (int di = 0; di < nd; di++) fc_flush_dir(dirs[di]);\n#endif\n")

# the random name generator (townies of the expansion packs): on the console its list of first names (STR# 0xa5/0xa6 of
# GameData/Live.iff) has come up empty, and the game divides by its length. Say why, load it again, never divide by 0.
sub("hooks.c", "void rt_hook(Ctx *c, uint32_t addr)\n{\n", """#ifdef SIMS_PS5
#include <errno.h>
#include <sys/stat.h>
#include <string.h>
void f_0046a760(Ctx *c);                 /* loads a string set: (chunk id, file name, set, 0), caller pops */
static int sims_names(Ctx *c, uint32_t addr)
{
    static unsigned said;
    if (addr == 0x0046a7f7u || addr == 0x0046a80fu) {   /* after opening the file, after reading the strings */
        const int err = errno;
        if (c->eax && said < 24 && ++said) fprintf(stderr, "[names] string set %x: %s failed (%08x, errno %d)\\n", rt_r32(G_MEM, c->ebp + 8),
                                                   addr == 0x0046a7f7u ? "opening the file" : "reading the strings", c->eax, err);
        return 1;
    }
    if (addr == 0x00546189u) {                          /* the first names are loaded, or not */
        const uint32_t set = c->ebp - 0xb4, id = rt_r32(G_MEM, c->ebp - 0xb8) ? 0xa6u : 0xa5u;
        for (int again = 1; again <= 8 && rt_r32(G_MEM, set + 0x64) == rt_r32(G_MEM, set + 0x60); again++) {
            fprintf(stderr, "[names] list %x is empty (language %d): loading it again (%d)\\n", id, G_MEM[set + 0x5d], again);
            const uint32_t args[4] = { id, 0x00987688u, set, 0 };
            for (int k = 3; k >= 0; k--) { c->esp -= 4; rt_w32(G_MEM, c->esp, args[k]); }
            c->esp -= 4; rt_w32(G_MEM, c->esp, 0x00546186u);
            f_0046a760(c);
            c->esp += 16;
        }
        return 1;
    }
    if (addr == 0x005461b5u) {                          /* div ecx: the number of names */
        if (!c->ecx) { fprintf(stderr, "[names] still no names: this one is left unnamed\\n"); c->ecx = 1; }
        return 1;
    }
    return 0;
}
#endif
void rt_hook(Ctx *c, uint32_t addr)
{
#ifdef SIMS_PS5
    if (sims_names(c, addr)) return;
#endif
""")
sub("../../tools/lift.py", "            res = find_default_resolution(L)\n", """            # the random name generator of Steam build's Sims.exe (runtime/win32/hooks.c sims_names)
            for va, what in ((0x46a7f7, 'open'), (0x46a80f, 'read'), (0x546189, 'load'), (0x5461b5, 'count')):
                L.hooks[va] = 'random names: ' + what
            res = find_default_resolution(L)
""")

# when the names file will not open on the console: what the game asked for, what it got, and what was open
sub("core.c", "uint32_t h_new(int type, void *p)\n{\n", """void ps5_handle_state(void)
{
    int n[32] = {0}, used = 0;
    for (int k = 1; k < MAXH; k++) if (htab[k].type != H_FREE) { used++; n[htab[k].type & 31]++; }
    fprintf(stderr, "[diag] handles: %d of %d used; files %d, finds %d, mappings %d, threads %d, events %d\\n", used, MAXH, n[H_FILE & 31],
            n[H_FIND & 31], n[H_MAPPING & 31], n[H_THREAD & 31], n[H_EVENT & 31]);
}
uint32_t h_new(int type, void *p)
{
""")
sub("files.c", "IMPL(kernel32, CreateFileA)\n{\n", """#ifdef SIMS_PS5
/* the last CreateFileA calls and what they returned (hooks.c prints them when a file that must open does not) */
static struct { char win[120], host[140]; uint32_t disp, access, handle; int err; } asked[40];
static unsigned nasked;
static void ps5_asked(const char *win, const char *host, uint32_t disp, uint32_t access, uint32_t handle, int err)
{
    const unsigned k = __atomic_fetch_add(&nasked, 1, __ATOMIC_RELAXED) % 40;
    const size_t n = strlen(win), m = strlen(host);
    snprintf(asked[k].win, sizeof asked[k].win, "%s", n < sizeof asked[k].win ? win : win + n - (sizeof asked[k].win - 1));
    snprintf(asked[k].host, sizeof asked[k].host, "%s", m < sizeof asked[k].host ? host : host + m - (sizeof asked[k].host - 1));
    asked[k].disp = disp; asked[k].access = access; asked[k].handle = handle; asked[k].err = err;
}
void ps5_asked_print(void)
{
    const unsigned n = nasked;
    for (unsigned k = n > 40 ? n - 40 : 0; k < n; k++)
        fprintf(stderr, "[diag] CreateFile %s -> %s | access %08x disp %u | handle %x errno %d\\n", asked[k % 40].win, asked[k % 40].host,
                asked[k % 40].access, asked[k % 40].disp, asked[k % 40].handle, asked[k % 40].err);
    fprintf(stderr, "[diag] current folder \\"%s\\", game folder \\"%s\\"\\n", w32_cwd, w32_game_dir);
}
#define ASKED(h, e) ps5_asked(GS(ARG(0)), p, disp, access, h, e)
#else
#define ASKED(h, e) (void)0
#endif
IMPL(kernel32, CreateFileA)
{
""")
sub("files.c", "if (host(c, ARG(0), p, writes)) RET(0xffffffffu, 7);", "p[0] = 0;\n    if (host(c, ARG(0), p, writes)) { ASKED(0, -1); RET(0xffffffffu, 7); }")
sub("files.c", "case 3: if (!exists) { ", "case 3: if (!exists) { ASKED(0, errno); ")
sub("files.c", "if (fd < 0) { w32_set_last_error(c, errno == ENOENT ? 3 : 5);", "if (fd < 0) { ASKED(0, errno); w32_set_last_error(c, errno == ENOENT ? 3 : 5);")
sub("files.c", "    uint32_t h = h_new(H_FILE, f);\n", """    uint32_t h = h_new(H_FILE, f);
    ASKED(h, 0);
#ifdef SIMS_PS5
    if (!h) { fprintf(stderr, "[fs] no free handle for %s\\n", f->path); }
#endif
""")
sub("hooks.c", "static int sims_names(Ctx *c, uint32_t addr)\n{\n    static unsigned said;\n", """void ps5_file_state(void); void ps5_handle_state(void); void ps5_asked_print(void); int ps5_descriptors(void);
unsigned ps5_guest_backed_mib(void);
static const char *guest_text(uint32_t p) { return p > 0x10000u ? (const char *)(G_MEM + p) : "(none)"; }
static void names_diag(Ctx *c)
{
    static int done;
    if (done >= 2) return;
    done++;
    fprintf(stderr, "[diag] ---- report %d: guest memory %u MiB, thread block %08x, esp %08x\\n", done, ps5_guest_backed_mib(), c->fs_base, c->esp);
    ps5_asked_print();
    ps5_handle_state();
    ps5_file_state();
    char host[2048]; struct stat st;
    const int r = w32_host_path("./GameData/live.iff", host, sizeof host, 0);
    errno = 0;
    const int s = r ? -1 : stat(host, &st);
    fprintf(stderr, "[diag] ./GameData/live.iff resolves (%d) to %s: stat %d errno %d size %lld\\n", r, r ? "" : host, s, errno, s ? -1ll : (long long)st.st_size);
    fprintf(stderr, "[diag] ---- end of report\\n");
}
/* the game's own open (0x5ac9f0) asks several file providers in turn; one saying no is normal. What each said of the
 * names files is kept, and reported only when the whole open fails. */
static struct { uint32_t open_fn; int code; } said_by[8];
static unsigned nsaid_by;
static char tried[200];
static void open_step(Ctx *c)                 /* after one provider's open */
{
    const char *path = guest_text(rt_r32(G_MEM, c->ebp - 0x11c));
    if (!strcasestr(path, "live.iff") && !strcasestr(path, "uitext.iff")) return;
    snprintf(tried, sizeof tried, "%s", path);
    const unsigned k = nsaid_by++ % 8;
    said_by[k].open_fn = rt_r32(G_MEM, rt_r32(G_MEM, c->esi) + 0xc);
    said_by[k].code = (int)c->eax;
}
static void open_end(Ctx *c)                  /* what the whole open answers */
{
    static unsigned reported;
    if (c->eax && *tried && reported < 12) {
        reported++;
        fprintf(stderr, "[names] the game cannot open %s: code %d; %d files open\\n", tried, (int)c->eax, ps5_descriptors());
        for (unsigned k = nsaid_by > 8 ? nsaid_by - 8 : 0; k < nsaid_by; k++)
            fprintf(stderr, "[names]   provider open %08x said %d\\n", said_by[k % 8].open_fn, said_by[k % 8].code);
        names_diag(c);
    }
    *tried = 0; nsaid_by = 0;
}
static int sims_names(Ctx *c, uint32_t addr)
{
    static unsigned said;
    if (addr == 0x005acb5au) { open_step(c); return 1; }
    if (addr == 0x005acbbdu) { open_end(c); return 1; }
""")
# the first failure that gets as far as the names reports too
sub("hooks.c", "addr == 0x0046a7f7u ? \"opening the file\" : \"reading the strings\", c->eax, err);\n", """addr == 0x0046a7f7u ? "opening the file" : "reading the strings", c->eax, err);
        if (c->eax) names_diag(c);
""")
sub("../../tools/lift.py", "(0x5461b5, 'count')):", "(0x5461b5, 'count'), (0x5acb5a, 'the provider\\'s answer'), (0x5acbbd, 'the open\\'s answer')):")
