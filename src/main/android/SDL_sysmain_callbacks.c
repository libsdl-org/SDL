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

#include "../../core/android/SDL_android.h"
#include <android/log.h>
#include <android/configuration.h>
#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>

static Uint64 callback_rate_increment = 0;
static bool iterate_after_waitevent = false;
static bool callback_rate_changed = false;



// #define DEBUG_CHOREOGRAPHER
static ALooper *looper = NULL;
static AChoreographer *choreographer = NULL;
static bool choreographer_started = false;

static void PostFrame(void);


void android_wake_SDLThread(void)
{
    if (choreographer) {
        ALooper_wake(looper);
    }
}

// Native Choreographer callback.
static void choreographer_callback(long frameTimeNanos, void *data)
{
    // SDLThread created the ALooper + choreographer,
    // callback is triggered from main SDLThread, in ALooper_pollOnce().

    // measure rate
#if 0
    static Uint64 g_prev_vsync_ns = 0;
    const Uint64 now_ns = SDL_GetTicksNS();
    const Uint64 delta_ns = now_ns - g_prev_vsync_ns;
    const double fps = (double)SDL_NS_PER_SECOND / (double)delta_ns;
    SDL_Log("VSYNC delta=%.2f ms //  %.1f Hz", (double)delta_ns / (double)SDL_NS_PER_MS, fps);
    g_prev_vsync_ns = now_ns;
#endif

    PostFrame();
}

static void PostFrame() {
    AChoreographer_postFrameCallback(choreographer, choreographer_callback, NULL);
}

static bool StartChoreographer(void)
{
    looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    if (!looper) {
        SDL_Log("ALooper_prepare failed");
        return false;
    }

    choreographer = AChoreographer_getInstance();
    if (!choreographer) {
        SDL_Log("AChoreographer_getInstance failed");
        return false;
    }

#ifdef DEBUG_CHOREOGRAPHER
    SDL_Log("Choreographer started");
#endif
    choreographer_started = true;

    PostFrame();

    return true;
}




// This is API >= 30, and minSdk is below, so dlopen
typedef int32_t (* ANativeWindow_setFrameRate_func)(ANativeWindow* _Nonnull window, float frameRate, int8_t compatibility);
static ANativeWindow_setFrameRate_func setFrameRate__;

static bool setFrameRate(float frameRate)
{
    static bool once = true;
    ANativeWindow *nw = Android_JNI_GetNativeWindow();
    if (!nw) {
        return false;
    }

    if (once) {
        once = false;
        void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            setFrameRate__ = (ANativeWindow_setFrameRate_func)dlsym(lib, "ANativeWindow_setFrameRate");
        }
    }

    if (setFrameRate__) {
        // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE ??
        // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_AT_LEAST ??
        SDL_Log("set frame rate: %f" , frameRate);
        setFrameRate__(nw, frameRate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
        return true;
    } else {
        return false;
    }
}

static void SDLCALL MainCallbackRateHintChanged(void *userdata, const char *name, const char *oldValue, const char *newValue)
{
    callback_rate_changed = true;
    iterate_after_waitevent = newValue && (SDL_strcmp(newValue, "waitevent") == 0);

    if (choreographer_started) {
        const double frameRate = newValue ? SDL_atof(newValue) : 0.0;
        setFrameRate(frameRate);
    }

    if (iterate_after_waitevent) {
        callback_rate_increment = 0;
    } else {
        const double callback_rate = newValue ? SDL_atof(newValue) : 0.0;
        if (callback_rate > 0.0) {
            callback_rate_increment = (Uint64) ((double) SDL_NS_PER_SECOND / callback_rate);
        } else {
            callback_rate_increment = 0;
        }
    }
}

void SDL_MainCallbacksSawEventTerminating(SDL_AtomicInt *apprc)
{
    // if the app hasn't explicit set a termination result, call it a success and be done with it.
    SDL_CompareAndSwapAtomicInt(apprc, SDL_APP_CONTINUE, SDL_APP_SUCCESS);
}

static SDL_AppResult GenericIterateMainCallbacks(void)
{
    bool should_wait = iterate_after_waitevent;

    if (callback_rate_changed) {
        callback_rate_changed = false;
        if (iterate_after_waitevent) {
            // just go immediately for one iteration (it will do a PumpEvents),
            //  and do a full blocking wait for more events next time.
            should_wait = false;
        }
    }

    if (should_wait) {
        SDL_WaitEvent(NULL);
    }

    return SDL_IterateMainCallbacks(!should_wait);
}

int SDL_EnterAppMainCallbacks(int argc, char *argv[], SDL_AppInit_func appinit, SDL_AppIterate_func appiter, SDL_AppEvent_func appevent, SDL_AppQuit_func appquit)
{
    SDL_AppResult rc = SDL_InitMainCallbacks(argc, argv, appinit, appiter, appevent, appquit);


    int sdk = SDL_GetAndroidSDKVersion();
    SDL_Log("SDK version %d", sdk);
    bool use_choreographer;
    if (sdk < 24) {
        use_choreographer = false;
    } else {
        if (!StartChoreographer()) {
            use_choreographer = false;
        } else {
            use_choreographer = true;
        }
    }

    if (rc == SDL_APP_CONTINUE && use_choreographer) {

        SDL_AddHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
        const int timeout_ms = 50;
        const bool pump_events = true;

        while ((rc = SDL_IterateMainCallbacks(pump_events)) == SDL_APP_CONTINUE) {
            int ret = ALooper_pollOnce(timeout_ms, NULL, NULL, NULL);

            // WAKE, if android_wake_SDLThread()
            // TIMEMOUT, if timeout_ms expired()
            // CALLBACK, if VSYNC
#if 0
            if (ret == ALOOPER_POLL_WAKE) {
                // The poll was awoken using wake() before the timeout expired
                // and no callbacks were executed and no other file descriptors were ready.
                SDL_Log("ALOOPER_POLL_WAKE");
            } else if (ret == ALOOPER_POLL_CALLBACK) {
                // Result from ALooper_pollOnce():
                // One or more callbacks were executed. The poll may also have been
                // explicitly woken by ALooper_wake().
                SDL_Log("ALOOPER_POLL_CALLBACK");
            } else if (ret == ALOOPER_POLL_TIMEOUT) {
                // Result from ALooper_pollOnce() and ALooper_pollAll():
                // The timeout expired. The poll may also have been explicitly woken by
                // ALooper_wake().
                SDL_Log("ALOOPER_POLL_TIMEOUT");
            } else if (ret == ALOOPER_POLL_ERROR) {
                // Result from ALooper_pollOnce() and ALooper_pollAll():
                // An error occurred. The poll may also have been explicitly woken by
                // ALooper_wake().
                SDL_Log("ALOOPER_POLL_ERROR");
            } else {
                SDL_Log("ALOOPER_POLL_???");
            }
#endif



        }

        SDL_RemoveHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
    }

    if (rc == SDL_APP_CONTINUE && !use_choreographer) {
        SDL_AddHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);

        Uint64 next_iteration = callback_rate_increment ? (SDL_GetTicksNS() + callback_rate_increment) : 0;

        while ((rc = GenericIterateMainCallbacks()) == SDL_APP_CONTINUE) {
            // !!! FIXME: this can be made more complicated if we decide to
            // !!! FIXME: optionally hand off callback responsibility to the
            // !!! FIXME: video subsystem (for example, if Wayland has a
            // !!! FIXME: protocol to drive an animation loop, maybe we hand
            // !!! FIXME: off to them here if/when the video subsystem becomes
            // !!! FIXME: initialized).

            // Try to run at whatever rate the hint requested. This makes this
            //  not eat all the CPU in simple things like loopwave. By
            //  default, we run as fast as possible, which means we'll clamp to
            //  vsync in common cases, and won't be restrained to vsync if the
            //  app is doing a benchmark or doesn't want to be, based on how
            // they've set up that window.
            if (callback_rate_increment == 0) {
                next_iteration = 0; // just clear the timer and run at the pace the video subsystem allows.
            } else {
                const Uint64 now = SDL_GetTicksNS();
                if (next_iteration > now) {  // Running faster than the limit, sleep a little.
                    SDL_DelayPrecise(next_iteration - now);
                } else {
                    next_iteration = now;  // if running behind, reset the timer. If right on time, `next_iteration` already equals `now`.
                }
                next_iteration += callback_rate_increment;
            }
        }

        SDL_RemoveHintCallback(SDL_HINT_MAIN_CALLBACK_RATE, MainCallbackRateHintChanged, NULL);
    }
    SDL_QuitMainCallbacks(rc);

    return (rc == SDL_APP_FAILURE) ? 1 : 0;
}

