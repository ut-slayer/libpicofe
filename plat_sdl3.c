/*
 * SDL3 video backend, see plat_sdl3.h
 *
 * Based on plat_sdl.c, (C) Gražvydas "notaz" Ignotas, 2012
 *
 * This work is licensed under the terms of any of these licenses
 * (at your option):
 *  - GNU GPL, version 2 or later.
 *  - GNU LGPL, version 2.1 or later.
 *  - MAME license.
 * See the COPYING file in the top-level directory.
 */

#include <stdio.h>
#include <SDL3/SDL.h>

#include "menu.h"
#include "plat.h"
#include "plat_sdl3.h"

SDL_Window *plat_sdl3_window;
SDL_Renderer *plat_sdl3_renderer;
void (*plat_sdl3_quit_cb)(void);

static SDL_Texture *texture;
static int tex_w, tex_h;
static int cur_fullscreen = -1, cur_vsync = -1, cur_linear = 1;

static const char *vout_list[] = { "SDL3 Renderer", NULL };
static const char *hwfilter_list[] = { "linear", "nearest", NULL };

void plat_sdl3_set_fullscreen(int on)
{
	on = !!on;
	if (plat_sdl3_window == NULL || on == cur_fullscreen)
		return;

	if (on) {
		// NULL mode: borderless "desktop" fullscreen, no mode switch
		SDL_SetWindowFullscreenMode(plat_sdl3_window, NULL);
		SDL_HideCursor();
	}
	if (!SDL_SetWindowFullscreen(plat_sdl3_window, on))
		fprintf(stderr, "plat_sdl3: SDL_SetWindowFullscreen: %s\n",
			SDL_GetError());
	if (!on)
		SDL_ShowCursor();
	cur_fullscreen = on;
}

void plat_sdl3_set_vsync(int on)
{
	on = !!on;
	if (plat_sdl3_renderer == NULL || on == cur_vsync)
		return;
	if (!SDL_SetRenderVSync(plat_sdl3_renderer, on))
		fprintf(stderr, "plat_sdl3: SDL_SetRenderVSync(%d): %s\n",
			on, SDL_GetError());
	cur_vsync = on;
}

void plat_sdl3_set_filter(int linear)
{
	linear = !!linear;
	if (linear == cur_linear)
		return;
	cur_linear = linear;
	if (texture != NULL)
		SDL_SetTextureScaleMode(texture, linear ?
			SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
}

void plat_sdl3_get_output_size(int *w, int *h)
{
	*w = *h = 0;
	if (plat_sdl3_renderer == NULL ||
	    !SDL_GetCurrentRenderOutputSize(plat_sdl3_renderer, w, h)) {
		*w = g_menuscreen_w;
		*h = g_menuscreen_h;
	}
}

int plat_sdl3_present(const void *pixels, int w, int h, int pitch,
	const SDL_Rect *dst)
{
	SDL_FRect fdst;

	if (plat_sdl3_renderer == NULL || w <= 0 || h <= 0)
		return -1;

	if (texture == NULL || w != tex_w || h != tex_h) {
		if (texture != NULL)
			SDL_DestroyTexture(texture);
		texture = SDL_CreateTexture(plat_sdl3_renderer,
			SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, w, h);
		if (texture == NULL) {
			fprintf(stderr, "plat_sdl3: SDL_CreateTexture %dx%d: %s\n",
				w, h, SDL_GetError());
			tex_w = tex_h = 0;
			return -1;
		}
		SDL_SetTextureScaleMode(texture, cur_linear ?
			SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
		tex_w = w;
		tex_h = h;
	}

	SDL_UpdateTexture(texture, NULL, pixels, pitch);

	SDL_SetRenderDrawColor(plat_sdl3_renderer, 0, 0, 0, 255);
	SDL_RenderClear(plat_sdl3_renderer);
	if (dst != NULL) {
		fdst.x = dst->x;
		fdst.y = dst->y;
		fdst.w = dst->w;
		fdst.h = dst->h;
		SDL_RenderTexture(plat_sdl3_renderer, texture, NULL, &fdst);
	}
	else
		SDL_RenderTexture(plat_sdl3_renderer, texture, NULL, NULL);
	SDL_RenderPresent(plat_sdl3_renderer);

	return 0;
}

void plat_sdl3_event_handler(void *event_)
{
	SDL_Event *event = event_;

	switch (event->type) {
	case SDL_EVENT_QUIT:
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		if (plat_sdl3_quit_cb != NULL)
			plat_sdl3_quit_cb();
		break;
	default:
		// size changes are picked up at the next present
		break;
	}
}

int plat_sdl3_init(const char *title, int fullscreen)
{
	const SDL_DisplayMode *mode;
	SDL_WindowFlags flags;
	int dw = 0, dh = 0, ww, wh;

	if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return -1;
	}

	mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
	if (mode != NULL) {
		dw = mode->w;
		dh = mode->h;
		printf("plat_sdl3: %s, desktop %dx%d\n",
			SDL_GetCurrentVideoDriver(), dw, dh);
	}

	// menu is drawn at 640x480, or smaller on small screens
	g_menuscreen_w = 640;
	g_menuscreen_h = 480;
	if (dw >= 320 && g_menuscreen_w > dw)
		g_menuscreen_w = dw & ~3;
	if (dh >= 240 && g_menuscreen_h > dh)
		g_menuscreen_h = dh & ~1;
	g_menuscreen_pp = g_menuscreen_w;

	// initial windowed size: 2x if it fits
	ww = g_menuscreen_w;
	wh = g_menuscreen_h;
	if (dw >= ww * 2 + 64 && dh >= wh * 2 + 64)
		ww *= 2, wh *= 2;

	flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
	if (fullscreen)
		flags |= SDL_WINDOW_FULLSCREEN;
	plat_sdl3_window = SDL_CreateWindow(title, ww, wh, flags);
	if (plat_sdl3_window == NULL) {
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		goto fail;
	}
	cur_fullscreen = !!fullscreen;
	if (fullscreen)
		SDL_HideCursor();

	plat_sdl3_renderer = SDL_CreateRenderer(plat_sdl3_window, NULL);
	if (plat_sdl3_renderer == NULL) {
		fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
		goto fail;
	}
	printf("plat_sdl3: renderer: %s\n",
		SDL_GetRendererName(plat_sdl3_renderer));
	plat_sdl3_set_vsync(0);

	plat_target.vout_methods = vout_list;
	plat_target.vout_method = 0;
	plat_target.hwfilters = hwfilter_list;

	// show something right away, some compositors wait for a frame
	SDL_SetRenderDrawColor(plat_sdl3_renderer, 0, 0, 0, 255);
	SDL_RenderClear(plat_sdl3_renderer);
	SDL_RenderPresent(plat_sdl3_renderer);
	return 0;

fail:
	plat_sdl3_finish();
	return -1;
}

void plat_sdl3_finish(void)
{
	if (texture != NULL)
		SDL_DestroyTexture(texture);
	texture = NULL;
	tex_w = tex_h = 0;
	if (plat_sdl3_renderer != NULL)
		SDL_DestroyRenderer(plat_sdl3_renderer);
	plat_sdl3_renderer = NULL;
	if (plat_sdl3_window != NULL)
		SDL_DestroyWindow(plat_sdl3_window);
	plat_sdl3_window = NULL;
	cur_fullscreen = cur_vsync = -1;
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

