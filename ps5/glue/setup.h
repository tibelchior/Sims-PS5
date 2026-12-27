#ifndef SIMS_PS5_SETUP_H
#define SIMS_PS5_SETUP_H
#include <stddef.h>

/* First-start preparation, from the untouched game folder (no Vulkan here: setup_files.c also builds on a PC). */
typedef void (*setup_progress_fn)(const char *what, unsigned done, unsigned total);

/* Is there something to do? game: the folder the player filled; data: the writable folder. */
int setup_needed(const char *game, const char *data);
/* Removes the Steam wrapper from Sims.exe into data/game and copies the neighbourhoods into the player's folder, as
 * the game would on its first start. Returns 0, or -1 with a message in err. */
int setup_run(const char *game, const char *data, setup_progress_fn progress, char *err, size_t cap);
/* The program to load: data/game/Sims.exe if the setup wrote one, else the game folder's. */
void setup_exe_path(const char *game, const char *data, char *out, size_t cap);
#endif
