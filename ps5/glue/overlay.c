/* What the port draws over the game's picture, through the performance panel's present hook: the mouse pointer (the
 * console has none), the on-screen keyboard and the L3+R3 panel. The keyboard's look, layout and buttons are the ones
 * of the Motorhead port (Motorhead-Glide-PS5/shims/osk.cpp); here each key is typed into the game as it is chosen. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define PERF_PANEL_IMPLEMENTATION
#include "perf_panel.h"
#include "host.h"

extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
extern int w32_screen_w, w32_screen_h;

static int pointer_x = 960, pointer_y = 540;
void overlay_pointer(int x, int y) { __atomic_store_n(&pointer_x, x, __ATOMIC_RELAXED); __atomic_store_n(&pointer_y, y, __ATOMIC_RELAXED); }
int overlay_pad(int l3, int r3) { return pp_pad(l3, r3); }

/* ---- keyboard ---- */
static const char *const kLower[4] = {"1234567890", "qwertyuiop", "asdfghjkl_", "zxcvbnm.-!"};
static const char *const kUpper[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL_", "ZXCVBNM.-!"};
#define K_ROWS 4
#define K_COLS 10
#define K_COMMANDS 5 /* SHIFT, SPACE, DEL, OK, CANCEL */
static const char *const kCommandNames[K_COMMANDS] = {"SHIFT", "SPACE", "DEL", "OK", "CANCEL"};
static pthread_mutex_t osk_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { int active, upper, row, col; char text[32]; } kb;

int osk_active(void) { return __atomic_load_n(&kb.active, __ATOMIC_RELAXED); }
void osk_open(void)
{
    pthread_mutex_lock(&osk_mu);
    kb.row = kb.col = 0; kb.upper = 1; kb.text[0] = 0;
    __atomic_store_n(&kb.active, 1, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&osk_mu);
}
static int row_width(int row) { return row < K_ROWS ? K_COLS : K_COMMANDS; }
static void kb_move(int dx, int dy)
{
    const int rows = K_ROWS + 1;
    if (dy) {
        const int from = kb.row;
        kb.row = (kb.row + dy + rows) % rows;
        if (kb.row == K_ROWS) kb.col = kb.col * K_COMMANDS / K_COLS;
        else if (from == K_ROWS) { kb.col = kb.col * K_COLS / K_COMMANDS + 1; if (kb.col > K_COLS - 1) kb.col = K_COLS - 1; }
    }
    if (dx) kb.col = (kb.col + dx + row_width(kb.row)) % row_width(kb.row);
}
static void kb_type(char c)
{
    size_t n = strlen(kb.text);
    if (n >= 20) return;
    host_type_char(c);
    kb.text[n] = c; kb.text[n + 1] = 0;
    if (!n && kb.upper) kb.upper = 0;   /* a name starts with a capital, then goes on in lower case */
}
static void kb_erase(void)
{
    size_t n = strlen(kb.text);
    if (n) kb.text[n - 1] = 0;
    host_type_backspace();              /* also erases what the field held before */
}
static void kb_finish(int ok)
{
    __atomic_store_n(&kb.active, 0, __ATOMIC_RELAXED);
    if (ok) host_type_enter();
}
void osk_button(int b)
{
    pthread_mutex_lock(&osk_mu);
    if (kb.active) switch (b) {
        case OSK_UP: kb_move(0, -1); break;
        case OSK_DOWN: kb_move(0, 1); break;
        case OSK_LEFT: kb_move(-1, 0); break;
        case OSK_RIGHT: kb_move(1, 0); break;
        case OSK_DELETE: kb_erase(); break;
        case OSK_SPACE: kb_type(' '); break;
        case OSK_SHIFT: kb.upper = !kb.upper; break;
        case OSK_CANCEL: kb_finish(0); break;
        case OSK_OK: kb_finish(1); break;
        case OSK_SELECT:
            if (kb.row < K_ROWS) kb_type((kb.upper ? kUpper : kLower)[kb.row][kb.col]);
            else if (kb.col == 0) kb.upper = !kb.upper;
            else if (kb.col == 1) kb_type(' ');
            else if (kb.col == 2) kb_erase();
            else kb_finish(kb.col == 3);
            break;
    }
    pthread_mutex_unlock(&osk_mu);
}

/* 5 x 7 font (one byte per column, bit 0 on top), ASCII 32..126 */
static const uint8_t kFont[95][5] = {
    {0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,8,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0,5,3,0,0},
    {0,0x1C,0x22,0x41,0},{0,0x41,0x22,0x1C,0},{0x14,8,0x3E,8,0x14},{8,8,0x3E,8,8},{0,0x50,0x30,0,0},{8,8,8,8,8},{0,0x60,0x60,0,0},{0x20,0x10,8,4,2},
    {0x3E,0x51,0x49,0x45,0x3E},{0,0x42,0x7F,0x40,0},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{1,0x71,9,5,3},
    {0x36,0x49,0x49,0x49,0x36},{6,0x49,0x49,0x29,0x1E},{0,0x36,0x36,0,0},{0,0x56,0x36,0,0},{8,0x14,0x22,0x41,0},{0x14,0x14,0x14,0x14,0x14},{0,0x41,0x22,0x14,8},{2,1,0x51,9,6},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,9,9,9,1},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,8,8,8,0x7F},{0,0x41,0x7F,0x41,0},{0x20,0x40,0x41,0x3F,1},{0x7F,8,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},{0x7F,2,0x0C,2,0x7F},{0x7F,4,8,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,9,9,9,6},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,9,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{1,1,0x7F,1,1},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,8,0x14,0x63},{7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43},{0,0x7F,0x41,0x41,0},{2,4,8,0x10,0x20},{0,0x41,0x41,0x7F,0},{4,2,1,2,4},{0x40,0x40,0x40,0x40,0x40},
    {0,1,2,4,0},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{8,0x7E,9,1,2},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,8,4,4,0x78},{0,0x44,0x7D,0x40,0},{0x20,0x40,0x44,0x3D,0},{0x7F,0x10,0x28,0x44,0},{0,0x41,0x7F,0x40,0},{0x7C,4,0x18,4,0x78},{0x7C,8,4,4,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,8},{8,0x14,0x14,0x18,0x7C},{0x7C,8,4,4,8},{0x48,0x54,0x54,0x54,0x20},{4,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0,8,0x36,0x41,0},{0,0,0x7F,0,0},{0,0x41,0x36,8,0},{8,4,8,0x10,8}};

typedef struct { uint32_t *px; int w, h; } Canvas;
static void fill(Canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    for (int yy = y > 0 ? y : 0; yy < y + h && yy < c->h; ++yy)
        for (int xx = x > 0 ? x : 0; xx < x + w && xx < c->w; ++xx) c->px[(size_t)yy * c->w + xx] = 0xff000000u | rgb;
}
static void text(Canvas *c, int x, int y, const char *s, int scale, uint32_t rgb)
{
    for (; *s; ++s, x += 6 * scale) {
        if (*s < 32 || *s > 126) continue;
        for (int col = 0; col < 5; ++col)
            for (int r = 0; r < 7; ++r)
                if (kFont[*s - 32][col] >> r & 1) fill(c, x + col * scale, y + r * scale, scale, scale, rgb);
    }
}
static void centred(Canvas *c, int cx, int y, const char *s, int scale, uint32_t rgb) { text(c, cx - ((int)strlen(s) * 6 - 1) * scale / 2, y, s, scale, rgb); }
void overlay_fill(OverlayCanvas *c, int x, int y, int w, int h, uint32_t rgb) { Canvas k = {c->px, c->w, c->h}; fill(&k, x, y, w, h, rgb); }
void overlay_centred(OverlayCanvas *c, int cx, int y, const char *s, int scale, uint32_t rgb) { Canvas k = {c->px, c->w, c->h}; centred(&k, cx, y, s, scale, rgb); }

static void keyboard_size(uint32_t height, int *w, int *h)
{
    const int sc = height >= 900 ? 3 : 2, glyph = 8 * sc, cw = glyph * 12 / 5, ch = glyph * 19 / 10;
    *w = cw * K_COLS + glyph * 2 + 8;
    *h = ch * (K_ROWS + 5) + glyph + 8;
}
static void keyboard_draw(Canvas *c, uint32_t screen_h)
{
    const int sc = screen_h >= 900 ? 3 : 2, glyph = 8 * sc, cw = glyph * 12 / 5, ch = glyph * 19 / 10;
    const int panel_w = c->w - 8, x0 = 4, y0 = 4;
    fill(c, 0, 0, c->w, c->h, 0xFF6400);
    fill(c, x0, y0, panel_w, c->h - 8, 0x080838);
    char shown[40]; snprintf(shown, sizeof shown, "%s_", kb.text);
    fill(c, x0 + glyph, y0 + glyph / 3, panel_w - glyph * 2, ch * 19 / 20, 0x000018);
    text(c, x0 + glyph * 3 / 2, y0 + glyph * 3 / 4, shown, sc, 0xFFFFFF);
    const int grid_y = y0 + ch * 3 / 2;
    for (int row = 0; row < K_ROWS; ++row)
        for (int col = 0; col < K_COLS; ++col) {
            const int sel = kb.row == row && kb.col == col, x = x0 + glyph + col * cw, y = grid_y + row * ch;
            fill(c, x + 2, y + 2, cw - 4, ch - 4, sel ? 0xFFE060 : 0x181860);
            const char s[2] = {(kb.upper ? kUpper : kLower)[row][col], 0};
            centred(c, x + cw / 2, y + (ch - 7 * sc) / 2, s, sc, sel ? 0 : 0xFFFFFF);
        }
    const int cmd_y = grid_y + K_ROWS * ch + ch / 5, cmd_w = cw * K_COLS / K_COMMANDS;
    const int small = sc > 2 ? 2 : 1;
    for (int i = 0; i < K_COMMANDS; ++i) {
        const int sel = kb.row == K_ROWS && kb.col == i, x = x0 + glyph + i * cmd_w;
        fill(c, x + 2, cmd_y + 2, cmd_w - 4, ch - 4, sel ? 0xFFE060 : 0x602808);
        centred(c, x + cmd_w / 2, cmd_y + (ch - 7 * small) / 2, kCommandNames[i], small, sel ? 0 : 0xFFFFFF);
    }
    text(c, x0 + glyph, cmd_y + ch * 27 / 20, "X SELECT  SQUARE DELETE  TRIANGLE SPACE", small, 0xC8C8FF);
    text(c, x0 + glyph, cmd_y + ch * 27 / 20 + 11 * small, "L1 SHIFT  R1 OK  CIRCLE CANCEL", small, 0xC8C8FF);
}

/* ---- pointer: '#' black outline, 'o' white ---- */
static const char *const kArrow[] = {
    "#           ", "##          ", "#o#         ", "#oo#        ", "#ooo#       ", "#oooo#      ", "#ooooo#     ",
    "#oooooo#    ", "#ooooooo#   ", "#oooooooo#  ", "#ooooo##### ", "#oo#oo#     ", "#o# #oo#    ", "##  #oo#    ",
    "#    #oo#   ", "     #oo#   ", "      ##    "};
#define ARROW_W 12
#define ARROW_H 17

static pp_vk ours;
static void draw_overlay(pp_vk *p, VkCommandBuffer cb, unsigned slot, VkImage image, uint32_t width, uint32_t height)
{
    if (ours.device != p->device) { ours = *p; memset(ours.buffer, 0, sizeof ours.buffer); memset(ours.buffer_memory, 0, sizeof ours.buffer_memory); memset(ours.size, 0, sizeof ours.size); }
    if (slot >= PP_VK_SLOTS) return;
    int kw = 0, kh = 0;
    pthread_mutex_lock(&osk_mu);
    const int keys = kb.active;
    if (keys) keyboard_size(height, &kw, &kh);
    if (kw > (int)width) kw = (int)width;
    if (kh > (int)height) kh = (int)height;
    const int scale = height >= 2000 ? 4 : height >= 900 ? 2 : 1;
    const size_t key_bytes = (size_t)kw * kh * 4, arrow_bytes = (size_t)ARROW_W * ARROW_H * scale * scale * 4;
    if (!pp_vk_buffer(&ours, slot, (VkDeviceSize)(key_bytes + arrow_bytes))) { pthread_mutex_unlock(&osk_mu); return; }
    uint8_t *mem = ours.mapped[slot];
    if (keys) { Canvas c = {(uint32_t *)mem, kw, kh}; keyboard_draw(&c, height); }
    pthread_mutex_unlock(&osk_mu);

    VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.depth = 1;
    ours.barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, 0, 0, 0);
    if (keys) {                                   /* at the bottom, so the field being typed in stays in view */
        copy.imageOffset.x = ((int)width - kw) / 2;
        copy.imageOffset.y = (int)height - kh - (int)height / 40 > 0 ? (int)height - kh - (int)height / 40 : 0;
        copy.imageExtent.width = (uint32_t)kw;
        copy.imageExtent.height = (uint32_t)kh;
        ours.copy(cb, ours.buffer[slot], image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        ours.barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, 0, 0, 0);
    }
    /* the pointer: one copy per opaque run of each of its rows, so the picture shows around it */
    const int px = (int)((int64_t)__atomic_load_n(&pointer_x, __ATOMIC_RELAXED) * width / (w32_screen_w > 0 ? w32_screen_w : (int)width));
    const int py = (int)((int64_t)__atomic_load_n(&pointer_y, __ATOMIC_RELAXED) * height / (w32_screen_h > 0 ? w32_screen_h : (int)height));
    uint32_t *arrow = (uint32_t *)(mem + key_bytes);
    const int aw = ARROW_W * scale;
    for (int y = 0; y < ARROW_H * scale; y++)
        for (int x = 0; x < aw; x++) arrow[y * aw + x] = kArrow[y / scale][x / scale] == 'o' ? 0xffffffffu : 0xff000000u;
    static VkBufferImageCopy runs[ARROW_H * 4 * 4];
    int n = 0;
    for (int y = 0; y < ARROW_H * scale && py + y < (int)height; y++) {
        const char *row = kArrow[y / scale];
        for (int x = 0; x < ARROW_W;) {
            if (row[x] == ' ') { x++; continue; }
            int e = x; while (e < ARROW_W && row[e] != ' ') e++;
            const int left = px + x * scale;
            int w = (e - x) * scale;
            if (left + w > (int)width) w = (int)width - left;
            if (w > 0 && left >= 0 && py + y >= 0) {
                VkBufferImageCopy r = copy;
                r.bufferOffset = (VkDeviceSize)(key_bytes + (size_t)(y * aw + x * scale) * 4);
                r.bufferRowLength = (uint32_t)aw;
                r.imageOffset.x = left; r.imageOffset.y = py + y;
                r.imageExtent.width = (uint32_t)w; r.imageExtent.height = 1;
                runs[n++] = r;
            }
            x = e;
        }
    }
    if (n) ours.copy(cb, ours.buffer[slot], image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)n, runs);
}

void overlay_init(void)
{
    pp_hook_install((PFN_vkGetInstanceProcAddr)vk_icdGetInstanceProcAddr, 1);
    pp_set_overlay(draw_overlay);
}
void *overlay_vk_loader(void) { return (void *)pp_hook_lookup; }
