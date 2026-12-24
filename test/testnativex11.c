/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

#include "testnative.h"

#ifdef TEST_NATIVE_X11

#include <X11/Xlib.h>

static void *CreateWindowX11(int w, int h);
static void DestroyWindowX11(void *window);
static void PumpEventsX11(void *window);

NativeWindowFactory X11WindowFactory = {
    "x11",
    CreateWindowX11,
    DestroyWindowX11,
    PumpEventsX11
};

static Display *dpy;
static Atom WM_PROTOCOLS;
static Atom WM_DELETE_WINDOW;

static void *
CreateWindowX11(int w, int h)
{
    Window window = 0;

    dpy = XOpenDisplay(NULL);
    if (dpy) {
        window =
            XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, w, h, 0, 0,
                                0);

        /* The window manager sends WM_DELETE_WINDOW to the client that created
         * the window, which is this connection, not SDL's, so handle it here.
         */
        WM_PROTOCOLS = XInternAtom(dpy, "WM_PROTOCOLS", False);
        WM_DELETE_WINDOW = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(dpy, window, &WM_DELETE_WINDOW, 1);

        XMapRaised(dpy, window);
        XSync(dpy, False);
    }
    return (void *)window;
}

static void
DestroyWindowX11(void *window)
{
    if (dpy) {
        XDestroyWindow(dpy, (Window)window);
        XCloseDisplay(dpy);
    }
}

static void
PumpEventsX11(void *window)
{
    XEvent xevent;

    if (!dpy) {
        return;
    }

    while (XPending(dpy)) {
        XNextEvent(dpy, &xevent);
        if (xevent.type == ClientMessage &&
            xevent.xclient.window == (Window)window &&
            xevent.xclient.message_type == WM_PROTOCOLS &&
            xevent.xclient.format == 32 &&
            (Atom)xevent.xclient.data.l[0] == WM_DELETE_WINDOW) {
            SDL_Event event;
            SDL_zero(event);

            event.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&event);
        }
    }
}

#endif
