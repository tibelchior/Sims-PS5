#ifndef SIMS_PS5_HOST_H
#define SIMS_PS5_HOST_H
#include <stdint.h>
/* overlay.c: the pointer, the keyboard and the performance panel */
void overlay_init(void);                              /* installs the present hook */
void *overlay_vk_loader(void);                        /* the driver's vkGetInstanceProcAddr, hooked */
void overlay_pointer(int x, int y);                   /* in the game's screen pixels */
int overlay_pad(int l3, int r3);                      /* L3+R3: the panel */
int osk_active(void);
void osk_open(void);
void osk_button(int button);
enum { OSK_UP, OSK_DOWN, OSK_LEFT, OSK_RIGHT, OSK_SELECT, OSK_DELETE, OSK_SPACE, OSK_SHIFT, OSK_OK, OSK_CANCEL };
/* drawing by the CPU into 32-bit BGRA pixels, with the keyboard's 5 x 7 font */
typedef struct { uint32_t *px; int w, h; } OverlayCanvas;
void overlay_fill(OverlayCanvas *c, int x, int y, int w, int h, uint32_t rgb);
void overlay_centred(OverlayCanvas *c, int cx, int y, const char *s, int scale, uint32_t rgb);
/* setup_screen.c: the progress screen of the first start */
#ifdef VK_VERSION_1_0
int setup_screen_open(int (*make_surface)(VkInstance, VkSurfaceKHR *));
#endif
void setup_screen_draw(const char *what, const char *note, unsigned done, unsigned total);
void setup_screen_close(void);
/* iostats.c: the file calls since the last report */
void iostats_report(void);
/* main.c: what the keyboard types into the game */
void host_type_char(int c);
void host_type_backspace(void);
void host_type_enter(void);
#endif
