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

#ifdef SDL_VIDEO_DRIVER_COCOA

#include "SDL_cocoamouse.h"
#include "SDL_cocoavideo.h"

#include "../../events/SDL_mouse_c.h"

#import <GameController/GameController.h>

#if 0
#define DEBUG_COCOAMOUSE
#endif

//#define USE_GCMOUSE_SCROLL

#ifdef DEBUG_COCOAMOUSE
#define DLog(fmt, ...) SDL_Log("%s: " fmt, SDL_FUNCTION, ##__VA_ARGS__)
#else
#define DLog(...) \
    do {          \
    } while (0)
#endif

@implementation NSCursor (InvisibleCursor)
+ (NSCursor *)invisibleCursor
{
    static NSCursor *invisibleCursor = NULL;
    if (!invisibleCursor) {
        const int size = 32;
        NSImage *cursorImage = [[NSImage alloc] initWithSize:NSMakeSize(size, size)];
        NSBitmapImageRep *imgrep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                           pixelsWide:size
                                                                           pixelsHigh:size
                                                                        bitsPerSample:8
                                                                      samplesPerPixel:4
                                                                             hasAlpha:YES
                                                                             isPlanar:NO
                                                                       colorSpaceName:NSDeviceRGBColorSpace
                                                                          bytesPerRow:(size * 4)
                                                                         bitsPerPixel:32];
        [cursorImage addRepresentation:imgrep];

        invisibleCursor = [[NSCursor alloc] initWithImage:cursorImage
                                                  hotSpot:NSZeroPoint];
    }

    return invisibleCursor;
}
@end

static SDL_Cursor *Cocoa_CreateAnimatedCursor(SDL_CursorFrameInfo *frames, int frame_count, int hot_x, int hot_y)
{
    @autoreleasepool {
        NSImage *nsimage;
        NSCursor *nscursor = NULL;
        SDL_Cursor *cursor = NULL;

        cursor = SDL_calloc(1, sizeof(*cursor));
        if (cursor) {
            SDL_CursorData *cdata = SDL_calloc(1, sizeof(*cdata) + (sizeof(*cdata->frames) * frame_count));
            if (!cdata) {
                SDL_free(cursor);
                return NULL;
            }

            cursor->internal = cdata;

            for (int i = 0; i < frame_count; ++i) {
                nsimage = MAC_CreateImage(frames[i].surface);
                if (nsimage) {
                    nscursor = [[NSCursor alloc] initWithImage:nsimage hotSpot:NSMakePoint(hot_x, hot_y)];
                }

                if (nscursor) {
                    ++cdata->num_cursors;
                    cdata->frames[i].cursor = (void *)CFBridgingRetain(nscursor);
                    cdata->frames[i].duration = frames[i].duration;
                } else {
                    for (int j = 0; j < i; ++j) {
                        CFBridgingRelease(cdata->frames[i].cursor);
                    }

                    SDL_free(cdata);
                    SDL_free(cursor);
                    cursor = NULL;
                    break;
                }
            }

            return cursor;
        }
    }

    return NULL;
}

static SDL_Cursor *Cocoa_CreateCursor(SDL_Surface *surface, int hot_x, int hot_y)
{
    SDL_CursorFrameInfo frame = {
        surface, 0
    };

    return Cocoa_CreateAnimatedCursor(&frame, 1, hot_x, hot_y);
}

/* there are .pdf files of some of the cursors we need, installed by default on macOS, but not available through NSCursor.
   If we can load them ourselves, use them, otherwise fallback to something standard but not super-great.
   Since these are under /System, they should be available even to sandboxed apps. */
static NSCursor *LoadHiddenSystemCursor(NSString *cursorName, SEL fallback)
{
    NSString *cursorPath = [@"/System/Library/Frameworks/ApplicationServices.framework/Versions/A/Frameworks/HIServices.framework/Versions/A/Resources/cursors" stringByAppendingPathComponent:cursorName];
    NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:[cursorPath stringByAppendingPathComponent:@"info.plist"]];
    // we can't do animation atm.  :/
    const int frames = (int)[[info valueForKey:@"frames"] integerValue];
    NSCursor *cursor;
    NSImage *image = [[NSImage alloc] initWithContentsOfFile:[cursorPath stringByAppendingPathComponent:@"cursor.pdf"]];
    if ((image == nil) || (image.isValid == NO)) {
        return [NSCursor performSelector:fallback];
    }

    if (frames > 1) {
#ifdef MAC_OS_VERSION_12_0 // same value as deprecated symbol.
        const NSCompositingOperation operation = NSCompositingOperationCopy;
#else
        const NSCompositingOperation operation = NSCompositeCopy;
#endif
        const NSSize cropped_size = NSMakeSize(image.size.width, (int)(image.size.height / frames));
        NSImage *cropped = [[NSImage alloc] initWithSize:cropped_size];
        if (cropped == nil) {
            return [NSCursor performSelector:fallback];
        }

        [cropped lockFocus];
        {
            const NSRect cropped_rect = NSMakeRect(0, 0, cropped_size.width, cropped_size.height);
            [image drawInRect:cropped_rect fromRect:cropped_rect operation:operation fraction:1];
        }
        [cropped unlockFocus];
        image = cropped;
    }

    cursor = [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint([[info valueForKey:@"hotx"] doubleValue], [[info valueForKey:@"hoty"] doubleValue])];
    return cursor;
}

static SDL_Cursor *Cocoa_CreateSystemCursor(SDL_SystemCursor id)
{
    @autoreleasepool {
        NSCursor *nscursor = NULL;
        SDL_Cursor *cursor = NULL;

        switch (id) {
        case SDL_SYSTEM_CURSOR_DEFAULT:
            nscursor = [NSCursor arrowCursor];
            break;
        case SDL_SYSTEM_CURSOR_TEXT:
            nscursor = [NSCursor IBeamCursor];
            break;
        case SDL_SYSTEM_CURSOR_CROSSHAIR:
            nscursor = [NSCursor crosshairCursor];
            break;
        case SDL_SYSTEM_CURSOR_WAIT: // !!! FIXME: this is more like WAITARROW
            nscursor = LoadHiddenSystemCursor(@"busybutclickable", @selector(arrowCursor));
            break;
        case SDL_SYSTEM_CURSOR_PROGRESS: // !!! FIXME: this is meant to be animated
            nscursor = LoadHiddenSystemCursor(@"busybutclickable", @selector(arrowCursor));
            break;
        case SDL_SYSTEM_CURSOR_NWSE_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthwestsoutheast", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_NESW_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenortheastsouthwest", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_EW_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizeeastwest", @selector(resizeLeftRightCursor));
            break;
        case SDL_SYSTEM_CURSOR_NS_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthsouth", @selector(resizeUpDownCursor));
            break;
        case SDL_SYSTEM_CURSOR_MOVE:
        case SDL_SYSTEM_CURSOR_ALL_SCROLL:
            nscursor = LoadHiddenSystemCursor(@"move", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_NOT_ALLOWED:
        case SDL_SYSTEM_CURSOR_NO_DROP:
            nscursor = [NSCursor operationNotAllowedCursor];
            break;
        case SDL_SYSTEM_CURSOR_POINTER:
            nscursor = [NSCursor pointingHandCursor];
            break;
        case SDL_SYSTEM_CURSOR_NW_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthwestsoutheast", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_N_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthsouth", @selector(resizeUpDownCursor));
            break;
        case SDL_SYSTEM_CURSOR_NE_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenortheastsouthwest", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_E_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizeeastwest", @selector(resizeLeftRightCursor));
            break;
        case SDL_SYSTEM_CURSOR_SE_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthwestsoutheast", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_S_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenorthsouth", @selector(resizeUpDownCursor));
            break;
        case SDL_SYSTEM_CURSOR_SW_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizenortheastsouthwest", @selector(closedHandCursor));
            break;
        case SDL_SYSTEM_CURSOR_W_RESIZE:
            nscursor = LoadHiddenSystemCursor(@"resizeeastwest", @selector(resizeLeftRightCursor));
            break;
        case SDL_SYSTEM_CURSOR_CONTEXT_MENU:
            nscursor = [NSCursor contextualMenuCursor];
            break;
        case SDL_SYSTEM_CURSOR_HELP:
            nscursor = LoadHiddenSystemCursor(@"help", @selector(arrowCursor));
            break;
        case SDL_SYSTEM_CURSOR_CELL:
            nscursor = LoadHiddenSystemCursor(@"cell", @selector(arrowCursor));
            break;
        case SDL_SYSTEM_CURSOR_VERTICAL_TEXT:
            nscursor = [NSCursor IBeamCursorForVerticalLayout];
            break;
        case SDL_SYSTEM_CURSOR_ALIAS:
            nscursor = [NSCursor dragLinkCursor];
            break;
        case SDL_SYSTEM_CURSOR_COPY:
            nscursor = [NSCursor dragCopyCursor];
            break;
        case SDL_SYSTEM_CURSOR_GRAB:
            nscursor = [NSCursor openHandCursor];
            break;
        case SDL_SYSTEM_CURSOR_GRABBING:
            nscursor = [NSCursor closedHandCursor];
            break;
        case SDL_SYSTEM_CURSOR_COL_RESIZE:
            nscursor = [NSCursor resizeLeftRightCursor];
            break;
        case SDL_SYSTEM_CURSOR_ROW_RESIZE:
            nscursor = [NSCursor resizeUpDownCursor];
            break;
        case SDL_SYSTEM_CURSOR_ZOOM_IN:
            nscursor = LoadHiddenSystemCursor(@"zoomin", @selector(zoomInCursor));
            break;
        case SDL_SYSTEM_CURSOR_ZOOM_OUT:
            nscursor = LoadHiddenSystemCursor(@"zoomout", @selector(zoomOutCursor));
            break;
        default:
            SDL_assert(!"Unknown system cursor");
            return NULL;
        }

        if (nscursor) {
            cursor = SDL_calloc(1, sizeof(*cursor));
            if (cursor) {
                SDL_CursorData *cdata = SDL_calloc(1, sizeof(*cdata) + sizeof(*cdata->frames));
                // We'll free it later, so retain it here
                cursor->internal = cdata;
                cdata->frames[0].cursor = (void *)CFBridgingRetain(nscursor);
                cdata->num_cursors = 1;
            }
        }

        return cursor;
    }
}

static SDL_Cursor *Cocoa_CreateDefaultCursor(void)
{
    SDL_SystemCursor id = SDL_GetDefaultSystemCursor();
    return Cocoa_CreateSystemCursor(id);
}

// GCMouse support for raw (unaccelerated) mouse input on macOS 11.0+
static id cocoa_mouse_connect_observer = nil;
static id cocoa_mouse_disconnect_observer = nil;
// Atomic for thread-safe access during high-frequency mouse input
static SDL_AtomicInt cocoa_gcmouse_relative_mode;
static bool cocoa_has_gcmouse = false;


#ifdef USE_GCMOUSE_SCROLL
static SDL_MouseWheelDirection cocoa_mouse_scroll_direction = SDL_MOUSEWHEEL_NORMAL;

static void Cocoa_UpdateGCMouseScrollDirection(void)
{
    Boolean keyExistsAndHasValidFormat = NO;
    Boolean naturalScrollDirection = CFPreferencesGetAppBooleanValue(
        CFSTR("com.apple.swipescrolldirection"),
        kCFPreferencesAnyApplication,
        &keyExistsAndHasValidFormat);
    if (!keyExistsAndHasValidFormat) {
        // Couldn't read the preference, assume natural scrolling direction
        naturalScrollDirection = YES;
    }
    if (naturalScrollDirection) {
        cocoa_mouse_scroll_direction = SDL_MOUSEWHEEL_FLIPPED;
    } else {
        cocoa_mouse_scroll_direction = SDL_MOUSEWHEEL_NORMAL;
    }
}
#endif

static bool Cocoa_SetGCMouseRelativeMode(bool enabled)
{
    SDL_SetAtomicInt(&cocoa_gcmouse_relative_mode, enabled ? 1 : 0);
    return true;
}

static void Cocoa_OnGCMouseButtonChanged(SDL_MouseID mouseID, Uint8 button,
                                         BOOL pressed)
{
    Uint64 timestamp = SDL_GetTicksNS();
    SDL_SendMouseButton(timestamp, SDL_GetMouseFocus(), mouseID, button,
                        pressed);
}

static void Cocoa_OnGCMouseConnected(GCMouse *mouse)
    API_AVAILABLE(macos(11.0))
{
    SDL_MouseID mouseID = (SDL_MouseID)(uintptr_t)mouse;

    SDL_AddMouse(mouseID, NULL);
    cocoa_has_gcmouse = true;

    // Sync with SDL's current relative mode state (may have been set before
    // GCMouse connected)
    SDL_Mouse *sdl_mouse = SDL_GetMouse();
    if (sdl_mouse && sdl_mouse->relative_mode) {
        SDL_SetAtomicInt(&cocoa_gcmouse_relative_mode, 1);
    }

    mouse.mouseInput.leftButton.pressedChangedHandler =
        ^(GCControllerButtonInput *button, float value, BOOL pressed) {
            Cocoa_OnGCMouseButtonChanged(mouseID, SDL_BUTTON_LEFT, pressed);
        };
    mouse.mouseInput.middleButton.pressedChangedHandler =
        ^(GCControllerButtonInput *button, float value, BOOL pressed) {
            Cocoa_OnGCMouseButtonChanged(mouseID, SDL_BUTTON_MIDDLE, pressed);
        };
    mouse.mouseInput.rightButton.pressedChangedHandler =
        ^(GCControllerButtonInput *button, float value, BOOL pressed) {
            Cocoa_OnGCMouseButtonChanged(mouseID, SDL_BUTTON_RIGHT, pressed);
        };

    int auxiliary_button = SDL_BUTTON_X1;
    for (GCControllerButtonInput *btn in mouse.mouseInput.auxiliaryButtons) {
        const int current_button = auxiliary_button;
        btn.pressedChangedHandler =
            ^(GCControllerButtonInput *button, float value, BOOL pressed) {
                Cocoa_OnGCMouseButtonChanged(mouseID, current_button, pressed);
            };
        ++auxiliary_button;
    }

    mouse.mouseInput.mouseMovedHandler =
        ^(GCMouseInput *mouseInput, float deltaX, float deltaY) {
            if (Cocoa_GCMouseRelativeMode()) {
                // Skip raw input if user wants system-scaled (accelerated) deltas
                SDL_Mouse *m = SDL_GetMouse();
                if (m && m->enable_relative_system_scale) {
                    return;
                }
                Uint64 timestamp = SDL_GetTicksNS();
                SDL_SendMouseMotion(timestamp, SDL_GetMouseFocus(), mouseID,
                                    true, deltaX, -deltaY);
            }
        };

    #ifdef USE_GCMOUSE_SCROLL
    /*
    18/04/2026
    There seems to be a bug in the CGMouse API, at least when using some mouse types.
    An event is fired only for the first scroll in one direction. Repeated 1-step
    scrolls in the same direction do not raise an event.
    Observed on macOS 26.3.1 with 2 different USB mice.
    */
    mouse.mouseInput.scroll.valueChangedHandler =
        ^(GCControllerDirectionPad *dpad, float xValue, float yValue) {
            DLog("GCMouse scroll: %f, %f", xValue, yValue);
            Uint64 timestamp = SDL_GetTicksNS();
            float vertical = yValue;
            float horizontal = xValue;

            if (cocoa_mouse_scroll_direction == SDL_MOUSEWHEEL_FLIPPED) {
                vertical = -vertical;
                horizontal = -horizontal;
            }
            SDL_SendMouseWheel(timestamp, SDL_GetMouseFocus(), mouseID,
                               horizontal, vertical,
                               cocoa_mouse_scroll_direction);
        };
    Cocoa_UpdateGCMouseScrollDirection();
    #endif // USE_GCMOUSE_SCROLL
    
    // Use high-priority queue for low-latency input
    dispatch_queue_t queue = dispatch_queue_create("org.libsdl.input.mouse",
                                                   DISPATCH_QUEUE_SERIAL);
    dispatch_set_target_queue(queue,
        dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0));
    mouse.handlerQueue = queue;
}

static void Cocoa_OnGCMouseDisconnected(GCMouse *mouse)
    API_AVAILABLE(macos(11.0))
{
    SDL_MouseID mouseID = (SDL_MouseID)(uintptr_t)mouse;

    mouse.mouseInput.mouseMovedHandler = nil;
    mouse.mouseInput.leftButton.pressedChangedHandler = nil;
    mouse.mouseInput.middleButton.pressedChangedHandler = nil;
    mouse.mouseInput.rightButton.pressedChangedHandler = nil;
    mouse.mouseInput.scroll.valueChangedHandler = nil;

    for (GCControllerButtonInput *button in mouse.mouseInput.auxiliaryButtons) {
        button.pressedChangedHandler = nil;
    }

    SDL_RemoveMouse(mouseID);

    // Check if any GCMouse devices remain
    if (@available(macOS 11.0, *)) {
        cocoa_has_gcmouse = ([GCMouse mice].count > 0);
    }
}

void Cocoa_InitGCMouse(void)
{
    if (!SDL_GetHintBoolean(SDL_HINT_MAC_USE_GCMOUSE, false)) {
        return;
    }

    @autoreleasepool {
        // These APIs are available starting in macOS Big Sur, but we don't enable
        // GCMouse until Sonoma due to broken motion and button events on MacBooks
        // running Monterey and Ventura.
        if (@available(macOS 14.0, *)) {
            NSNotificationCenter *center = [NSNotificationCenter defaultCenter];

            cocoa_mouse_connect_observer = [center
                addObserverForName:GCMouseDidConnectNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification *note) {
                            GCMouse *mouse = note.object;
                            Cocoa_OnGCMouseConnected(mouse);
                        }];

            cocoa_mouse_disconnect_observer = [center
                addObserverForName:GCMouseDidDisconnectNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification *note) {
                            GCMouse *mouse = note.object;
                            Cocoa_OnGCMouseDisconnected(mouse);
                        }];

            // Enumerate already-connected mice
            for (GCMouse *mouse in [GCMouse mice]) {
                Cocoa_OnGCMouseConnected(mouse);
            }
        }
    }
}

bool Cocoa_GCMouseRelativeMode(void)
{
    return SDL_GetAtomicInt(&cocoa_gcmouse_relative_mode) != 0;
}

bool Cocoa_HasGCMouse(void)
{
    return cocoa_has_gcmouse;
}

void Cocoa_QuitGCMouse(void)
{
    @autoreleasepool {
        if (@available(macOS 14.0, *)) {
            NSNotificationCenter *center = [NSNotificationCenter defaultCenter];

            if (cocoa_mouse_connect_observer) {
                [center removeObserver:cocoa_mouse_connect_observer
                                  name:GCMouseDidConnectNotification
                                object:nil];
                cocoa_mouse_connect_observer = nil;
            }

            if (cocoa_mouse_disconnect_observer) {
                [center removeObserver:cocoa_mouse_disconnect_observer
                                  name:GCMouseDidDisconnectNotification
                                object:nil];
                cocoa_mouse_disconnect_observer = nil;
            }

            for (GCMouse *mouse in [GCMouse mice]) {
                Cocoa_OnGCMouseDisconnected(mouse);
            }

            cocoa_has_gcmouse = false;
            SDL_SetAtomicInt(&cocoa_gcmouse_relative_mode, 0);
        }
    }
}

static void Cocoa_FreeCursor(SDL_Cursor *cursor)
{
    @autoreleasepool {
        SDL_CursorData *cdata = cursor->internal;
        if (cdata->frameTimer) {
            [cdata->frameTimer invalidate];
        }
        for (int i = 0; i < cdata->num_cursors; ++i) {
            CFBridgingRelease(cdata->frames[i].cursor);
        }
        SDL_free(cdata);
        SDL_free(cursor);
    }
}

static bool Cocoa_ShowCursor(SDL_Cursor *cursor)
{
    @autoreleasepool {
        SDL_VideoDevice *device = SDL_GetVideoDevice();
        SDL_Window *window = (device ? device->windows : NULL);

        if (cursor != NULL) {
            SDL_CursorData *cdata = cursor->internal;
            cdata->current_frame = 0;
            if (cdata->frameTimer) {
                [cdata->frameTimer invalidate];
                cdata->frameTimer = nil;
            }
        }

        for (; window != NULL; window = window->next) {
            SDL_CocoaWindowData *data = (__bridge SDL_CocoaWindowData *)window->internal;
            if (data) {
                NSWindow *nsWindow = data.nswindow;

                dispatch_async(dispatch_get_main_queue(), ^{
                    [nsWindow invalidateCursorRectsForView: [nsWindow contentView]];
                });
            }
        }
        return true;
    }
}

static bool Cocoa_WarpMouseGlobal(float x, float y)
{
    CGPoint point;
    SDL_Mouse *mouse = SDL_GetMouse();
    if (mouse->focus) {
        SDL_CocoaWindowData *data = (__bridge SDL_CocoaWindowData *)mouse->focus->internal;
        if ([data.listener isMovingOrFocusClickPending]) {
            DLog("Postponing warp, window being moved or focused.");
            [data.listener setPendingMoveX:x Y:y];
            return true;
        }
    }
    point = CGPointMake(x, y);

    Cocoa_HandleMouseWarp(point.x, point.y);

    CGWarpMouseCursorPosition(point);

    /* CGWarpMouse causes a short delay by default, which is preventable by
     * Calling this directly after. CGSetLocalEventsSuppressionInterval can also
     * prevent it, but it's deprecated as macOS 10.6.
     */
    if (!mouse->relative_mode) {
        CGAssociateMouseAndMouseCursorPosition(YES);
    }

    /* CGWarpMouseCursorPosition doesn't generate a window event, unlike our
     * other implementations' APIs. Send what's appropriate.
     */
    if (!mouse->relative_mode) {
        SDL_CocoaVideoData *videodata = (__bridge SDL_CocoaVideoData *)SDL_GetVideoDevice()->internal;
        SDL_Window *win = Cocoa_GetWindowAtPoint(NSMakePoint(x, videodata.mainDisplayHeight - y));
        SDL_SetMouseFocus(win);
        if (win) {
            int wx, wy;
            SDL_RelativeToGlobalForWindow(win, win->x, win->y, &wx, &wy);
            SDL_assert(win == mouse->focus);
            SDL_SendMouseMotion(0, win, SDL_GLOBAL_MOUSE_ID, false, x - wx, y - wy);
        }
    }

    return true;
}

static bool Cocoa_WarpMouse(SDL_Window *window, float x, float y)
{
    int wx, wy;
    SDL_RelativeToGlobalForWindow(window, window->x, window->y, &wx, &wy);
    return Cocoa_WarpMouseGlobal(wx + x, wy + y);
}

static bool Cocoa_SetRelativeMouseMode(bool enabled)
{
    CGError result;
    SDL_Mouse *mouse = SDL_GetMouse();

    // Update GCMouse relative mode state if available
    if (Cocoa_HasGCMouse()) {
        Cocoa_SetGCMouseRelativeMode(enabled);
    }

    if (enabled) {
        SDL_Window *window = SDL_GetKeyboardFocus();
        if (window) {
            /* We will re-apply the relative mode when the window finishes
             * being moved, if it is being moved right now.
             */
            SDL_CocoaWindowData *data =
                (__bridge SDL_CocoaWindowData *)window->internal;
            if ([data.listener isMovingOrFocusClickPending]) {
                return true;
            }

            // Make sure the mouse isn't at the corner of the window, as this
            // can confuse things if macOS thinks a window resize is happening
            // on the first click.
            const CGPoint point = CGPointMake(
                (float)(window->x + (window->w / 2)),
                (float)(window->y + (window->h / 2)));
            Cocoa_HandleMouseWarp(point.x, point.y);

            SDL_MouseData *mousedriverdata = (SDL_MouseData *)mouse->internal;
            if (mousedriverdata) {
                mousedriverdata->justEnabledRelative = true;
            }

            CGWarpMouseCursorPosition(point);
        }
        DLog("Turning on.");
        result = CGAssociateMouseAndMouseCursorPosition(NO);
    } else {
        DLog("Turning off.");
        result = CGAssociateMouseAndMouseCursorPosition(YES);
    }
    if (result != kCGErrorSuccess) {
        return SDL_SetError("CGAssociateMouseAndMouseCursorPosition() failed");
    }

    /* The hide/unhide calls are redundant most of the time, but they fix
     * https://bugzilla.libsdl.org/show_bug.cgi?id=2550
     */
    if (enabled && mouse->relative_mode_hide_cursor) {
        [NSCursor hide];
    } else {
        [NSCursor unhide];
    }
    return true;
}

static bool Cocoa_CaptureMouse(SDL_Window *window)
{
    /* our Cocoa event code already tracks the mouse outside the window,
        so all we have to do here is say "okay" and do what we always do. */
    return true;
}

static SDL_MouseButtonFlags Cocoa_GetGlobalMouseState(float *x, float *y)
{
    const NSUInteger cocoaButtons = [NSEvent pressedMouseButtons];
    const NSPoint cocoaLocation = [NSEvent mouseLocation];
    SDL_MouseButtonFlags result = 0;
    SDL_VideoDevice *device = SDL_GetVideoDevice();
    SDL_CocoaVideoData *videodata = (__bridge SDL_CocoaVideoData *)device->internal;

    *x = cocoaLocation.x;
    *y = (videodata.mainDisplayHeight - cocoaLocation.y);

    result |= (cocoaButtons & (1 << 0)) ? SDL_BUTTON_LMASK : 0;
    result |= (cocoaButtons & (1 << 1)) ? SDL_BUTTON_RMASK : 0;
    result |= (cocoaButtons & (1 << 2)) ? SDL_BUTTON_MMASK : 0;
    result |= (cocoaButtons & (1 << 3)) ? SDL_BUTTON_X1MASK : 0;
    result |= (cocoaButtons & (1 << 4)) ? SDL_BUTTON_X2MASK : 0;

    return result;
}

bool Cocoa_InitMouse(SDL_VideoDevice *_this)
{
    NSPoint location;
    SDL_Mouse *mouse = SDL_GetMouse();
    SDL_MouseData *data = (SDL_MouseData *)SDL_calloc(1, sizeof(SDL_MouseData));
    if (data == NULL) {
        return false;
    }

    mouse->internal = data;
    mouse->CreateCursor = Cocoa_CreateCursor;
    mouse->CreateAnimatedCursor = Cocoa_CreateAnimatedCursor;
    mouse->CreateSystemCursor = Cocoa_CreateSystemCursor;
    mouse->ShowCursor = Cocoa_ShowCursor;
    mouse->FreeCursor = Cocoa_FreeCursor;
    mouse->WarpMouse = Cocoa_WarpMouse;
    mouse->WarpMouseGlobal = Cocoa_WarpMouseGlobal;
    mouse->SetRelativeMouseMode = Cocoa_SetRelativeMouseMode;
    mouse->CaptureMouse = Cocoa_CaptureMouse;
    mouse->GetGlobalMouseState = Cocoa_GetGlobalMouseState;

    SDL_SetDefaultCursor(Cocoa_CreateDefaultCursor());

    location = [NSEvent mouseLocation];
    data->lastMoveX = location.x;
    data->lastMoveY = location.y;
    return true;
}

static void Cocoa_HandleTitleButtonEvent(SDL_VideoDevice *_this, NSEvent *event)
{
    SDL_Window *window;
    NSWindow *nswindow = [event window];

    /* You might land in this function before SDL_Init if showing a message box.
       Don't dereference a NULL pointer if that happens. */
    if (_this == NULL) {
        return;
    }

    for (window = _this->windows; window; window = window->next) {
        SDL_CocoaWindowData *data = (__bridge SDL_CocoaWindowData *)window->internal;
        if (data && data.nswindow == nswindow) {
            switch ([event type]) {
            case NSEventTypeLeftMouseDown:
            case NSEventTypeRightMouseDown:
            case NSEventTypeOtherMouseDown:
                [data.listener setFocusClickPending:[event buttonNumber]];
                break;
            case NSEventTypeLeftMouseUp:
            case NSEventTypeRightMouseUp:
            case NSEventTypeOtherMouseUp:
                [data.listener clearFocusClickPending:[event buttonNumber]];
                break;
            default:
                break;
            }
            break;
        }
    }
}

static NSWindow *Cocoa_MouseFocus;

NSWindow *Cocoa_GetMouseFocus(void)
{
    return Cocoa_MouseFocus;
}

static void Cocoa_ReconcileButtonState(NSEvent *event)
{
    // Send mouse up events for any buttons that are no longer pressed
    Uint32 buttons = SDL_GetMouseState(NULL, NULL);
    if (buttons && ![NSEvent pressedMouseButtons]) {
        Uint8 button = SDL_BUTTON_LEFT;
        while (buttons) {
            if (buttons & 0x01) {
                SDL_SendMouseButton(Cocoa_GetEventTimestamp([event timestamp]), SDL_GetMouseFocus(), SDL_GLOBAL_MOUSE_ID, button, false);
            }
            ++button;
            buttons >>= 1;
        }
    }
}

void Cocoa_HandleMouseEvent(SDL_VideoDevice *_this, NSEvent *event)
{
    SDL_MouseID mouseID = SDL_DEFAULT_MOUSE_ID;
    SDL_Mouse *mouse;
    SDL_MouseData *data;
    NSPoint location;
    CGFloat lastMoveX, lastMoveY;
    float deltaX, deltaY;
    bool seenWarp;

    // All events except NSEventTypeMouseExited can only happen if the window
    // has mouse focus, so we'll always set the focus even if we happen to miss
    // NSEventTypeMouseEntered, which apparently happens if the window is
    // created under the mouse on macOS 12.7.  But, only set the focus if
    // the event actually has a non-NULL window, otherwise what would happen
    // is that after an NSEventTypeMouseEntered there would sometimes be
    // NSEventTypeMouseMoved without a window causing us to suppress subsequent
    // mouse move events.
    NSEventType event_type = [event type];
    if (event_type == NSEventTypeMouseExited) {
        Cocoa_MouseFocus = NULL;
    } else {
        if ([event window] != NULL) {
            Cocoa_MouseFocus = [event window];
            Cocoa_ReconcileButtonState(event);
        }
    }

    switch (event_type) {
    case NSEventTypeMouseEntered:
    case NSEventTypeMouseExited:
        // Focus is handled above
        return;

    case NSEventTypeMouseMoved:
    case NSEventTypeLeftMouseDragged:
    case NSEventTypeRightMouseDragged:
    case NSEventTypeOtherMouseDragged:
        break;

    case NSEventTypeLeftMouseDown:
    case NSEventTypeLeftMouseUp:
    case NSEventTypeRightMouseDown:
    case NSEventTypeRightMouseUp:
    case NSEventTypeOtherMouseDown:
    case NSEventTypeOtherMouseUp:
        if ([event window]) {
            NSRect windowRect = [[[event window] contentView] frame];
            if (!NSMouseInRect([event locationInWindow], windowRect, NO)) {
                Cocoa_HandleTitleButtonEvent(_this, event);
                return;
            }
        }
        return;

    default:
        // Ignore any other events.
        return;
    }

    mouse = SDL_GetMouse();
    data = (SDL_MouseData *)mouse->internal;
    if (!data) {
        return; // can happen when returning from fullscreen Space on shutdown
    }

    if (data->seenWarp && mouse->relative_mode) {
        CGEventRef cgevent = [event CGEvent];
        if (cgevent) {
            const CGPoint where = CGEventGetLocation(cgevent);
            if ([event timestamp] < data->lastWarpTime + 0.25 &&
                (SDL_fabs(where.x - data->lastWarpX) > 1.0 || SDL_fabs(where.y - data->lastWarpY) > 1.0)) {
                // This is mouse motion that was queued before our warp, ignore it
                return;
            }
        }
    }

    seenWarp = data->seenWarp;
    data->seenWarp = NO;

    if (data->justEnabledRelative) {
        data->justEnabledRelative = false;
        return;  // dump the first event back.
    }

    location = [NSEvent mouseLocation];
    lastMoveX = data->lastMoveX;
    lastMoveY = data->lastMoveY;
    data->lastMoveX = location.x;
    data->lastMoveY = location.y;
    DLog("Last seen mouse: (%g, %g)", location.x, location.y);

    // Non-relative movement is handled in -[SDL3Cocoa_WindowListener mouseMoved:]
    if (!mouse->relative_mode) {
        return;
    }

    // When GCMouse is active in relative mode, it handles motion events
    // directly with raw (unaccelerated) deltas. Skip NSEvent-based motion
    // unless the user wants system-scaled (accelerated) input.
    if (Cocoa_HasGCMouse() && Cocoa_GCMouseRelativeMode()) {
        if (!mouse->enable_relative_system_scale) {
            // GCMouse is providing raw input, skip NSEvent deltas
            return;
        }
        // SYSTEM_SCALE is enabled: use NSEvent accelerated deltas instead
    }

    // Ignore events that aren't inside the client area (i.e. title bar.)
    if ([event window]) {
        NSRect windowRect = [[[event window] contentView] frame];
        if (!NSMouseInRect([event locationInWindow], windowRect, NO)) {
            return;
        }
    }

    deltaX = [event deltaX];
    deltaY = [event deltaY];

    if (seenWarp) {
        SDL_CocoaVideoData *videodata = (__bridge SDL_CocoaVideoData *)_this->internal;
        deltaX += (lastMoveX - data->lastWarpX);
        deltaY += ((videodata.mainDisplayHeight - lastMoveY) - data->lastWarpY);

        DLog("Motion was (%g, %g), offset to (%g, %g)", [event deltaX],
             [event deltaY], deltaX, deltaY);
    }

    SDL_SendMouseMotion(Cocoa_GetEventTimestamp([event timestamp]),
                        mouse->focus, mouseID, true, deltaX, deltaY);
}

void Cocoa_HandleMouseWheel(SDL_Window *window, NSEvent *event)
{
    #ifdef USE_GCMOUSE_SCROLL
    // GCMouse handles scroll events directly, skip NSEvent path to avoid duplicates
    if (Cocoa_HasGCMouse()) {
        return;
    }
    #endif

    SDL_MouseID mouseID = SDL_DEFAULT_MOUSE_ID;
    SDL_MouseWheelDirection direction;
    CGFloat x, y;

    direction = SDL_MOUSEWHEEL_NORMAL;

    if ([event isDirectionInvertedFromDevice] == YES) {
        direction = SDL_MOUSEWHEEL_FLIPPED;
    }

    if ([event hasPreciseScrollingDeltas]) {
        x = -[event scrollingDeltaX] * 0.1f;
        y = [event scrollingDeltaY] * 0.1f;
    } else {
        x = -[event deltaX];
        y = [event deltaY];
        if (x > 0) {
            x = SDL_ceil(x);
        } else if (x < 0) {
            x = SDL_floor(x);
        }
        if (y > 0) {
            y = SDL_ceil(y);
        } else if (y < 0) {
            y = SDL_floor(y);
        }
    }

    SDL_SendMouseWheel(Cocoa_GetEventTimestamp([event timestamp]), window, mouseID, x, y, direction);
}

void Cocoa_HandleMouseWarp(CGFloat x, CGFloat y)
{
    /* This makes Cocoa_HandleMouseEvent ignore the delta caused by the warp,
     * since it gets included in the next movement event.
     */
    SDL_MouseData *data = (SDL_MouseData *)SDL_GetMouse()->internal;
    data->lastWarpX = x;
    data->lastWarpY = y;
    data->lastWarpTime = [[NSProcessInfo processInfo] systemUptime];
    data->seenWarp = true;

    DLog("(%g, %g)", x, y);
}

void Cocoa_QuitMouse(SDL_VideoDevice *_this)
{
}

#endif // SDL_VIDEO_DRIVER_COCOA
