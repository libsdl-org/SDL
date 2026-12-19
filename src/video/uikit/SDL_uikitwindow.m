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

#ifdef SDL_VIDEO_DRIVER_UIKIT

#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../../events/SDL_events_c.h"

#include "SDL_uikitvideo.h"
#include "SDL_uikitevents.h"
#include "SDL_uikitmodes.h"
#include "SDL_uikitwindow.h"
#include "SDL_uikitappdelegate.h"
#include "SDL_uikitview.h"
#include "SDL_uikitopenglview.h"
#include "SDL_UIKitBridge-objc.h"

#include <Foundation/Foundation.h>

@implementation SDL_UIKitWindowData

@synthesize uiwindow;
@synthesize viewcontroller;
@synthesize views;

- (instancetype)init
{
    if ((self = [super init])) {
        views = [NSMutableArray new];
    }

    return self;
}

@end

// Return whether a window can take input, e.g. it isn't on a non-interactive external display
static bool UIKit_IsFocusableWindow(UIWindow *uiwindow)
{
#ifdef SDL_PLATFORM_VISIONOS
    return true;
#else
    if (@available(iOS 13.0, tvOS 13.0, *)) {
        UIWindowScene *scene = uiwindow.windowScene;
        if (scene) {
            return [scene.session.role isEqualToString:UIWindowSceneSessionRoleApplication];
        }
    }
    return (uiwindow.screen == [UIScreen mainScreen]);
#endif
}

static SDL_Window *UIKit_GetSDLWindow(UIWindow *uiwindow)
{
    SDL_VideoDevice *_this = SDL_GetVideoDevice();
    if (_this) {
        for (SDL_Window *window = _this->windows; window; window = window->next) {
            SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
            if (data && data.uiwindow == uiwindow) {
                return window;
            }
        }
    }
    return NULL;
}

#ifdef SDL_PLATFORM_VISIONOS
static SDL_Window *UIKit_GetSDLWindowForScene(UIWindowScene *scene)
{
    SDL_VideoDevice *_this = SDL_GetVideoDevice();
    if (_this && scene) {
        for (SDL_Window *window = _this->windows; window; window = window->next) {
            SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
            if (data && data.uiwindow.windowScene == scene) {
                return window;
            }
        }
    }
    return NULL;
}
#endif

static id SDL_BecomeKeyObserver;
static id SDL_ResignKeyObserver;

// Track keyboard focus with the key window of scenes that can take input
void UIKit_InitWindowFocus(void)
{
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];

    SDL_BecomeKeyObserver = [center addObserverForName:UIWindowDidBecomeKeyNotification
                                                object:nil
                                                 queue:nil
                                            usingBlock:^(NSNotification *notification) {
        UIWindow *uiwindow = (UIWindow *)notification.object;
        SDL_Window *window = UIKit_GetSDLWindow(uiwindow);
#ifdef SDL_PLATFORM_VISIONOS
        if (!window) {
            // The uiwindow may be an ornament that has become key in the scene
            window = UIKit_GetSDLWindowForScene(uiwindow.windowScene);
            if (!window) {
                // A different scene without an SDL window has become key
                SDL_SetKeyboardFocus(NULL);
                return;
            }
        }
#endif
        if (window && UIKit_IsFocusableWindow(uiwindow)) {
            SDL_SetKeyboardFocus(window);
        }
    }];

    SDL_ResignKeyObserver = [center addObserverForName:UIWindowDidResignKeyNotification
                                                object:nil
                                                 queue:nil
                                            usingBlock:^(NSNotification *notification) {
        UIWindow *uiwindow = (UIWindow *)notification.object;
        SDL_Window *window = UIKit_GetSDLWindow(uiwindow);
        if (window && SDL_GetKeyboardFocus() == window) {
#ifdef SDL_PLATFORM_VISIONOS
            if (uiwindow.windowScene.activationState == UISceneActivationStateForegroundActive) {
                // The key window may be moving to one of our ornaments, so keep focus on this window
                return;
            }
#endif
            SDL_SetKeyboardFocus(NULL);
        }
    }];
}

void UIKit_QuitWindowFocus(void)
{
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];

    if (SDL_BecomeKeyObserver) {
        [center removeObserver:SDL_BecomeKeyObserver];
        SDL_BecomeKeyObserver = nil;
    }
    if (SDL_ResignKeyObserver) {
        [center removeObserver:SDL_ResignKeyObserver];
        SDL_ResignKeyObserver = nil;
    }
}

static bool SetupWindowData(SDL_VideoDevice *_this, SDL_Window *window, UIWindow *uiwindow, SDL_PropertiesID create_props, bool created)
{
    SDL_UIKitWindowData *data = [[SDL_UIKitWindowData alloc] init];
    if (!data) {
        return SDL_OutOfMemory();
    }
    window->internal = (SDL_WindowData *)CFBridgingRetain(data);

    // Set the uiwindow before getting the display, in case the window was placed in a different scene
    data.uiwindow = uiwindow;

    SDL_VideoDisplay *display = SDL_GetVideoDisplayForWindow(window);
    SDL_UIKitDisplayData *displaydata = (__bridge SDL_UIKitDisplayData *)display->internal;

#ifdef SDL_PLATFORM_VISIONOS
    CGRect frame = UIKit_ComputeViewFrame(window);
#else
    CGRect frame = UIKit_ComputeViewFrame(window, displaydata.uiscreen);
#endif

    int width = (int)frame.size.width;
    int height = (int)frame.size.height;

#ifndef SDL_PLATFORM_VISIONOS
    if (!UIKit_IsInternalScreen(displaydata.uiscreen)) {
        window->flags &= ~SDL_WINDOW_RESIZABLE;   // window is NEVER resizable
        window->flags &= ~SDL_WINDOW_INPUT_FOCUS; // never has input focus
        window->flags |= SDL_WINDOW_BORDERLESS;   // never has a status bar.
    }
#endif

#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
    if (UIKit_IsInternalScreen(displaydata.uiscreen)) {
        NSUInteger orients = UIKit_GetSupportedOrientations(window);
        BOOL supportsLandscape = (orients & UIInterfaceOrientationMaskLandscape) != 0;
        BOOL supportsPortrait = (orients & (UIInterfaceOrientationMaskPortrait | UIInterfaceOrientationMaskPortraitUpsideDown)) != 0;

        // Make sure the width/height are oriented correctly
        if ((width > height && !supportsLandscape) || (height > width && !supportsPortrait)) {
            int temp = width;
            width = height;
            height = temp;
        }
    }
#endif // !SDL_PLATFORM_TVOS

#if 0 // Don't set the x/y position, it's already placed on a display
    window->x = 0;
    window->y = 0;
#endif
    window->w = width;
    window->h = height;

    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    SDL_SetPointerProperty(props, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, (__bridge void *)data.uiwindow);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_UIKIT_METAL_VIEW_TAG_NUMBER, SDL_METALVIEW_TAG);

#ifdef SDL_PLATFORM_VISIONOS
    const char *settings = SDL_GetStringProperty(create_props, SDL_PROP_WINDOW_CREATE_VISIONOS_SETTINGS_STRING, NULL);
    if (settings) {
        data.settings = [NSString stringWithUTF8String:settings];
    } else {
        data.settings = nil;
    }
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_VISIONOS_SETTINGS_STRING, settings);
#endif

    /* The View Controller will handle rotating the view when the device
     * orientation changes. This will trigger resize events, if appropriate. */
    data.viewcontroller = [[SDL_uikitviewcontroller alloc] initWithSDLWindow:window];

    /* The window will initially contain a generic view so resizes, touch events,
     * etc. can be handled without an active OpenGL view/context. */
    SDL_uikitview *view = [[SDL_uikitview alloc] initWithFrame:frame];

    /* Sets this view as the controller's view, and adds the view to the window
     * hierarchy. */
    [view setSDLWindow:window];

    // Apply the initial resizable flag to the window scene's size restrictions
    UIKit_SetWindowResizable(_this, window, (window->flags & SDL_WINDOW_RESIZABLE) != 0);

    return true;
}

bool UIKit_CreateWindow(SDL_VideoDevice *_this, SDL_Window *window, SDL_PropertiesID create_props)
{
    @autoreleasepool {
        SDL_VideoDisplay *display = SDL_GetVideoDisplayForWindow(window);
        SDL_UIKitDisplayData *data = (__bridge SDL_UIKitDisplayData *)display->internal;
        SDL_Window *other;

        // We currently only handle a single window per display on iOS
        for (other = _this->windows; other; other = other->next) {
            if (other != window && SDL_GetVideoDisplayForWindow(other) == display) {
                return SDL_SetError("Only one window allowed per display.");
            }
        }

        /* If monitor has a resolution of 0x0 (hasn't been explicitly set by the
         * user, so it's in standby), try to force the display to a resolution
         * that most closely matches the desired window size. */
#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
        const CGSize origsize = data.uiscreen.currentMode.size;
        if ((origsize.width == 0.0f) && (origsize.height == 0.0f)) {
            SDL_DisplayMode bestmode;
            bool include_high_density_modes = false;
            if (window->flags & SDL_WINDOW_HIGH_PIXEL_DENSITY) {
                include_high_density_modes = true;
            }
            if (SDL_GetClosestFullscreenDisplayMode(display->id, window->w, window->h, 0.0f, include_high_density_modes, &bestmode)) {
                SDL_UIKitDisplayModeData *modedata = (__bridge SDL_UIKitDisplayModeData *)bestmode.internal;
                [data.uiscreen setCurrentMode:modedata.uiscreenmode];

                /* desktop_mode doesn't change here (the higher level will
                 * use it to set all the screens back to their defaults
                 * upon window destruction, SDL_Quit(), etc. */
                SDL_SetCurrentDisplayMode(display, &bestmode);
            }
        }

        if (data.uiscreen == [UIScreen mainScreen]) {
            if (@available(iOS 13.0, *)) {
                // iOS 13+ uses view controller's prefersStatusBarHidden
            } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                if (window->flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS)) {
                    [UIApplication sharedApplication].statusBarHidden = YES;
                } else {
                    [UIApplication sharedApplication].statusBarHidden = NO;
                }
#pragma clang diagnostic pop
            }
        }
#endif // !SDL_PLATFORM_TVOS

        UIWindow *uiwindow = nil;
        if (@available(iOS 13.0, tvOS 13.0, *)) {
            UIWindowScene *scene = (__bridge UIWindowScene *)SDL_GetPointerProperty(create_props, SDL_PROP_WINDOW_CREATE_WINDOWSCENE_POINTER, NULL);
#ifndef SDL_PLATFORM_VISIONOS
            if (!scene) {
                // Use the scene on the window's display, if there is one
                scene = UIKit_GetWindowSceneForScreen(data.uiscreen);
            }
#endif
            if (!scene) {
                scene = UIKit_GetActiveWindowScene();
            }
            if (scene) {
                uiwindow = [[UIWindow alloc] initWithWindowScene:scene];

#ifdef SDL_PLATFORM_VISIONOS
                /* On visionOS, the window scene may not have its final geometry yet
                 * when the UIWindow is first created. Request the desired size now
                 * and set the UIWindow frame to match so views have valid initial
                 * dimensions before the async geometry update completes. */
                CGSize desiredSize = CGSizeMake(window->w, window->h);
                uiwindow.frame = CGRectMake(0, 0, desiredSize.width, desiredSize.height);

                UIWindowSceneGeometryPreferences *preferences =
                    [[UIWindowSceneGeometryPreferencesVision alloc] initWithSize:desiredSize];
                [scene requestGeometryUpdateWithPreferences:preferences errorHandler:^(NSError * _Nonnull error) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO,
                                "Initial geometry request failed: %s",
                                [[error localizedDescription] UTF8String]);
                }];
#endif
            }
        }
        if (!uiwindow) {
            // ignore the size user requested, and make a fullscreen window
#ifdef SDL_PLATFORM_VISIONOS
            uiwindow = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, SDL_XR_SCREENWIDTH, SDL_XR_SCREENHEIGHT)];
#else
            uiwindow = [[UIWindow alloc] initWithFrame:data.uiscreen.bounds];
#endif
        }

        // put the window on an external display if appropriate.
#ifndef SDL_PLATFORM_VISIONOS
        if (data.uiscreen != [UIScreen mainScreen]) {
            if (@available(iOS 13.0, tvOS 13.0, *)) {
                // iOS 13+ uses UIWindowScene to manage screen association
            } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                [uiwindow setScreen:data.uiscreen];
#pragma clang diagnostic pop
            }
        }
#endif

        if (!SetupWindowData(_this, window, uiwindow, create_props, true)) {
            return false;
        }
    }

    return true;
}

void UIKit_SetWindowTitle(SDL_VideoDevice *_this, SDL_Window *window)
{
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        data.viewcontroller.title = @(window->title);
    }
}

void UIKit_SetWindowSize(SDL_VideoDevice *_this, SDL_Window *window)
{
#ifdef SDL_PLATFORM_VISIONOS
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        UIWindowScene *scene = data.uiwindow.windowScene;
        CGSize size = { window->pending.w, window->pending.h };
        UIWindowSceneGeometryPreferences *preferences = [[UIWindowSceneGeometryPreferencesVision alloc] initWithSize:size];
        [scene requestGeometryUpdateWithPreferences:preferences errorHandler:^(NSError * _Nonnull error) {
            // Request failed, no worries
        }];
    }
#endif
}

void UIKit_ShowWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        [data.uiwindow makeKeyAndVisible];

        // Make this window the current mouse focus for touch input
        if (UIKit_IsFocusableWindow(data.uiwindow)) {
            SDL_SetMouseFocus(window);
            SDL_SetKeyboardFocus(window);
        }
    }
}

void UIKit_HideWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        data.uiwindow.hidden = YES;
    }
}

void UIKit_RaiseWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
#if defined(SDL_VIDEO_OPENGL_ES) || defined(SDL_VIDEO_OPENGL_ES2)
    /* We don't currently offer a concept of "raising" the SDL window, since
     * we only allow one per display, in the iOS fashion.
     * However, we use this entry point to rebind the context to the view
     * during OnWindowRestored processing. */
    _this->GL_MakeCurrent(_this, _this->current_glwin, _this->current_glctx);
#endif
}

static void UIKit_UpdateWindowBorder(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
    SDL_uikitviewcontroller *viewcontroller = data.viewcontroller;

#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
    if (data.uiwindow.screen == [UIScreen mainScreen]) {
        if (@available(iOS 13.0, *)) {
            // iOS 13+ uses view controller's prefersStatusBarHidden
        } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            if (window->flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS)) {
                [UIApplication sharedApplication].statusBarHidden = YES;
            } else {
                [UIApplication sharedApplication].statusBarHidden = NO;
            }
#pragma clang diagnostic pop
        }

        [viewcontroller setNeedsStatusBarAppearanceUpdate];
    }

    // Update the view's frame to account for the status bar change.
    viewcontroller.view.frame = UIKit_ComputeViewFrame(window, data.uiwindow.screen);
#endif // !SDL_PLATFORM_TVOS

#ifdef SDL_IPHONE_KEYBOARD
    // Make sure the view is offset correctly when the keyboard is visible.
    [viewcontroller updateKeyboard];
#endif

    [viewcontroller.view setNeedsLayout];
    [viewcontroller.view layoutIfNeeded];
}

void UIKit_SetWindowBordered(SDL_VideoDevice *_this, SDL_Window *window, bool bordered)
{
    @autoreleasepool {
        if (bordered) {
            window->flags &= ~SDL_WINDOW_BORDERLESS;
        } else {
            window->flags |= SDL_WINDOW_BORDERLESS;
        }
        UIKit_UpdateWindowBorder(_this, window);
    }
}

#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
static void UIKit_LockWindowSize(SDL_UIKitWindowData *data) API_AVAILABLE(ios(13.0))
{
    UISceneSizeRestrictions *restrictions = data.uiwindow.windowScene.sizeRestrictions;
    CGSize size = data.uiwindow.bounds.size;

    if (!restrictions) {
        // The scene doesn't support size restrictions
        return;
    }

    if (size.width <= 0.0 || size.height <= 0.0) {
        // We'll try again when the window has a valid size
        return;
    }

    if (data.sizeLocked) {
        if (CGSizeEqualToSize(restrictions.minimumSize, size) &&
            CGSizeEqualToSize(restrictions.maximumSize, size)) {
            // Already locked to this size
            return;
        }
    } else {
        data.savedMinimumSize = restrictions.minimumSize;
        data.savedMaximumSize = restrictions.maximumSize;
        data.sizeLocked = YES;
    }

    // Set the size restrictions based on the window size, clearing the minimum first
    restrictions.minimumSize = CGSizeZero;
    restrictions.maximumSize = size;
    restrictions.minimumSize = size;
}

static void UIKit_UnlockWindowSize(SDL_UIKitWindowData *data) API_AVAILABLE(ios(13.0))
{
    if (!data.sizeLocked) {
        return;
    }

    UISceneSizeRestrictions *restrictions = data.uiwindow.windowScene.sizeRestrictions;
    if (restrictions) {
        // Restore the size restrictions, clearing the minimum first
        restrictions.minimumSize = CGSizeZero;
        restrictions.maximumSize = data.savedMaximumSize;
        restrictions.minimumSize = data.savedMinimumSize;
    }
    data.sizeLocked = NO;
}
#endif // !SDL_PLATFORM_TVOS && !SDL_PLATFORM_VISIONOS

#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
static bool UIKit_ShouldLockWindowSize(SDL_Window *window)
{
    if (window->flags & SDL_WINDOW_RESIZABLE) {
        return false;
    }

    // A window that can rotate between portrait and landscape can't have a fixed size
    NSUInteger orientations = UIKit_GetSupportedOrientations(window);
    bool supportsLandscape = (orientations & UIInterfaceOrientationMaskLandscape) != 0;
    bool supportsPortrait = (orientations & (UIInterfaceOrientationMaskPortrait | UIInterfaceOrientationMaskPortraitUpsideDown)) != 0;
    if (supportsLandscape && supportsPortrait) {
        return false;
    }

    return true;
}
#endif // !SDL_PLATFORM_TVOS && !SDL_PLATFORM_VISIONOS

// Lock or unlock the scene size to match the window state, called when the
// resizable flag changes and when the window is laid out with a new size
void UIKit_UpdateWindowSizeLock(SDL_Window *window)
{
#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
    if (!window) {
        return;
    }

    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;

        if (!data) {
            return;
        }

        if (@available(iOS 13.0, *)) {
            if (UIKit_ShouldLockWindowSize(window)) {
                UIKit_LockWindowSize(data);
            } else {
                UIKit_UnlockWindowSize(data);
            }
        }
    }
#endif // !SDL_PLATFORM_TVOS && !SDL_PLATFORM_VISIONOS
}

void UIKit_SetWindowResizable(SDL_VideoDevice *_this, SDL_Window *window, bool resizable)
{
#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;

        UIKit_UpdateWindowSizeLock(window);

        if (@available(iOS 16.0, *)) {
            [data.viewcontroller setNeedsUpdateOfSupportedInterfaceOrientations];
        }
    }
#endif // !SDL_PLATFORM_TVOS && !SDL_PLATFORM_VISIONOS
}

SDL_FullscreenResult UIKit_SetWindowFullscreen(SDL_VideoDevice *_this, SDL_Window *window, SDL_VideoDisplay *display, SDL_FullscreenOp fullscreen)
{
    @autoreleasepool {
        SDL_SendWindowEvent(window, fullscreen ? SDL_EVENT_WINDOW_ENTER_FULLSCREEN : SDL_EVENT_WINDOW_LEAVE_FULLSCREEN, 0, 0);
        UIKit_UpdateWindowBorder(_this, window);
    }
    return SDL_FULLSCREEN_SUCCEEDED;
}

void UIKit_UpdatePointerLock(SDL_VideoDevice *_this, SDL_Window *window)
{
#ifndef SDL_PLATFORM_TVOS
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        SDL_uikitviewcontroller *viewcontroller = data.viewcontroller;
        if (@available(iOS 14.0, *)) {
            [viewcontroller setNeedsUpdateOfPrefersPointerLocked];
        }
    }
#endif // !SDL_PLATFORM_TVOS
}

void UIKit_DestroyWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    @autoreleasepool {
        if (window->internal != NULL) {
            SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
            NSArray *views = nil;

            [data.viewcontroller stopAnimation];

#ifdef SDL_PLATFORM_VISIONOS
            SDL_UIKit_HideCurvedWindow(window);
#endif

            /* Detach all views from this window. We use a copy of the array
             * because setSDLWindow will remove the object from the original
             * array, which would be undesirable if we were iterating over it. */
            views = [data.views copy];
            for (SDL_uikitview *view in views) {
                [view setSDLWindow:NULL];
            }

            /* iOS may still hold a reference to the window after we release it.
             * We want to make sure the SDL view controller isn't accessed in
             * that case, because it would contain an invalid pointer to the old
             * SDL window. */
            data.uiwindow.rootViewController = nil;
            data.uiwindow.hidden = YES;

#if !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
            // Restore the scene's original size restrictions
            if (@available(iOS 13.0, *)) {
                UIKit_UnlockWindowSize(data);
            }
#endif

            CFRelease(window->internal);
            window->internal = NULL;
        }
    }
}

void UIKit_GetWindowSizeInPixels(SDL_VideoDevice *_this, SDL_Window *window, int *w, int *h)
{
    @autoreleasepool {
        SDL_UIKitWindowData *windata = (__bridge SDL_UIKitWindowData *)window->internal;
        UIView *view = windata.viewcontroller.view;
        CGSize size = view.bounds.size;
        CGFloat scale = 1.0;


        if (window->flags & SDL_WINDOW_HIGH_PIXEL_DENSITY) {
#ifndef SDL_PLATFORM_VISIONOS
            scale = windata.uiwindow.screen.nativeScale;
#else
            scale = 2.0;
#endif
        }

#if defined(SDL_VIDEO_OPENGL_ES) || defined(SDL_VIDEO_OPENGL_ES2)
        // Core Animation sizes the OpenGL ES renderbuffer, truncating fractional sizes
        if ([view isKindOfClass:[SDL_uikitopenglview class]]) {
            SDL_uikitopenglview *glview = (SDL_uikitopenglview *)view;
            if (glview.backingWidth > 0 && glview.backingHeight > 0) {
                *w = glview.backingWidth;
                *h = glview.backingHeight;
                return;
            }
        }
#endif

        // We round the size of the Metal view
        *w = (int)SDL_round(size.width * scale);
        *h = (int)SDL_round(size.height * scale);
    }
}

SDL_DisplayID UIKit_GetDisplayForWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
#ifndef SDL_PLATFORM_VISIONOS
    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        if (!data || !data.uiwindow) {
            // Not created yet, use the display the window was created for, if any.
            return window->pending_displayID;
        }

        // The scene can move between screens, e.g. on the iPhone Duo
        UIScreen *uiscreen = nil;
        if (@available(iOS 13.0, tvOS 13.0, *)) {
            uiscreen = data.uiwindow.windowScene.screen;
        }
        if (!uiscreen) {
            uiscreen = data.uiwindow.screen;
        }

        SDL_VideoDisplay *display = UIKit_GetVideoDisplayForScreen(uiscreen);
        if (display) {
            return display->id;
        }
    }
#endif // !SDL_PLATFORM_VISIONOS

    return 0;
}

#ifndef SDL_PLATFORM_TVOS
NSUInteger
UIKit_GetSupportedOrientations(SDL_Window *window)
{
    const char *hint = SDL_GetHint(SDL_HINT_ORIENTATIONS);
    NSUInteger validOrientations = UIInterfaceOrientationMaskAll;
    NSUInteger orientationMask = 0;

    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        UIApplication *app = [UIApplication sharedApplication];

        /* Get all possible valid orientations. If the app delegate doesn't tell
         * us, we get the orientations from Info.plist via UIApplication. */
        if ([app.delegate respondsToSelector:@selector(application:supportedInterfaceOrientationsForWindow:)]) {
            validOrientations = [app.delegate application:app supportedInterfaceOrientationsForWindow:data.uiwindow];
        } else {
            validOrientations = [app supportedInterfaceOrientationsForWindow:data.uiwindow];
        }

        if (hint != NULL) {
            NSArray *orientations = [@(hint) componentsSeparatedByString:@" "];

            if ([orientations containsObject:@"LandscapeLeft"]) {
                orientationMask |= UIInterfaceOrientationMaskLandscapeLeft;
            }
            if ([orientations containsObject:@"LandscapeRight"]) {
                orientationMask |= UIInterfaceOrientationMaskLandscapeRight;
            }
            if ([orientations containsObject:@"Portrait"]) {
                orientationMask |= UIInterfaceOrientationMaskPortrait;
            }
            if ([orientations containsObject:@"PortraitUpsideDown"]) {
                orientationMask |= UIInterfaceOrientationMaskPortraitUpsideDown;
            }
        }

        if (orientationMask == 0 && (window->flags & SDL_WINDOW_RESIZABLE)) {
            // any orientation is okay.
            orientationMask = UIInterfaceOrientationMaskAll;
        }

        if (orientationMask == 0) {
            if (window->floating.w >= window->floating.h) {
                orientationMask |= UIInterfaceOrientationMaskLandscape;
            }
            if (window->floating.h >= window->floating.w) {
                orientationMask |= (UIInterfaceOrientationMaskPortrait | UIInterfaceOrientationMaskPortraitUpsideDown);
            }
        }

        // Don't allow upside-down orientation on phones, so answering calls is in the natural orientation
        if ([UIDevice currentDevice].userInterfaceIdiom == UIUserInterfaceIdiomPhone) {
            orientationMask &= ~UIInterfaceOrientationMaskPortraitUpsideDown;
        }

        /* If none of the specified orientations are actually supported by the
         * app, we'll revert to what the app supports. An exception would be
         * thrown by the system otherwise. */
        if ((validOrientations & orientationMask) == 0) {
            orientationMask = validOrientations;
        }
    }

    return orientationMask;
}
#endif // !SDL_PLATFORM_TVOS

bool SDL_SetiOSAnimationCallback(SDL_Window *window, int interval, SDL_iOSAnimationCallback callback, void *callbackParam)
{
    if (!window || !window->internal) {
        return SDL_SetError("Invalid window");
    }

    @autoreleasepool {
        SDL_UIKitWindowData *data = (__bridge SDL_UIKitWindowData *)window->internal;
        [data.viewcontroller setAnimationCallback:interval
                                         callback:callback
                                    callbackParam:callbackParam];
    }

    return true;
}

#endif // SDL_VIDEO_DRIVER_UIKIT
