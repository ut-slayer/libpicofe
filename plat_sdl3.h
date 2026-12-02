#ifndef LIBPICOFE_PLAT_SDL3_H
#define LIBPICOFE_PLAT_SDL3_H

#include <SDL3/SDL.h>

/*
 * SDL3 video backend: a window (desktop fullscreen or windowed) and an
 * SDL_Renderer. The frontend draws into its own RGB565 buffers and hands
 * them to plat_sdl3_present(), which uploads them to a streaming texture
 * and lets the GPU scale them to the window.
 */

extern SDL_Window *plat_sdl3_window;
extern SDL_Renderer *plat_sdl3_renderer;
extern void (*plat_sdl3_quit_cb)(void);

/* Creates the window and renderer. Sets g_menuscreen_w/h/pp and
 * plat_target.vout_methods/hwfilters ("linear", "nearest"). */
int  plat_sdl3_init(const char *title, int fullscreen);
void plat_sdl3_finish(void);
/* handles quit requests; meant to be passed to in_sdl_init() */
void plat_sdl3_event_handler(void *event);

/* these only do work when the setting actually changes */
void plat_sdl3_set_fullscreen(int on);
void plat_sdl3_set_vsync(int on);
void plat_sdl3_set_filter(int linear);

/* current size of the render output, in pixels */
void plat_sdl3_get_output_size(int *w, int *h);

/* Upload an RGB565 image (pitch in bytes) and show it at dst (output
 * pixels, may extend past the output) on a black background, or stretched
 * over the whole output if dst is NULL. */
int  plat_sdl3_present(const void *pixels, int w, int h, int pitch,
	const SDL_Rect *dst);

#endif /* LIBPICOFE_PLAT_SDL3_H */
