/* The console host of The Sims (in place of host/linux.c): screen, controller as mouse and keyboard, log.
 * The console mounts the title folder as /app0:
 *   /app0/game/     the game files, with Sims.exe already unwrapped (./build.sh package)
 *   /app0/fonts/    the Windows fonts the game names
 *   /app0/data/     settings.txt, the log (sims.log, previous run sims.prev.log), saves (drive_c/...)
 * If /app0/data cannot be written, /data/sims is used instead. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "host.h"
#include "setup.h"
#include "../runtime/guestmem.h"

extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
int sceSystemServiceLoadExec(const char *path, char *const argv[]);
int sceSystemServiceHideSplashScreen(void);
int sceUserServiceInitialize(const void *params);
int sceUserServiceGetInitialUser(int32_t *user_id);
int scePadInit(void);
int scePadOpen(int32_t user_id, int32_t port_type, int32_t index, const void *params);
int scePadGetHandle(int32_t user_id, int32_t port_type, int32_t index);
int scePadRead(int32_t handle, void *samples, int32_t capacity);
int sceKernelUsleep(uint32_t microseconds);

/* the runtime (runtime/win32) */
extern int w32_prepare(const char *, const char *, const char *, const char *);
extern uint32_t w32_run(char *, size_t);
extern void w32_registry_install(const char *);
extern void w32_post(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
extern uint32_t w32_window_tid(uint32_t);
extern void w32_set_cursor(int, int), w32_relative_cursor(int);
extern uint8_t w32_keys[256];
extern void w32_di_key(int, int), w32_di_mouse_button(int, int), w32_di_mouse_wheel(int);
extern void w32_crash_init(const char *, const char *);
extern int w32_screen_w, w32_screen_h, w32_screen_hz;
extern double w32_screen_scale;
extern void (*w32_host_window_created)(uint32_t, int, int, int, int, uint32_t);
extern void (*w32_host_window_changed)(uint32_t, int, int, int, int, int);
extern PFN_vkGetInstanceProcAddr (*w32_host_vk_loader)(void);
extern unsigned (*w32_host_vk_extensions)(const char **, unsigned);
extern int (*w32_host_vk_surface)(VkInstance, VkSurfaceKHR *);
extern void (*w32_host_vk_presented)(void);

static const char *data_dir = "/app0/data";
static uint32_t game_hwnd;
static unsigned long presented;
extern void w32_stall_report(void);
static volatile int game_running = 1;

extern void fc_flush_all(void);    /* file data still in memory (runtime/filecache.h) */
static void quit(int code)
{
    fc_flush_all();
    fprintf(stderr, "[sims] finished (%d), asking the system to close the title\n", code);
    fflush(NULL);
    usleep(300 * 1000);
    sceSystemServiceLoadExec("exit", NULL);
    usleep(1500 * 1000);
    _exit(code);
}
void __wrap_exit(int code) { quit(code); }
char *__wrap_getcwd(char *buf, size_t size)    /* the console's getcwd() jumps to a bad address */
{
    static const char cwd[] = "/app0/game";
    if (!buf) buf = malloc(sizeof cwd);
    else if (size < sizeof cwd) { errno = ERANGE; return NULL; }
    if (buf) memcpy(buf, cwd, sizeof cwd);
    return buf;
}

/* ---- screen ---- */
static int want_height = 1080;
static unsigned vk_extensions(const char **names, unsigned cap)
{
    fprintf(stderr, "[sims] vulkan: instance extensions asked for\n");
    if (cap < 2) return 0;
    names[0] = "VK_KHR_surface"; names[1] = "VK_KHR_display";
    return 2;
}
static PFN_vkGetInstanceProcAddr vk_loader(void) { fprintf(stderr, "[sims] vulkan: loading the driver\n"); return (PFN_vkGetInstanceProcAddr)overlay_vk_loader(); }
/* VK_KHR_display on the one display: the mode of the wanted size, else the largest */
static int vk_surface(VkInstance instance, VkSurfaceKHR *surface)
{
#define GET(name) PFN_##name name = (PFN_##name)vk_icdGetInstanceProcAddr(instance, #name)
    GET(vkEnumeratePhysicalDevices); GET(vkGetPhysicalDeviceDisplayPropertiesKHR); GET(vkGetDisplayModePropertiesKHR);
    GET(vkCreateDisplayPlaneSurfaceKHR);
    VkPhysicalDevice pd = VK_NULL_HANDLE; uint32_t n = 1;
    VkResult r = vkEnumeratePhysicalDevices(instance, &n, &pd);
    VkDisplayPropertiesKHR display; n = 1;
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &n, &display) < 0 || !n) return -1;
    VkDisplayModePropertiesKHR modes[32]; n = 32;
    if (vkGetDisplayModePropertiesKHR(pd, display.display, &n, modes) < 0 || !n) return -1;
    uint32_t best = 0; uint64_t score = 0;
    for (uint32_t i = 0; i < n; i++) {
        const VkDisplayModeParametersKHR *p = &modes[i].parameters;
        fprintf(stderr, "[sims] display mode %u: %ux%u %u mHz\n", i, p->visibleRegion.width, p->visibleRegion.height, p->refreshRate);
        const uint64_t s = ((int)p->visibleRegion.width == w32_screen_w && (int)p->visibleRegion.height == w32_screen_h ? (1ull << 60) : 0)
                         + (uint64_t)p->visibleRegion.width * p->visibleRegion.height * 1000 + p->refreshRate / 1000;
        if (s > score) { score = s; best = i; }
    }
    VkDisplaySurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
    ci.displayMode = modes[best].displayMode; ci.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; ci.globalAlpha = 1.0f;
    ci.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR; ci.imageExtent = modes[best].parameters.visibleRegion;
    r = vkCreateDisplayPlaneSurfaceKHR(instance, &ci, NULL, surface);
    fprintf(stderr, "[sims] display surface %ux%u: %d\n", ci.imageExtent.width, ci.imageExtent.height, (int)r);
    return r == VK_SUCCESS ? 0 : -1;
}
static void vk_presented(void)
{
    static int first = 1; static unsigned long frames; static time_t last;
    if (first) { first = 0; fprintf(stderr, "[sims] first frame; splash dismissed: %d\n", sceSystemServiceHideSplashScreen()); }
    ++frames;
    __atomic_add_fetch(&presented, 1, __ATOMIC_RELAXED);
    const time_t now = time(NULL);
    if (now - last >= 10) { if (last) fprintf(stderr, "[sims] %lu frames in %ld s, guest memory %u MiB\n", frames, (long)(now - last), ps5_guest_backed_mib()); if (last) iostats_report(); frames = 0; last = now; }
}

/* ---- input into the game (as host/linux.c posts it) ---- */
static void post(uint32_t msg, uint32_t wp, uint32_t lp) { if (game_hwnd) w32_post(w32_window_tid(game_hwnd), game_hwnd, msg, wp, lp); }
static uint32_t buttons;
static double cur_x, cur_y;
static uint32_t pos_lp(void) { return ((uint32_t)(int)cur_y << 16) | ((uint32_t)(int)cur_x & 65535); }
static void key(int vk, int scan, int ext, int down)
{
    w32_di_key(scan | (ext ? 0x80 : 0), down);
    const int prev = (w32_keys[vk] & 128) != 0;
    w32_keys[vk] = down ? (128 | ((w32_keys[vk] & 1) ^ 1)) : (w32_keys[vk] & 1);
    const uint32_t lp = 1u | ((uint32_t)scan << 16) | ((uint32_t)ext << 24) | ((uint32_t)prev << 30) | (down ? 0 : 0x80000000u);
    post(down ? 0x100 : 0x101, (uint32_t)vk, lp);
    if (down && (vk == 8 || vk == 9 || vk == 13 || vk == 32)) post(0x102, (uint32_t)vk, lp);
}
void host_type_char(int c) { const int vk = c >= 'a' && c <= 'z' ? c - 32 : (unsigned char)c; post(0x100, (uint32_t)vk, 1); post(0x102, (uint32_t)c, 1); post(0x101, (uint32_t)vk, 0xc0000001u); }
void host_type_backspace(void) { key(8, 0x0e, 0, 1); key(8, 0x0e, 0, 0); }
void host_type_enter(void) { key(13, 0x1c, 0, 1); key(13, 0x1c, 0, 0); }
static void mouse_button(int right, int down)
{
    const unsigned bit = right ? 2 : 1;
    if (down) buttons |= bit; else buttons &= ~bit;
    w32_keys[right ? 2 : 1] = down ? 128 : 0;
    w32_di_mouse_button(right ? 1 : 0, down);
    post(right ? (down ? 0x204 : 0x205) : (down ? 0x201 : 0x202), buttons, pos_lp());
}
static void wheel(int notches)
{
    w32_di_mouse_wheel(notches * 120);
    post(0x20a, ((uint32_t)(uint16_t)(int16_t)(notches * 120) << 16) | buttons, pos_lp());
}

/* ---- controller ---- */
typedef struct {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y, l2, r2;
    uint8_t reserved[66];
    int32_t connected;
    uint64_t timestamp_us;
    uint8_t extension[16];
    uint8_t connected_count;
    uint8_t remaining[15];
} Sample;
_Static_assert(sizeof(Sample) == 120, "the console's pad samples are 120 bytes");
enum { P_L3 = 0x2, P_R3 = 0x4, P_OPTIONS = 0x8, P_UP = 0x10, P_RIGHT = 0x20, P_DOWN = 0x40, P_LEFT = 0x80, P_L1 = 0x400,
       P_R1 = 0x800, P_TRIANGLE = 0x1000, P_CIRCLE = 0x2000, P_CROSS = 0x4000, P_SQUARE = 0x8000, P_TOUCHPAD = 0x100000 };
/* the triggers are folded into the button word so that they press and release like buttons */
enum { T_L2 = 1 << 25, T_R2 = 1 << 26 };

static double curve(int v)    /* -1..1 with a dead zone, finer near the middle */
{
    double f = (v - 128) / 127.0;
    const double dead = 0.14, a = fabs(f);
    if (a < dead) return 0;
    const double t = (a - dead) / (1 - dead);
    return (f < 0 ? -1 : 1) * (t > 1 ? 1 : t * t * 0.75 + t * 0.25);
}

/* The camera. The game moves its view one step for each arrow key message, and holding a key sends no more than the
 * first (Windows' auto-repeat would): so a held right stick repeats it here, faster the further it is pushed. */
enum { CAM_LEFT, CAM_UP, CAM_RIGHT, CAM_DOWN };
static const struct { int vk, scan; } arrows[4] = {{37, 0x4b}, {38, 0x48}, {39, 0x4d}, {40, 0x50}};
static void camera_step(int dir) { key(arrows[dir].vk, arrows[dir].scan, 1, 1); key(arrows[dir].vk, arrows[dir].scan, 1, 0); }
static void camera_stick(const Sample *s, double dt)
{
    static double due[4];
    const double x = curve(s->right_x), y = curve(s->right_y);
    const double push[4] = {-x, -y, x, y};
    for (int d = 0; d < 4; d++) {
        if (push[d] <= 0.05) { due[d] = 0; continue; }
        if (due[d] == 0) { camera_step(d); due[d] = 0.001; continue; }      /* at once, then 6 to 20 steps a second */
        due[d] += (6 + 14 * push[d]) * dt;
        if (due[d] >= 1) { camera_step(d); due[d] -= 1; }
    }
}
/* One finger moving on the touchpad drags the lot with it. The surface is 1920x1080 units; the finger's data starts at
 * byte 52 of a sample (as KI-PS5's touch_surface.h reads it): the count, 7 bytes, then x, y (16 bits each) and an id. */
static void camera_touch(const Sample *s)
{
    static int down, id, moving;
    static double from_x, from_y;
    const uint8_t *t = (const uint8_t *)s + 52, *f = t + 8;
    const int x = f[0] | f[1] << 8, y = f[2] | f[3] << 8;
    if (t[0] != 1 || (s->buttons & P_TOUCHPAD) || x >= 1920 || y >= 1080) { down = 0; return; }   /* a click opens the keyboard */
    if (!down || id != f[4]) { down = 1; id = f[4]; moving = 0; from_x = x; from_y = y; return; }
    double dx = x - from_x, dy = y - from_y;
    if (!moving) { if (fabs(dx) < 40 && fabs(dy) < 40) return; moving = 1; }
    const double step = 100;
    for (; dx >= step; dx -= step, from_x += step) camera_step(CAM_LEFT);
    for (; dx <= -step; dx += step, from_x -= step) camera_step(CAM_RIGHT);
    for (; dy >= step; dy -= step, from_y += step) camera_step(CAM_UP);
    for (; dy <= -step; dy += step, from_y -= step) camera_step(CAM_DOWN);
}

static void pad_frame(const Sample *s, double dt)
{
    static uint32_t held;
    static const Sample idle = {0, 128, 128, 128, 128, 0, 0, {0}, 0, 0, {0}, 0, {0}};
    if (!s->connected || (s->buttons & 0x80000000u)) s = &idle;
    uint32_t b = s->buttons;
    if (s->l2 > 80) b |= T_L2;
    if (s->r2 > 80) b |= T_R2;
    if (overlay_pad((b & P_L3) != 0, (b & P_R3) != 0)) b &= ~(uint32_t)(P_L3 | P_R3);
    const uint32_t down = b & ~held, up = held & ~b;

    /* the pointer: the left stick, faster the further it is pushed; R2 held slows it for small buttons */
    const double speed = w32_screen_h * 1.1;
    const double x = cur_x + curve(s->left_x) * speed * dt, y = cur_y + curve(s->left_y) * speed * dt;
    const double nx = x < 0 ? 0 : x > w32_screen_w - 1 ? w32_screen_w - 1 : x, ny = y < 0 ? 0 : y > w32_screen_h - 1 ? w32_screen_h - 1 : y;
    if ((int)nx != (int)cur_x || (int)ny != (int)cur_y) {
        cur_x = nx; cur_y = ny;
        w32_set_cursor((int)cur_x, (int)cur_y); overlay_pointer((int)cur_x, (int)cur_y);
        post(0x200, buttons, pos_lp());
    } else { cur_x = nx; cur_y = ny; }

    if (down & P_TOUCHPAD) { if (osk_active()) osk_button(OSK_CANCEL); else osk_open(); }
    if (osk_active()) {
        static const struct { uint32_t pad; int key; } map[] = {{P_UP, OSK_UP}, {P_DOWN, OSK_DOWN}, {P_LEFT, OSK_LEFT}, {P_RIGHT, OSK_RIGHT},
            {P_CROSS, OSK_SELECT}, {P_SQUARE, OSK_DELETE}, {P_TRIANGLE, OSK_SPACE}, {P_L1, OSK_SHIFT}, {P_R1, OSK_OK}, {P_CIRCLE, OSK_CANCEL}};
        for (unsigned i = 0; i < sizeof map / sizeof *map; i++) if (down & map[i].pad) osk_button(map[i].key);
        held = b;
        return;
    }
    if (down & P_CROSS) mouse_button(0, 1);
    if (up & P_CROSS) mouse_button(0, 0);
    camera_stick(s, dt);
    camera_touch(s);
    if (down & T_R2) wheel(1);                          /* zoom in */
    if (down & T_L2) wheel(-1);                         /* zoom out */

    /* the game's own keys: virtual key, set-1 scan code, extended */
    static const struct { uint32_t pad; int vk, scan, ext; } keys[] = {
        {P_CIRCLE, 27, 0x01, 0},                        /* Esc */
        {P_L1, 0xbc, 0x33, 0}, {P_R1, 0xbe, 0x34, 0},   /* , and . : turn the view */
        {P_SQUARE, 32, 0x39, 0},                        /* Space: the next Sim of the family */
        {P_UP, 33, 0x49, 1}, {P_DOWN, 34, 0x51, 1},     /* Page Up / Down: floor */
        {P_L3, 36, 0x47, 1},                            /* Home: walls */
        {P_OPTIONS, 0x73, 0x3e, 0},                     /* F4: options */
    };
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
        if (down & keys[i].pad) key(keys[i].vk, keys[i].scan, keys[i].ext, 1);
        if (up & keys[i].pad) key(keys[i].vk, keys[i].scan, keys[i].ext, 0);
    }
    /* D-pad left / right: game speed 1, 2, 3; R3: pause (P) */
    static int speed_no = 1;
    if (down & (P_LEFT | P_RIGHT)) {
        speed_no += (down & P_RIGHT) ? 1 : -1;
        if (speed_no < 1) speed_no = 1;
        if (speed_no > 3) speed_no = 3;
        key('0' + speed_no, 1 + speed_no, 0, 1); key('0' + speed_no, 1 + speed_no, 0, 0);
    }
    if (down & P_R3) { key('P', 0x19, 0, 1); key('P', 0x19, 0, 0); }
    /* Triangle: Live, Buy, Build (F1, F2, F3) */
    static int mode;
    if (down & P_TRIANGLE) {
        mode = (mode + 1) % 3;
        key(0x70 + mode, 0x3b + mode, 0, 1); key(0x70 + mode, 0x3b + mode, 0, 0);
    }
    held = b;
}

static void pad_loop(void)
{
    (void)sceUserServiceInitialize(NULL);
    if (scePadInit() < 0) fprintf(stderr, "[sims] scePadInit failed\n");
    int32_t handle = -1;
    static Sample samples[16];
    unsigned tick = 0;
    struct timespec last; clock_gettime(CLOCK_MONOTONIC, &last);
    for (; game_running; sceKernelUsleep(8000)) {
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        double dt = (now.tv_sec - last.tv_sec) + (now.tv_nsec - last.tv_nsec) / 1e9;
        last = now;
        if (dt > 0.05) dt = 0.05;
        if (handle < 0) {
            if (tick++ % 120) continue;
            int32_t user = -1;
            if (sceUserServiceGetInitialUser(&user) < 0) continue;
            handle = scePadOpen(user, 0, 0, NULL);
            if (handle < 0) handle = scePadGetHandle(user, 0, 0);
            if (handle >= 0) fprintf(stderr, "[sims] controller opened\n");
            continue;
        }
        const int count = scePadRead(handle, samples, 16);
        if (count > 0) pad_frame(&samples[count - 1], dt);
    }
}

/* ---- start ---- */
static void window_created(uint32_t w, int x, int y, int width, int height, uint32_t style)
{
    (void)x; (void)y; (void)width; (void)height; (void)style;
    if (!game_hwnd) { game_hwnd = w; post(0x1c, 1, 0); }
}
static void window_changed(uint32_t w, int x, int y, int width, int height, int visible) { (void)w; (void)x; (void)y; (void)width; (void)height; (void)visible; }
/* no new frame for a while: say what every thread is doing (a few times, at growing distances) */
static void *watchdog(void *arg)
{
    (void)arg;
    unsigned long last = 0; int still = 0, reports = 0;
    for (;;) {
        sleep(2);
        const unsigned long now = __atomic_load_n(&presented, __ATOMIC_RELAXED);
        if (now != last) { last = now; still = 0; reports = 0; continue; }
        if (++still != 5 && still != 10 && still != 30) continue;
        if (++reports > 3) continue;
        fprintf(stderr, "[stall] no new frame for %d s (%lu so far), guest memory %u MiB\n", still * 2, now, ps5_guest_backed_mib());
        w32_stall_report();
    }
    return NULL;
}
/* The first start: what setup_files.c does, with its progress on the screen. */
#define SETUP_NOTE "THIS IS DONE ONCE. PLEASE DO NOT CLOSE THE GAME."
static void setup_progress(const char *what, unsigned done, unsigned total) { setup_screen_draw(what, SETUP_NOTE, done, total); }
static void stop_with_message(const char *what, const char *note)    /* stays until the player closes the title */
{
    fprintf(stderr, "[setup] %s. %s\n", what, note);
    for (;;) { setup_screen_draw(what, note, 0, 0); usleep(200 * 1000); }
}
static void first_start(void)
{
    struct stat st;
    const int missing = stat("/app0/game/Sims.exe", &st) || stat("/app0/game/GameData", &st);
    if (!missing && !setup_needed("/app0/game", data_dir)) return;
    if (setup_screen_open(vk_surface)) fprintf(stderr, "[setup] no progress screen; continuing without it\n");
    if (missing) stop_with_message("THE GAME FILES ARE MISSING", "COPY THE SIMS LEGACY COLLECTION INTO THE GAME FOLDER OF THIS TITLE");
    char err[128] = "";
    const time_t start = time(NULL);
    if (setup_run("/app0/game", data_dir, setup_progress, err, sizeof err)) stop_with_message(err, "CLOSE THE GAME AND SEE DATA/SIMS.LOG");
    fprintf(stderr, "[setup] done in %ld s\n", (long)(time(NULL) - start));
    iostats_report();
    setup_screen_draw("STARTING THE GAME", "THE EXPANSION PACKS ARE SET UP ON THEIR OWN LOADING SCREENS NEXT", 0, 0);
    setup_screen_close();
}
static void *game_thread(void *arg)
{
    (void)arg;
    char msg[256];
    const uint32_t code = w32_run(msg, sizeof msg);
    fprintf(stderr, "[sims] game: %s\n", msg);
    game_running = 0;
    quit((int)code);
    return NULL;
}

static int writable(const char *dir)
{
    mkdir(dir, 0777);
    char probe[256]; snprintf(probe, sizeof probe, "%s/.write-test", dir);
    FILE *f = fopen(probe, "w");
    if (!f) return 0;
    fclose(f); remove(probe);
    return 1;
}
static void open_log(void)
{
    char log[256], prev[256];
    snprintf(log, sizeof log, "%s/sims.log", data_dir); snprintf(prev, sizeof prev, "%s/sims.prev.log", data_dir);
    rename(log, prev);
    if (!freopen(log, "a", stderr)) return;
    setvbuf(stderr, NULL, _IOLBF, 0);
    if (freopen(log, "a", stdout)) setvbuf(stdout, NULL, _IOLBF, 0);
}
/* data/settings.txt: NAME=value lines become environment variables (the runtime's switches and height=720|1080|2160) */
static void settings(void)
{
    char path[256], line[256];
    snprintf(path, sizeof path, "%s/settings.txt", data_dir);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        *eq = 0;
        fprintf(stderr, "[sims] setting %s=%s\n", line, eq + 1);
        if (!strcmp(line, "height")) want_height = atoi(eq + 1);
        else setenv(line, eq + 1, 1);
    }
    if (f) fclose(f);
}
static int stat_ok(const char *dir, const char *name)
{
    char path[512]; struct stat st;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return !stat(path, &st);
}
static void mkdirs(const char *path)
{
    char s[512]; snprintf(s, sizeof s, "%s", path);
    for (char *p = s + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(s, 0755); *p = '/'; }
    mkdir(s, 0755);
}

void ps5_files_init(void);
int __wrap_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!writable(data_dir)) { data_dir = "/data/sims"; mkdir(data_dir, 0777); }
    open_log();
    const time_t now = time(NULL);
    fprintf(stderr, "[sims] The Sims PS5 starting, %s", ctime(&now));
    ps5_files_init();
    struct stat st;
    for (const char *const *f = (const char *const[]){"/app0/game/Sims.exe", "/app0/game/gimex.dll", "/app0/fonts/comic.ttf", NULL}; *f; f++)
        fprintf(stderr, "[sims] %s %s\n", *f, stat(*f, &st) ? "MISSING" : "present");
    settings();
    fprintf(stderr, "[sims] data folder %s, saved games %s\n", data_dir,
            stat_ok(data_dir, "drive_c/Users/player/Saved Games/Electronic Arts/The Sims 25/UserData/Neighborhood.iff") ? "present" : "not there yet");
    if (want_height != 720 && want_height != 1440 && want_height != 2160) want_height = 1080;
    w32_screen_h = want_height; w32_screen_w = want_height * 16 / 9; w32_screen_hz = 60; w32_screen_scale = 1;
    char res[64]; snprintf(res, sizeof res, "%dx%d (16:9)", w32_screen_w, w32_screen_h);
    setenv("SIMS_GAME_RES", res, 0);
    setenv("W32_NOPROTECT", "1", 1);                    /* no guest page protection on the console */
    cur_x = w32_screen_w / 2; cur_y = w32_screen_h / 2;

    char drive[512], overlay[512];
    snprintf(drive, sizeof drive, "%s/drive_c", data_dir); snprintf(overlay, sizeof overlay, "%s/game", data_dir);
    mkdirs(drive); mkdirs(overlay);
    first_start();
    overlay_init();
    overlay_pointer((int)cur_x, (int)cur_y);
    w32_host_vk_loader = vk_loader; w32_host_vk_extensions = vk_extensions;
    w32_host_vk_surface = vk_surface; w32_host_vk_presented = vk_presented;
    w32_host_window_created = window_created; w32_host_window_changed = window_changed;
    w32_crash_init(data_dir, SIMS_BUILD);
    w32_registry_install(data_dir);
    w32_relative_cursor(0);
    char exe[600]; setup_exe_path("/app0/game", data_dir, exe, sizeof exe);
    if (w32_prepare(exe, "/app0/game", drive, overlay)) { fprintf(stderr, "[sims] the game could not be loaded\n"); quit(1); }
    w32_set_cursor((int)cur_x, (int)cur_y);

    pthread_attr_t attr; pthread_attr_init(&attr); pthread_attr_setstacksize(&attr, 128u << 20);
    pthread_t thread;
    if (pthread_create(&thread, &attr, game_thread, NULL)) { fprintf(stderr, "[sims] no game thread\n"); quit(1); }
    pthread_t dog;
    if (pthread_create(&dog, NULL, watchdog, NULL)) fprintf(stderr, "[sims] no watchdog\n");
    pad_loop();
    pthread_join(thread, NULL);
    quit(0);
    return 0;
}
