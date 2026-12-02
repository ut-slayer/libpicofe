/*
 * SDL3 sound output, using an SDL_AudioStream. Same API as sndout_sdl.c,
 * build one or the other.
 *
 * Based on sndout_sdl.c, (C) notaz, 2013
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
#include "sndout_sdl.h"

static SDL_AudioStream *stream;
// most bytes we let queue up in the stream
static int max_queued;
static int frame_bytes;

int sndout_sdl_init(void)
{
	if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
		return -1;

	return 0;
}

int sndout_sdl_start(int rate, int stereo)
{
	SDL_AudioSpec spec;
	char frames[16];
	int samples, shift;

	if (stream != NULL)
		sndout_sdl_stop();

	spec.format = SDL_AUDIO_S16;
	spec.channels = stereo ? 2 : 1;
	spec.freq = rate;

	// device buffer size, as the SDL 1.2 version asked for;
	// the environment variable of the same name still wins
	samples = rate >> 6;
	for (shift = 8; (1 << shift) < samples; shift++)
		;
	snprintf(frames, sizeof(frames), "%d", 1 << shift);
	SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames);

	stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
			&spec, NULL, NULL);
	if (stream == NULL) {
		fprintf(stderr, "SDL_OpenAudioDeviceStream: %s\n", SDL_GetError());
		return -1;
	}

	// ~1/4s, the SDL 1.2 version had a ~1/3s ring buffer
	frame_bytes = spec.channels * 2;
	max_queued = rate * frame_bytes / 4;

	SDL_ResumeAudioStreamDevice(stream);

	return 0;
}

void sndout_sdl_stop(void)
{
	if (stream != NULL)
		SDL_DestroyAudioStream(stream);
	stream = NULL;
}

void sndout_sdl_wait(void)
{
	// wait until at least half of the buffer is free
	while (stream != NULL && SDL_GetAudioStreamQueued(stream) > max_queued / 2)
		SDL_Delay(4);
}

/* returns the number of 16-bit samples consumed */
int sndout_sdl_write_nb(const void *samples, int len)
{
	int queued, left;

	if (stream == NULL)
		return len / 2;

	queued = SDL_GetAudioStreamQueued(stream);
	left = max_queued - queued;
	if (left < 0)
		left = 0;
	if (len > left)
		len = left;
	len -= len % frame_bytes;
	if (len <= 0)
		return 0;

	if (!SDL_PutAudioStreamData(stream, samples, len))
		return 0;

	return len / 2;
}

void sndout_sdl_exit(void)
{
	sndout_sdl_stop();
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
