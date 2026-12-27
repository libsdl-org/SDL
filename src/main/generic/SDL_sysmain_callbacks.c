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
#include "../../video/SDL_sysvideo.h"

// !!! FIXME: does this ifndef need to be here?
#ifndef SDL_PLATFORM_IOS

void SDL_MainCallbacksSawEventTerminating(SDL_AtomicInt *apprc)
{
    // if the app hasn't explicit set a termination result, call it a success and be done with it.
    SDL_CompareAndSwapAtomicInt(apprc, SDL_APP_CONTINUE, SDL_APP_SUCCESS);
}

static SDL_AppResult GenericIterateMainCallbacks(void)
{
    const SDL_MainCallbackRate *rate = SDL_GetMainCallbackRate();
    bool should_wait = rate->waitevent;

    if (SDL_MainCallbackRateChanged()) {
        // if this is "waitevent", just go immediately for one iteration (it will do a PumpEvents),
        //  and do a full blocking wait for more events next time.
        should_wait = false;
    }

    if (should_wait) {
        SDL_WaitEventTimeout(NULL, rate->waitevent_timeout);
    } else {
        // Try to run at whatever rate the hint requested. This makes this
        //  not eat all the CPU in simple things like loopwave. By
        //  default, we run as fast as possible, which means we'll clamp to
        //  vsync in common cases, and won't be restrained to vsync if the
        //  app is doing a benchmark or doesn't want to be, based on how
        //  they've set up that window.
        const Uint64 delay = SDL_GetMainCallbackIterationDelay();
        if (delay) {
            SDL_DelayPrecise(delay);
        }
    }

    return SDL_IterateMainCallbacks(!should_wait);
}

int SDL_EnterAppMainCallbacks(int argc, char *argv[], SDL_AppInit_func appinit, SDL_AppIterate_func appiter, SDL_AppEvent_func appevent, SDL_AppQuit_func appquit)
{
    SDL_AppResult rc = SDL_InitMainCallbacks(argc, argv, appinit, appiter, appevent, appquit);
    if (rc == SDL_APP_CONTINUE) {
        while ((rc = GenericIterateMainCallbacks()) == SDL_APP_CONTINUE) {
            // !!! FIXME: this can be made more complicated if we decide to
            // !!! FIXME: optionally hand off callback responsibility to the
            // !!! FIXME: video subsystem (for example, if Wayland has a
            // !!! FIXME: protocol to drive an animation loop, maybe we hand
            // !!! FIXME: off to them here if/when the video subsystem becomes
            // !!! FIXME: initialized).
        }
    }
    SDL_QuitMainCallbacks(rc);

    return (rc == SDL_APP_FAILURE) ? 1 : 0;
}

#endif // !SDL_PLATFORM_IOS
