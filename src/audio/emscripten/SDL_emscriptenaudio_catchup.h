/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/

/* Arithmetic for the Emscripten audio catch-up scheme.
 *
 * The Web Audio ScriptProcessorNode callback runs on the main thread, so a
 * late callback starves the output buffer. The driver enlarges the device
 * spec above the callback quantum so HandleAudioProcess can mix several
 * callback quanta per callback. These helpers only need SDL_stdinc.h, so
 * the test suite can exercise them on any host.
 */

#ifndef SDL_emscriptenaudio_catchup_h_
#define SDL_emscriptenaudio_catchup_h_

#include "SDL_stdinc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Callback quantum: 21.33ms, rounded up to a power of two. */
static inline int EMSCRIPTENAUDIO_CallbackQuantum(int freq)
{
    int value;

    if (freq <= 0) {
        return 0;
    }

    value = (int)(freq / (1000.0 / (64.0 / 3.0)));
    if (value <= 0) {
        return 0;
    }

    /* Round up to the nearest power of two. */
    value -= 1;
    value |= value >> 1;
    value |= value >> 2;
    value |= value >> 4;
    value |= value >> 8;
    value |= value >> 16;
    value += 1;

    return value;
}

/* Catch-up multiplier: 1 preserves the original behavior. Values below
 * 1 are treated as 1 and values above 8 are treated as 8. */
static inline int EMSCRIPTENAUDIO_ClampMultiplier(int multiplier)
{
    if (multiplier < 1) {
        return 1;
    }
    if (multiplier > 8) {
        return 8;
    }
    return multiplier;
}

/* Device quantum: callback quantum times the catch-up multiplier,
 * capped at 16384 samples (the largest ScriptProcessorNode buffer). */
static inline int EMSCRIPTENAUDIO_DeviceQuantum(int freq, int multiplier)
{
    int quantum = EMSCRIPTENAUDIO_CallbackQuantum(freq);

    if (quantum <= 0) {
        return 0;
    }

    quantum *= EMSCRIPTENAUDIO_ClampMultiplier(multiplier);
    if (quantum > 16384) {
        quantum = 16384;
    }

    return quantum;
}

/* Parse a catch-up multiplier hint value. Returns 1 (the default) for
 * NULL, empty, or non-numeric input. */
static inline int EMSCRIPTENAUDIO_ParseMultiplier(const char *value)
{
    char *end = NULL;
    long multiplier;

    if (value == NULL || *value == '\0') {
        return 1;
    }

    multiplier = SDL_strtol(value, &end, 10);
    if (end == value || *end != '\0') {
        return 1;
    }

    return EMSCRIPTENAUDIO_ClampMultiplier((int)multiplier);
}

/* Number of callback quanta to mix per ScriptProcessorNode callback. */
static inline int EMSCRIPTENAUDIO_CatchupCount(int device_quantum, int callback_quantum)
{
    if (device_quantum <= 0 || callback_quantum <= 0) {
        return 0;
    }

    return device_quantum / callback_quantum;
}

/* A stream read shorter than the device quantum is an underrun and must be
 * silenced rather than fed to the output buffer. */
static inline int EMSCRIPTENAUDIO_IsUnderrun(int device_quantum, int got)
{
    return got != device_quantum;
}

#ifdef __cplusplus
}
#endif

#endif /* SDL_emscriptenaudio_catchup_h_ */
