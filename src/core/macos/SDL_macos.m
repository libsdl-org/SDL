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

#if defined(SDL_PLATFORM_MACOS)

#include <AppKit/NSRunningApplication.h>
#include <AppKit/NSWorkspace.h>
#include <unistd.h>

#if (__MAC_OS_X_VERSION_MAX_ALLOWED >= 270000) && defined(SDL_JOYSTICK_MFI)

#import <GameController/GameController.h>

// Returns true if the application is us or an application bundled inside ours (e.g. a Chromium embedded helper)
static bool MAC_IsCurrentApplication(NSRunningApplication *app)
{
    if (app && app.processIdentifier == getpid()) {
        return true;
    }

    if (NSBundle.mainBundle.bundleIdentifier) {
        NSString *ours = NSBundle.mainBundle.bundleURL.URLByStandardizingPath.path;
        NSString *theirs = app.bundleURL.URLByStandardizingPath.path;
        if (ours && theirs) {
            return [theirs hasPrefix:[ours stringByAppendingString:@"/"]];
        }
    }
    return false;
}

// Returns true if the process was launched by us
static bool MAC_IsLaunchedProcess(pid_t pid)
{
    const char *hint = SDL_GetHint("SDL_LAUNCHED_PROCESSES");
    if (!hint) {
        return false;
    }

    const char *spot = hint;
    while (*spot) {
        char *end = NULL;
        long value = SDL_strtol(spot, &end, 10);
        if (end == spot) {
            // Skip separators and anything else that isn't a number
            ++spot;
            continue;
        }
        if (value == pid) {
            return true;
        }
        spot = end;
    }
    return false;
}

bool MAC_SystemGuideButtonAvailable(void)
{
    if (@available(macOS 27.0, *)) {
        static GCControllerHomeButtonSettingsManager *manager;

        if (!manager) {
            manager = [[GCControllerHomeButtonSettingsManager alloc] init];
        }

        NSRunningApplication *frontmost = [NSWorkspace sharedWorkspace].frontmostApplication;
        bool active = false, launched_active = false;
        if (frontmost) {
            active = MAC_IsCurrentApplication(frontmost);
            if (!active) {
                launched_active = MAC_IsLaunchedProcess(frontmost.processIdentifier);
            }
        }

        if (active || launched_active) {
            GCControllerHomeButtonSettingInAppAction action = [manager readControllerHomeButtonInAppActionWithError:nil];
            switch (action) {
            case GCControllerHomeButtonSettingInAppActionDefault:
            case GCControllerHomeButtonSettingInAppActionUnavailable:
                // Find out what the system will do with this button press
                switch ([manager readControllerHomeButtonSystemActionWithError:nil]) {
                case GCControllerHomeButtonSettingSystemActionOther:
                    // The system will open some other application when the guide button is pressed
                    return false;
                case GCControllerHomeButtonSettingSystemActionOpenCurrentApplication:
                    if (active) {
                        // The system does nothing if we're in front, so we can use the button
                        return true;
                    } else {
                        // The system will handle the press for our launched processes
                        // (either bring us to the front or bring up the Apple Game Overlay)
                        return false;
                    }
                default:
                    // We can't tell, or the system doesn't interpret the guide button
                    return true;
                }
            default:
                // We have access to the guide button
                return true;
            }
        } else {
            GCControllerHomeButtonSettingSystemAction action = [manager readControllerHomeButtonSystemActionWithError:nil];
            switch (action) {
            case GCControllerHomeButtonSettingSystemActionOther:
                // The system will open some other application when the guide button is pressed
                return false;
            case GCControllerHomeButtonSettingSystemActionOpenCurrentApplication:
                // The system will bring this application to the foreground when the guide button is pressed
                return false;
            default:
                // We can't tell, or the system doesn't interpret the guide button
                return true;
            }
        }
    }
    return true;
}

#else

bool MAC_SystemGuideButtonAvailable(void)
{
    // We can't tell, just let it through
    return true;
}

#endif // __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000 && SDL_JOYSTICK_MFI

#endif // SDL_PLATFORM_MACOS
