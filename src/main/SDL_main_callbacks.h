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

#ifndef SDL_main_callbacks_h_
#define SDL_main_callbacks_h_

bool SDL_HasMainCallbacks(void);
SDL_AppResult SDL_InitMainCallbacks(int argc, char *argv[], SDL_AppInit_func appinit, SDL_AppIterate_func _appiter, SDL_AppEvent_func _appevent, SDL_AppQuit_func _appquit);
SDL_AppResult SDL_IterateMainCallbacks(bool pump_events);
void SDL_QuitMainCallbacks(SDL_AppResult result);

typedef struct SDL_MainCallbackRate
{
    Uint64 increment;           // nanoseconds between iterations, 0 if not limited
    bool waitevent;             // only iterate when there are events
    Sint32 waitevent_timeout;   // milliseconds to wait for events, -1 to wait forever
} SDL_MainCallbackRate;

const SDL_MainCallbackRate *SDL_GetMainCallbackRate(void);

// Returns true if SDL_HINT_MAIN_CALLBACK_RATE changed since the last call
bool SDL_MainCallbackRateChanged(void);

// How long to wait until the next SDL_AppIterate() call
Uint64 SDL_GetMainCallbackIterationDelay(void);

// Returns true if we should call SDL_AppIterate() now
bool SDL_IsMainCallbackIterationDue(void);

// This lets some platforms do platform-specific magic in response to SDL_EVENT_TERMINATING. Can change current AppResult if necessary, or maybe terminate the process without returning.
void SDL_MainCallbacksSawEventTerminating(SDL_AtomicInt *apprc);

// Check args and call the main function
extern int SDL_CallMainFunction(int argc, char *argv[], SDL_main_func mainFunction);

#endif // SDL_main_callbacks_h_
