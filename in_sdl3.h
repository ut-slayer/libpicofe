#ifndef LIBPICOFE_IN_SDL3_H
#define LIBPICOFE_IN_SDL3_H

#include "input.h"
#include "in_sdl.h"

/*
 * Key code layout of the SDL3 input driver. All devices share one code
 * space, so a single defbinds table can carry keyboard and gamepad binds:
 *
 *   0 .. IN_SDL3_GP_BASE-1   keyboard, SDL_Scancode values
 *   IN_SDL3_GP_BASE + n      gamepad keys (buttons and virtual keys below)
 */
#define IN_SDL3_GP_BASE       512	/* == SDL_SCANCODE_COUNT */
/* b is a SDL_GamepadButton (< 32) */
#define IN_SDL3_GP_BUTTON(b)  (IN_SDL3_GP_BASE + (b))
/* analog triggers and stick directions reported as digital keys */
#define IN_SDL3_GP_LTRIGGER   (IN_SDL3_GP_BASE + 32)
#define IN_SDL3_GP_RTRIGGER   (IN_SDL3_GP_BASE + 33)
#define IN_SDL3_GP_LS_LEFT    (IN_SDL3_GP_BASE + 34)
#define IN_SDL3_GP_LS_RIGHT   (IN_SDL3_GP_BASE + 35)
#define IN_SDL3_GP_LS_UP      (IN_SDL3_GP_BASE + 36)
#define IN_SDL3_GP_LS_DOWN    (IN_SDL3_GP_BASE + 37)
#define IN_SDL3_GP_RS_LEFT    (IN_SDL3_GP_BASE + 38)
#define IN_SDL3_GP_RS_RIGHT   (IN_SDL3_GP_BASE + 39)
#define IN_SDL3_GP_RS_UP      (IN_SDL3_GP_BASE + 40)
#define IN_SDL3_GP_RS_DOWN    (IN_SDL3_GP_BASE + 41)
/* virtual key that is down while Back and Start are both held; while it
 * is down, Back and Start themselves are not reported to binds. Meant for
 * opening the emulator menu on devices without a Guide/Esc key. */
#define IN_SDL3_GP_BACK_START (IN_SDL3_GP_BASE + 42)
#define IN_SDL3_GP_KEYS       64
#define IN_SDL3_KEY_COUNT     (IN_SDL3_GP_BASE + IN_SDL3_GP_KEYS)

/* Returns non-zero (and clears the flag) if a gamepad was added or
 * removed since the last call. The frontend should then call in_probe()
 * at a safe point, i.e. not from within in_update*(). */
int in_sdl3_hotplug_pending(void);

/* Rumble the n-th probed gamepad (0 = first). Values as in
 * SDL_RumbleGamepad(); low = low frequency (large) motor.
 * Returns 0 on success, -1 if there is no such pad or no rumble. */
int in_sdl3_rumble(int pad, unsigned short low, unsigned short high,
	unsigned int duration_ms);
/* in_* device id of the n-th probed gamepad, or -1 */
int in_sdl3_gamepad_dev_id(int pad);

#endif /* LIBPICOFE_IN_SDL3_H */
