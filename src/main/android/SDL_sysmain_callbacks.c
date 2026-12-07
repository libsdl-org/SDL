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
#include "SDL_sysmain_callbacks.h"
#include "../SDL_main_callbacks.h"
#include "../../video/SDL_sysvideo.h"
#include "../../core/android/SDL_android.h"
#include "../../video/android/SDL_androidevents.h"
#include <android/looper.h>

static ALooper *g_looper = NULL;
static SDL_AtomicInt g_timeout_ms = {0};

void Android_Wake_SDLThread(void)
{
    ALooper *looper = (ALooper *)SDL_GetAtomicPointer((void **)&g_looper);
    if (looper) {
        ALooper_wake(looper);
    }
}

static void SDLCALL MainCallbackRateHintChanged(void *userdata, const char *name, const char *oldValue, const char *newValue)
{
    bool waitevent = newValue && (SDL_strcmp(newValue, "waitevent") == 0);
    int timeout_ms;
    if (waitevent) {
        timeout_ms = -1;
    } else {
        const double callback_rate = newValue ? SDL_atof(newValue) : 0.0;
        if (callback_rate > 0.0) {
            timeout_ms = (Uint64) ((double) SDL_MS_PER_SECOND / callback_rate);
        } else {
            timeout_ms = 0;
        }
    }
    SDL_SetAtomicInt(&g_timeout_ms, timeout_ms);
    // SDL_Log("New ALooper timeout: %d ms (newValue: %s Hz)", timeout_ms, newValue);
}

void SDL_MainCallbacksSawEventTerminating(SDL_AtomicInt *apprc)
{
    // if the app hasn't explicit set a termination result, call it a success and be done with it.
    SDL_CompareAndSwapAtomicInt(apprc, SDL_APP_CONTINUE, SDL_APP_SUCCESS);
}

int SDL_EnterAppMainCallbacks(int argc, char *argv[], SDL_AppInit_func appinit, SDL_AppIterate_func appiter, SDL_AppEvent_func appevent, SDL_AppQuit_func appquit)
{
    SDL_AppResult rc = SDL_InitMainCallbacks(argc, argv, appinit, appiter, appevent, appquit);
    ALooper *looper = NULL;

    if (rc != SDL_APP_CONTINUE) {
        goto end;
    }

    looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    if (!looper) {
        SDL_SetError("Failed to create Looper");
        rc = SDL_APP_FAILURE;
        goto end;
    }
    SDL_SetAtomicPointer((void **)&g_looper, looper);

    SDL_AddHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);

    while ((rc = SDL_IterateMainCallbacks(true /* pump_events */)) == SDL_APP_CONTINUE) {
        int timeout_ms = SDL_GetAtomicInt(&g_timeout_ms);
        int ret = ALooper_pollOnce(timeout_ms, NULL, NULL, NULL);
        if (ret == ALOOPER_POLL_ERROR) {
            SDL_SetError("Failed ALOOPER_POLL_ERROR");
            rc = SDL_APP_FAILURE;
        }
    }

end:
    // Clear the pointer so nobody uses it before it gets really destroyed
    SDL_SetAtomicPointer((void **)&g_looper, NULL);

    SDL_RemoveHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);

    SDL_QuitMainCallbacks(rc);

    return (rc == SDL_APP_FAILURE) ? 1 : 0;
}

