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

#include "SDL_internal.h"
#include "../SDL_main_callbacks.h"

#include <emscripten.h>

void SDL_MainCallbacksSawEventTerminating(SDL_AtomicInt *apprc)
{
    // We leave `result` alone, so if SDL_AppEvent didn't set something else, SDL_APP_CONTINUE will signify the app is terminating in an unexpected way during SDL_AppQuit.
    const SDL_AppResult result = (SDL_AppResult) SDL_GetAtomicInt(apprc);
    SDL_QuitMainCallbacks(result);  // we need to call this directly because we won't be returning to where this would be called later.
}


// For Emscripten, we let you use SDL_HINT_MAIN_CALLBACK_RATE, because it might be useful to drop it super-low for
//  things like loopwave that don't really do much but wait on the audio device, but be warned that browser timers
//  are super-unreliable in modern times, so you likely won't hit your desired callback rate with good precision.
// Almost all apps should leave this alone, so we can use requestAnimationFrame, which is intended to run reliably
//  at the refresh rate of the user's display.
static Uint32 callback_rate_increment = 0;
static bool iterate_after_waitevent = false;
static bool callback_rate_changed = false;
static void SDLCALL MainCallbackRateHintChanged(void *userdata, const char *name, const char *oldValue, const char *newValue)
{
    callback_rate_changed = true;
    iterate_after_waitevent = newValue && (SDL_strcmp(newValue, "waitevent") == 0);
    if (iterate_after_waitevent) {
        callback_rate_increment = 0;
    } else {
        const double callback_rate = newValue ? SDL_atof(newValue) : 0.0;
        if (callback_rate > 0.0) {
            callback_rate_increment = (Uint32) SDL_NS_TO_MS((double) SDL_NS_PER_SECOND / callback_rate);
        } else {
            callback_rate_increment = 0;
        }
    }
}

// just tell us when any new event is pushed on the queue, so we can check a flag for "waitevent" mode.
static bool saw_new_event = false;
static bool SDLCALL EmscriptenMainCallbackEventWatcher(void *userdata, SDL_Event *event)
{
    saw_new_event = true;
    return true;
}

static void EmscriptenInternalMainloop(void)
{
    const bool force_iterate = callback_rate_changed && iterate_after_waitevent;

    // callback rate changed? Update emscripten's mainloop iteration speed.
    if (callback_rate_changed) {
        callback_rate_changed = false;
        if (callback_rate_increment == 0) {
            emscripten_set_main_loop_timing(EM_TIMING_RAF, 1);
        } else {
            emscripten_set_main_loop_timing(EM_TIMING_SETTIMEOUT, callback_rate_increment);
        }
    }

    if (iterate_after_waitevent) {
        SDL_PumpEvents();
        if (!saw_new_event && !force_iterate) {
            // do nothing yet. Note that we're still going to iterate here because we can't block,
            // but we can stop the app's iteration from progressing until there's an event.
            return;
        }
        saw_new_event = false;
    }

    const SDL_AppResult rc = SDL_IterateMainCallbacks(!iterate_after_waitevent);
    if (rc != SDL_APP_CONTINUE) {
        SDL_QuitMainCallbacks(rc);
        emscripten_cancel_main_loop();  // kill" the mainloop, so it stops calling back into it.
        exit((rc == SDL_APP_FAILURE) ? 1 : 0);  // hopefully this takes down everything else, too.
    }
}

static SDL_AppResult EmscriptenAppMainCallbacks(SDL_AppResult rc) {
    if (!SDL_AddEventWatch(EmscriptenMainCallbackEventWatcher, NULL)) {
        rc = SDL_APP_FAILURE;
    } else {
        SDL_AddHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
        if (!iterate_after_waitevent) {  // if we're doing waitevent, we need callback_rate_changed to stay true for the next iteration.
            callback_rate_changed = false;
        }
        emscripten_set_main_loop(EmscriptenInternalMainloop, 0, 0);  // don't throw an exception since we do an orderly return.
        if (callback_rate_increment > 0.0) {
            emscripten_set_main_loop_timing(EM_TIMING_SETTIMEOUT, callback_rate_increment);
        }
    }
    return rc;
}

static SDL_AppResult EmscriptenGenericIterateMainCallbacks(void)
{
    bool should_wait = iterate_after_waitevent;

    if (callback_rate_changed) {
        callback_rate_changed = false;
        if (iterate_after_waitevent) {
            // just go immediately for one iteration (it will do a PumpEvents),
            // and do a full blocking wait for more events next time.
            should_wait = false;
        }
    }

    if (should_wait) {
        SDL_WaitEvent(NULL);
    }

    return SDL_IterateMainCallbacks(!should_wait);
}

EM_ASYNC_JS(void, EmscriptenAwaitFrame, (), {
    await new Promise(resolve => requestAnimationFrame(resolve));
});

EM_ASYNC_JS(void, EmscriptenAwaitTimeout, (int ms), {
    await new Promise(resolve => setTimeout(resolve, ms));
});

static SDL_AppResult EmscriptenGenericAppMainCallbacks(SDL_AppResult rc) {
    SDL_AddHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
    Uint64 next_iteration = callback_rate_increment ? (SDL_GetTicksNS() + callback_rate_increment * 1000) : 0;
    while ((rc = EmscriptenGenericIterateMainCallbacks()) == SDL_APP_CONTINUE) {
        if (callback_rate_increment == 0) {
            next_iteration = 0;
            EmscriptenAwaitFrame();
        } else {
            Uint64 now = SDL_GetTicksNS();
            if (next_iteration > now) {  // running faster than the limit, sleep a little.
                EmscriptenAwaitTimeout(SDL_NS_TO_MS(next_iteration - now));
                now = SDL_GetTicksNS();
            } else {
                next_iteration = now;  // if running behind, reset the timer. If right on time, `next_iteration` already equals `now`.
            }

            next_iteration += SDL_MS_TO_NS(callback_rate_increment);
        }
    }
    SDL_RemoveHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
    SDL_QuitMainCallbacks(rc);
    return rc;
}

int SDL_EnterAppMainCallbacks(int argc, char *argv[], SDL_AppInit_func appinit, SDL_AppIterate_func appiter, SDL_AppEvent_func appevent, SDL_AppQuit_func appquit)
{
    SDL_AppResult rc = SDL_InitMainCallbacks(argc, argv, appinit, appiter, appevent, appquit);
    if (rc == SDL_APP_CONTINUE) {
        // you have to run a generic blocking loop on JSPI
        // 0 = nothing, 1 = ASYNCIFY, 2 = JSPI
        if (emscripten_has_asyncify() == 2) {
            EmscriptenGenericAppMainCallbacks(rc);
        }
        else {
            EmscriptenAppMainCallbacks(rc);
        }
    } else {
        SDL_QuitMainCallbacks(rc);
    }
    return (rc == SDL_APP_FAILURE) ? 1 : 0;
}
