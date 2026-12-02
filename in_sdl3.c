/*
 * SDL3 input driver: keyboard (scancodes) and SDL_Gamepad devices.
 *
 * Based on in_sdl.c, (C) Gražvydas "notaz" Ignotas, 2012
 *
 * This work is licensed under the terms of any of these licenses
 * (at your option):
 *  - GNU GPL, version 2 or later.
 *  - GNU LGPL, version 2.1 or later.
 *  - MAME license.
 * See the COPYING file in the top-level directory.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <SDL3/SDL.h>
#include "input.h"
#include "in_sdl3.h"

#define IN_SDL_PREFIX "sdl:"
#define MAX_PADS 8

/* analog -> digital thresholds */
#define STICK_THRESHOLD   16384
#define TRIGGER_THRESHOLD 8192

/* should be machine word for best performace */
typedef unsigned long keybits_t;
#define KEYBITS_WORD_BITS (sizeof(keybits_t) * 8)
#define KEYBITS_WORDS \
	((IN_SDL3_KEY_COUNT + KEYBITS_WORD_BITS - 1) / KEYBITS_WORD_BITS)

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof(x[0]))
#endif

struct in_sdl_state {
	const in_drv_t *drv;
	SDL_Gamepad *gamepad;		/* NULL for the keyboard device */
	int pad_index;
	char name[240];			/* as registered with in_register() */
	unsigned int abs_to_udlr:1;
	unsigned int redraw:1;
	keybits_t keystate[KEYBITS_WORDS];
	/* gamepads: state already returned by update_keycode() */
	keybits_t reported[KEYBITS_WORDS];
	/* emulator keys should always be processed immediately lest one is lost */
	keybits_t emu_keys[KEYBITS_WORDS];
	/* mouse, keyboard device only */
	float mouse_x, mouse_y, mouse_xrel, mouse_yrel;
	int mouse_w, mouse_h;
	unsigned int mouse_buttons;
};

static void (*ext_event_handler)(void *event);
static struct in_sdl_state *pads[MAX_PADS];
static int hotplug_pending;

static const char *key_names[IN_SDL3_KEY_COUNT];
static char kbd_name_buf[IN_SDL3_GP_BASE][32];

static void names_init(void)
{
	static const char * const face[4] = { "south", "east", "west", "north" };
	static const char * const virt[] = {
		[IN_SDL3_GP_LTRIGGER - IN_SDL3_GP_BASE]   = "lefttrigger",
		[IN_SDL3_GP_RTRIGGER - IN_SDL3_GP_BASE]   = "righttrigger",
		[IN_SDL3_GP_LS_LEFT - IN_SDL3_GP_BASE]    = "leftx-",
		[IN_SDL3_GP_LS_RIGHT - IN_SDL3_GP_BASE]   = "leftx+",
		[IN_SDL3_GP_LS_UP - IN_SDL3_GP_BASE]      = "lefty-",
		[IN_SDL3_GP_LS_DOWN - IN_SDL3_GP_BASE]    = "lefty+",
		[IN_SDL3_GP_RS_LEFT - IN_SDL3_GP_BASE]    = "rightx-",
		[IN_SDL3_GP_RS_RIGHT - IN_SDL3_GP_BASE]   = "rightx+",
		[IN_SDL3_GP_RS_UP - IN_SDL3_GP_BASE]      = "righty-",
		[IN_SDL3_GP_RS_DOWN - IN_SDL3_GP_BASE]    = "righty+",
		[IN_SDL3_GP_BACK_START - IN_SDL3_GP_BASE] = "back+start",
	};
	static int done;
	const char *n;
	int i, j;

	if (done)
		return;
	done = 1;

	/* keyboard: SDL scancode names, lowercased like the SDL 1.2 ones */
	for (i = 1; i < IN_SDL3_GP_BASE; i++) {
		n = SDL_GetScancodeName((SDL_Scancode)i);
		if (n == NULL || n[0] == 0)
			continue;
		for (j = 0; n[j] && j < (int)sizeof(kbd_name_buf[0]) - 1; j++)
			kbd_name_buf[i][j] = tolower((unsigned char)n[j]);
		kbd_name_buf[i][j] = 0;
		key_names[i] = kbd_name_buf[i];
	}

	/* gamepad: face buttons by position (SDL3 is positional), the rest
	 * with the SDL mapping string names; none of these clash with the
	 * keyboard names above */
	for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && i < 32; i++) {
		if (i < 4)
			n = face[i];
		else
			n = SDL_GetGamepadStringForButton((SDL_GamepadButton)i);
		if (n != NULL && n[0] != 0)
			key_names[IN_SDL3_GP_BUTTON(i)] = n;
	}
	for (i = 32; i < (int)ARRAY_SIZE(virt); i++)
		if (virt[i] != NULL)
			key_names[IN_SDL3_GP_BASE + i] = virt[i];
}

static void update_keystate(keybits_t *keystate, int sym, int is_down)
{
	keybits_t *ks_word, mask;

	mask = 1;
	mask <<= sym & (KEYBITS_WORD_BITS - 1);
	ks_word = keystate + sym / KEYBITS_WORD_BITS;
	if (is_down)
		*ks_word |= mask;
	else
		*ks_word &= ~mask;
}

static int get_keystate(const keybits_t *keystate, int sym)
{
	keybits_t mask;

	mask = 1;
	mask <<= sym & (KEYBITS_WORD_BITS - 1);
	return !!(keystate[sym / KEYBITS_WORD_BITS] & mask);
}

static struct in_sdl_state *state_alloc(const in_drv_t *drv,
	SDL_Gamepad *gamepad, int pad_index)
{
	struct in_sdl_state *state;

	state = calloc(1, sizeof(*state));
	if (state == NULL) {
		fprintf(stderr, "in_sdl3: OOM\n");
		return NULL;
	}
	state->drv = drv;
	state->gamepad = gamepad;
	state->pad_index = pad_index;
	state->abs_to_udlr = gamepad != NULL;
	return state;
}

static void in_sdl3_probe(const in_drv_t *drv)
{
	struct in_sdl_state *state;
	SDL_JoystickID *ids;
	int i, j, count = 0, pad_count = 0;

	names_init();

	if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
		fprintf(stderr, "in_sdl3: SDL_INIT_GAMEPAD: %s\n", SDL_GetError());

	if ((state = state_alloc(drv, NULL, -1)) == NULL)
		return;
	in_register(IN_SDL_PREFIX "keys", -1, state, IN_SDL3_KEY_COUNT,
		key_names, 0);

	memset(pads, 0, sizeof(pads));
	hotplug_pending = 0;

	ids = SDL_GetGamepads(&count);
	for (i = 0; ids != NULL && i < count && pad_count < MAX_PADS; i++) {
		SDL_Gamepad *gp = SDL_OpenGamepad(ids[i]);
		const char *gname;
		int dupes = 0;

		if (gp == NULL) {
			fprintf(stderr, "in_sdl3: SDL_OpenGamepad: %s\n",
				SDL_GetError());
			continue;
		}
		if ((state = state_alloc(drv, gp, pad_count)) == NULL) {
			SDL_CloseGamepad(gp);
			break;
		}

		gname = SDL_GetGamepadName(gp);
		if (gname == NULL)
			gname = "gamepad";
		/* make identical pads unique, the same way in_register()
		 * would, but in a way we can predict */
		for (j = 0; j < pad_count; j++) {
			const char *o = SDL_GetGamepadName(pads[j]->gamepad);
			if (o != NULL && strcmp(o, gname) == 0)
				dupes++;
		}
		if (dupes)
			snprintf(state->name, sizeof(state->name),
				IN_SDL_PREFIX "%s [%d]", gname, dupes);
		else
			snprintf(state->name, sizeof(state->name),
				IN_SDL_PREFIX "%s", gname);

		pads[pad_count++] = state;
		in_register(state->name, -1, state, IN_SDL3_KEY_COUNT,
			key_names, 0);

		printf("  %s: pad %d, rumble: %d\n", state->name, state->pad_index,
			SDL_GetBooleanProperty(SDL_GetGamepadProperties(gp),
				SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false));
	}
	SDL_free(ids);
}

static void in_sdl3_free(void *drv_data)
{
	struct in_sdl_state *state = drv_data;
	int i;

	if (state == NULL)
		return;
	if (state->gamepad != NULL) {
		for (i = 0; i < MAX_PADS; i++)
			if (pads[i] == state)
				pads[i] = NULL;
		SDL_CloseGamepad(state->gamepad);
	}
	free(state);
}

static const char * const *
in_sdl3_get_key_names(const in_drv_t *drv, int *count)
{
	const struct in_pdata *pdata = drv->pdata;

	names_init();
	*count = IN_SDL3_KEY_COUNT;
	if (pdata->key_names)
		return pdata->key_names;
	return key_names;
}

static int is_probed_pad(SDL_JoystickID id)
{
	int i;

	for (i = 0; i < MAX_PADS; i++)
		if (pads[i] != NULL && SDL_GetGamepadID(pads[i]->gamepad) == id)
			return 1;
	return 0;
}

/* keyboard device: drains the SDL event queue, one event at a time */
static int collect_events(struct in_sdl_state *state, int *one_kc, int *one_down)
{
	SDL_Event event;
	int kc, down, emu;

	SDL_PumpEvents();

	while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
			SDL_EVENT_LAST) == 1)
	{
		switch (event.type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			if (event.key.repeat)
				continue;
			kc = event.key.scancode;
			if (kc <= 0 || kc >= IN_SDL3_GP_BASE)
				continue;
			down = event.key.down;
			emu = get_keystate(state->emu_keys, kc);
			update_keystate(state->keystate, kc, down);
			if (one_kc != NULL) {
				*one_kc = kc;
				if (one_down != NULL)
					*one_down = down;
				return 1;
			}
			if (emu)
				return 1;
			continue;

		case SDL_EVENT_MOUSE_MOTION: {
			SDL_Window *win = SDL_GetWindowFromID(event.motion.windowID);
			if (win != NULL)
				SDL_GetWindowSize(win, &state->mouse_w, &state->mouse_h);
			state->mouse_x = event.motion.x;
			state->mouse_y = event.motion.y;
			state->mouse_xrel += event.motion.xrel;
			state->mouse_yrel += event.motion.yrel;
			continue;
		}
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			unsigned int bmask = SDL_BUTTON_MASK(event.button.button);
			if (event.button.down)
				state->mouse_buttons |= bmask;
			else
				state->mouse_buttons &= ~bmask;
			continue;
		}

		case SDL_EVENT_GAMEPAD_ADDED:
		case SDL_EVENT_GAMEPAD_REMOVED:
			/* pads present at startup are announced too, only
			 * changes matter. Re-probing from here would free
			 * devices that in_update() is iterating over, so
			 * just flag it */
			if (is_probed_pad(event.gdevice.which) !=
			    (event.type == SDL_EVENT_GAMEPAD_ADDED)) {
				hotplug_pending = 1;
				state->redraw = 1;
			}
			break;

		case SDL_EVENT_WINDOW_EXPOSED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
		case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
			state->redraw = 1;
			break;

		default:
			/* gamepads/joysticks are polled */
			if (SDL_EVENT_JOYSTICK_AXIS_MOTION <= event.type &&
			    event.type < SDL_EVENT_FINGER_DOWN)
				continue;
			break;
		}

		if (ext_event_handler != NULL)
			ext_event_handler(&event);
	}

	if (state->redraw && one_kc != NULL) {
		// dummy key event to force returning from the key loop,
		// so the application has a chance to redraw the window
		state->redraw = 0;
		*one_kc = SDL_SCANCODE_UNKNOWN;
		if (one_down != NULL)
			*one_down = 1;
		return 1;
	}
	return 0;
}

static void gamepad_poll(struct in_sdl_state *state, keybits_t *bits)
{
	SDL_Gamepad *gp = state->gamepad;
	int i, lx, ly, rx, ry;

	memset(bits, 0, sizeof(state->keystate));

	for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && i < 32; i++)
		if (SDL_GetGamepadButton(gp, (SDL_GamepadButton)i))
			update_keystate(bits, IN_SDL3_GP_BUTTON(i), 1);

	if (SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > TRIGGER_THRESHOLD)
		update_keystate(bits, IN_SDL3_GP_LTRIGGER, 1);
	if (SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER_THRESHOLD)
		update_keystate(bits, IN_SDL3_GP_RTRIGGER, 1);

	lx = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX);
	ly = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTY);
	rx = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTX);
	ry = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTY);
	if (lx < -STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_LS_LEFT, 1);
	if (lx >  STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_LS_RIGHT, 1);
	if (ly < -STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_LS_UP, 1);
	if (ly >  STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_LS_DOWN, 1);
	if (rx < -STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_RS_LEFT, 1);
	if (rx >  STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_RS_RIGHT, 1);
	if (ry < -STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_RS_UP, 1);
	if (ry >  STICK_THRESHOLD) update_keystate(bits, IN_SDL3_GP_RS_DOWN, 1);

	if (state->abs_to_udlr) {
		/* menu: left stick doubles as the d-pad */
		if (lx < -STICK_THRESHOLD)
			update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_LEFT), 1);
		if (lx >  STICK_THRESHOLD)
			update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_RIGHT), 1);
		if (ly < -STICK_THRESHOLD)
			update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_UP), 1);
		if (ly >  STICK_THRESHOLD)
			update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_DOWN), 1);
	}

	if (get_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_BACK)) &&
	    get_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_START))) {
		update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_BACK), 0);
		update_keystate(bits, IN_SDL3_GP_BUTTON(SDL_GAMEPAD_BUTTON_START), 0);
		update_keystate(bits, IN_SDL3_GP_BACK_START, 1);
	}
}

static void collect_state(struct in_sdl_state *state)
{
	if (state->gamepad == NULL)
		collect_events(state, NULL, NULL);
	else {
		gamepad_poll(state, state->keystate);
		/* don't report keys held now as new presses to the menu */
		memcpy(state->reported, state->keystate, sizeof(state->reported));
	}
}

static int in_sdl3_update(void *drv_data, const int *binds, int *result)
{
	struct in_sdl_state *state = drv_data;
	keybits_t mask;
	int i, sym, bit, b;

	collect_state(state);

	if (!binds)
		return 0;
	for (i = 0; i < KEYBITS_WORDS; i++) {
		mask = state->keystate[i];
		for (bit = 0; mask != 0; bit++, mask >>= 1) {
			if ((mask & 1) == 0)
				continue;
			sym = i * KEYBITS_WORD_BITS + bit;
			for (b = 0; b < IN_BINDTYPE_COUNT; b++)
				result[b] |= binds[IN_BIND_OFFS(sym, b)];
		}
	}

	return 0;
}

static int in_sdl3_update_kbd(void *drv_data, const int *binds, int *result)
{
	struct in_sdl_state *state = drv_data;
	keybits_t mask;
	int i, sym, bit, b = 0;

	collect_state(state);

	if (!binds)
		return 0;
	for (i = 0; i < KEYBITS_WORDS; i++) {
		mask = state->keystate[i];
		for (bit = 0; mask != 0; bit++, mask >>= 1) {
			if ((mask & 1) == 0)
				continue;
			sym = i * KEYBITS_WORD_BITS + bit;
			result[b++] = binds[sym];
		}
	}

	return b;
}

static int in_sdl3_update_analog(void *drv_data, int axis_id, int *result)
{
	struct in_sdl_state *state = drv_data;
	int v;

	if (!state || !state->gamepad || !result)
		return -1;
	if ((unsigned)axis_id >= (unsigned)SDL_GAMEPAD_AXIS_COUNT)
		return -1;

	v = SDL_GetGamepadAxis(state->gamepad, (SDL_GamepadAxis)axis_id);

	// -32768...32767 -> -IN_ABS_RANGE...IN_ABS_RANGE
	*result = (v + ((v >> 31) | 1)) / (32768 / IN_ABS_RANGE);
	return 0;
}

static int in_sdl3_update_pointer(void *drv_data, int id, int *result)
{
	struct in_sdl_state *state = drv_data;
	int max;

	*result = 0;
	if (state->gamepad != NULL)
		return -1;

	switch (id) {
	// absolute position, clipped at the window/screen border
	case 0:	if ((max = state->mouse_w))
			*result = (int)(state->mouse_x * 2*1024 / max) - 1024;
		break;
	case 1:	if ((max = state->mouse_h))
			*result = (int)(state->mouse_y * 2*1024 / max) - 1024;
		break;
	// relative mouse movements since last query
	case 2:	if ((max = state->mouse_w))
			*result = (int)(state->mouse_xrel * 2*1024 / max);
		state->mouse_xrel = 0;
		break;
	case 3:	if ((max = state->mouse_h))
			*result = (int)(state->mouse_yrel * 2*1024 / max);
		state->mouse_yrel = 0;
		break;
	// buttons
	case -1: *result = state->mouse_buttons;
		break;
	default: return -1;
	}

	return 0;
}

static int in_sdl3_update_keycode(void *drv_data, int *is_down)
{
	struct in_sdl_state *state = drv_data;
	int ret_kc = -1, ret_down = 0;

	if (state->gamepad == NULL)
		collect_events(state, &ret_kc, &ret_down);
	else {
		keybits_t cur[KEYBITS_WORDS], x;
		int i, bit;

		/* report one state change per call, like key events */
		gamepad_poll(state, cur);
		memcpy(state->keystate, cur, sizeof(state->keystate));
		for (i = 0; i < KEYBITS_WORDS; i++) {
			x = cur[i] ^ state->reported[i];
			if (x == 0)
				continue;
			for (bit = 0; !(x & 1); bit++, x >>= 1)
				;
			ret_kc = i * KEYBITS_WORD_BITS + bit;
			ret_down = get_keystate(cur, ret_kc);
			update_keystate(state->reported, ret_kc, ret_down);
			break;
		}
	}

	if (is_down != NULL)
		*is_down = ret_down;

	return ret_kc;
}

static int in_sdl3_menu_translate(void *drv_data, int keycode, char *charcode)
{
	struct in_sdl_state *state = drv_data;
	const struct in_pdata *pdata = state->drv->pdata;
	const char * const * names = key_names;
	const struct menu_keymap *map;
	int map_len;
	int ret = 0;
	int i;

	if (pdata->key_names)
		names = pdata->key_names;

	if (state->gamepad != NULL) {
		map = pdata->joy_map;
		map_len = pdata->jmap_size;
	} else {
		map = pdata->key_map;
		map_len = pdata->kmap_size;
	}

	if (keycode < 0)
	{
		/* menu -> kc */
		keycode = -keycode;
		for (i = 0; i < map_len; i++)
			if (map[i].pbtn == keycode)
				return map[i].key;
	}
	else
	{
		if (keycode == SDL_SCANCODE_UNKNOWN && state->gamepad == NULL)
			ret = PBTN_RDRAW;
		else
		for (i = 0; i < map_len; i++) {
			if (map[i].key == keycode) {
				ret = map[i].pbtn;
				break;
			}
		}

		if (charcode != NULL && state->gamepad == NULL &&
		    keycode < IN_SDL3_GP_BASE && names[keycode] != NULL &&
		    names[keycode][0] != 0 && names[keycode][1] == 0)
		{
			ret |= PBTN_CHAR;
			*charcode = names[keycode][0];
		}
	}

	return ret;
}

/* second pad defaults to player 2: move PLAYER12 default binds between
 * the low (player 1) and high (player 2) halves, keeping user changes */
static void pad_player_binds(struct in_sdl_state *state, int *binds,
	int *def_binds)
{
	int i, offs, d, nd;

	for (i = IN_SDL3_GP_BASE; i < IN_SDL3_KEY_COUNT; i++) {
		offs = IN_BIND_OFFS(i, IN_BINDTYPE_PLAYER12);
		d = def_binds[offs];
		nd = d;
		if (state->pad_index == 1 && (d & 0xffff) && !(d & ~0xffff))
			nd = d << 16;
		else if (state->pad_index != 1 && (d & ~0xffff) && !(d & 0xffff))
			nd = (unsigned int)d >> 16;
		if (nd == d)
			continue;
		if (binds[offs] == d)
			binds[offs] = nd;
		def_binds[offs] = nd;
	}
}

static int in_sdl3_clean_binds(void *drv_data, int *binds, int *def_binds)
{
	struct in_sdl_state *state = drv_data;
	int i, t, cnt = 0;

	if (state->gamepad != NULL)
		pad_player_binds(state, binds, def_binds);

	memset(state->emu_keys, 0, sizeof(state->emu_keys));
	for (t = 0; t < IN_BINDTYPE_COUNT; t++) {
		for (i = 0; i < IN_SDL3_KEY_COUNT; i++) {
			int offs = IN_BIND_OFFS(i, t);
			int is_pad_key = i >= IN_SDL3_GP_BASE;
			if (is_pad_key != (state->gamepad != NULL))
				binds[offs] = def_binds[offs] = 0;
			if (binds[offs]) {
				if (t == IN_BINDTYPE_EMU)
					update_keystate(state->emu_keys, i, 1);
				cnt ++;
			}
		}
	}

	return cnt;
}

static int in_sdl3_get_config(void *drv_data, enum in_cfg_opt what, int *val)
{
	struct in_sdl_state *state = drv_data;

	switch (what) {
	case IN_CFG_ABS_AXIS_COUNT:
		*val = state->gamepad ? SDL_GAMEPAD_AXIS_COUNT : 0;
		break;
	case IN_CFG_ANALOG_MAP_ULDR:
		*val = state->abs_to_udlr;
		break;
	default:
		return -1;
	}

	return 0;
}

static int in_sdl3_set_config(void *drv_data, enum in_cfg_opt what, int val)
{
	struct in_sdl_state *state = drv_data;

	switch (what) {
	case IN_CFG_ANALOG_MAP_ULDR:
		/* takes effect at the next poll */
		state->abs_to_udlr = val ? 1 : 0;
		break;
	default:
		return -1;
	}

	return 0;
}

static const in_drv_t in_sdl3_drv = {
	.prefix          = IN_SDL_PREFIX,
	.probe           = in_sdl3_probe,
	.free            = in_sdl3_free,
	.get_key_names   = in_sdl3_get_key_names,
	.update          = in_sdl3_update,
	.update_kbd      = in_sdl3_update_kbd,
	.update_analog   = in_sdl3_update_analog,
	.update_pointer  = in_sdl3_update_pointer,
	.update_keycode  = in_sdl3_update_keycode,
	.menu_translate  = in_sdl3_menu_translate,
	.clean_binds     = in_sdl3_clean_binds,
	.get_config      = in_sdl3_get_config,
	.set_config      = in_sdl3_set_config,
};

int in_sdl_init(const struct in_pdata *pdata, void (*handler)(void *event))
{
	if (!pdata) {
		fprintf(stderr, "in_sdl3: Missing input platform data\n");
		return -1;
	}

	in_register_driver(&in_sdl3_drv, pdata->defbinds, pdata->kbd_map, pdata);
	ext_event_handler = handler;
	return 0;
}

int in_sdl3_hotplug_pending(void)
{
	int ret = hotplug_pending;
	hotplug_pending = 0;
	return ret;
}

int in_sdl3_rumble(int pad, unsigned short low, unsigned short high,
	unsigned int duration_ms)
{
	if ((unsigned int)pad >= MAX_PADS || pads[pad] == NULL)
		return -1;
	return SDL_RumbleGamepad(pads[pad]->gamepad, low, high, duration_ms)
		? 0 : -1;
}

int in_sdl3_gamepad_dev_id(int pad)
{
	const char *name;
	int d;

	if ((unsigned int)pad >= MAX_PADS || pads[pad] == NULL)
		return -1;

	for (d = 0; d < IN_MAX_DEVS; d++) {
		name = in_get_dev_name(d, 1, 0);
		if (name != NULL && strcmp(name, pads[pad]->name) == 0)
			return d;
	}
	return -1;
}
