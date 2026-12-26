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

#ifndef SDL_waylandvideo_h_
#define SDL_waylandvideo_h_

#include <EGL/egl.h>

// Replace round() with SDL_round() in wl_fixed_from_double().
#define round SDL_round
#include "wayland-util.h"
#undef round

#include "../SDL_sysvideo.h"
#include "../../core/linux/SDL_dbus.h"
#include "../../core/linux/SDL_ime.h"
#include "SDL_waylandeventthread.h"

typedef struct Wayland_CursorTheme
{
    struct wl_cursor_theme *theme;
    int size;
} Wayland_CursorTheme;

typedef struct Wayland_ConnectorName
{
    struct wl_list link;
    char wl_output_name[];
} Wayland_ConnectorName;

struct SDL_VideoData
{
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    Wayland_CursorTheme *cursor_themes;
    int num_cursor_themes;
    struct
    {
        struct xdg_wm_base *xdg;
#ifdef HAVE_LIBDECOR_H
        struct libdecor *libdecor;
#endif
    } shell;
    struct wl_subcompositor *subcompositor;
    struct zwp_relative_pointer_manager_v1 *relative_pointer_manager;
    struct zwp_pointer_constraints_v1 *pointer_constraints;
    struct wp_pointer_warp_v1 *wp_pointer_warp_v1;
    struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
    struct wl_data_device_manager *data_device_manager;
    struct zwp_primary_selection_device_manager_v1 *primary_selection_device_manager;
    struct zxdg_decoration_manager_v1 *decoration_manager;
    struct zwp_keyboard_shortcuts_inhibit_manager_v1 *key_inhibitor_manager;
    struct zwp_idle_inhibit_manager_v1 *idle_inhibit_manager;
    struct xdg_activation_v1 *activation_manager;
    struct zwp_text_input_manager_v3 *text_input_manager;
    struct zxdg_output_manager_v1 *xdg_output_manager;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *fractional_scale_manager;
    struct zwp_input_timestamps_manager_v1 *input_timestamps_manager;
    struct zxdg_exporter_v2 *zxdg_exporter_v2;
    struct xdg_wm_dialog_v1 *xdg_wm_dialog_v1;
    struct wp_alpha_modifier_v1 *wp_alpha_modifier_v1;
    struct xdg_toplevel_icon_manager_v1 *xdg_toplevel_icon_manager_v1;
    struct frog_color_management_factory_v1 *frog_color_management_factory_v1;
    struct wp_color_manager_v1 *wp_color_manager_v1;
    struct zwp_tablet_manager_v2 *tablet_manager;
    struct wl_fixes *wl_fixes;
    struct zwp_pointer_gestures_v1 *zwp_pointer_gestures;
    struct wp_single_pixel_buffer_manager_v1 *single_pixel_buffer_manager;
    struct xdg_session_manager_v1 *xdg_session_manager;
    struct xdg_toplevel_tag_manager_v1 *xdg_toplevel_tag_manager;
    struct wp_fifo_manager_v1 *wp_fifo_manager;
    struct wp_commit_timing_manager_v1 *wp_commit_timing_manager;
    struct wp_presentation *wp_presentation;

    struct xdg_session_v1 *xdg_session;
    struct xkb_context *xkb_context;

    struct wl_list seat_list;
    struct Wayland_Seat *last_implicit_grab_seat;
    struct Wayland_Seat *current_data_offer_seat;
    struct Wayland_Seat *current_primary_selection_seat;
    Wayland_EventThreadContext *event_thread_context;
    Wayland_JobThreadContext *job_thread_context;

    SDL_DisplayData **output_list;
    int output_count;
    int output_max;

    clockid_t presentation_clock_id;

    bool initializing;
    bool display_disconnected;
    bool display_externally_owned;
    bool scale_to_display_enabled;
};

struct SDL_DisplayData
{
    SDL_VideoData *videodata;
    struct wl_output *output;
    struct zxdg_output_v1 *xdg_output;
    struct wp_color_management_output_v1 *wp_color_management_output;
    struct Wayland_ColorInfoState *color_info_state;
    char *wl_output_name;
    double scale_factor;
    int integer_scale_factor; // The integer scale factor set by wl_output.
    Uint32 registry_id;

    struct
    {
        int x;
        int y;
        int width;
        int height;
    } logical;

    struct
    {
        int x;
        int y;
        int width;
        int height;
    } pixel;

    struct
    {
        int width_mm;  // Physical width in millimeters.
        int height_mm; // Physical height in millimeters.
    } physical;

    int refresh;   // Refresh in mHz
    int transform; // wl_output_transform enum
    SDL_DisplayOrientation orientation;

    SDL_HDROutputProperties HDR;

    SDL_DisplayID display;
    SDL_VideoDisplay placeholder;

    int wl_output_done_count;
    bool has_logical_position;
    bool has_logical_size;
    bool geometry_changed;
};

// Needed here to get wl_surface declaration, fixes GitHub#4594
#include "SDL_waylanddyn.h"

extern void Wayland_RegisterSurface(struct wl_surface *surface);
extern void Wayland_RegisterOutput(struct wl_output *output);
extern bool Wayland_OwnsSurface(struct wl_surface *surface);
extern bool Wayland_OwnsOutput(struct wl_output *output);

extern SDL_WindowData *Wayland_GetWindowDataForOwnedSurface(struct wl_surface *surface);
extern void Wayland_AddWindowDataToExternalList(SDL_WindowData *data);
extern void Wayland_RemoveWindowDataFromExternalList(SDL_WindowData *data);
extern struct wl_event_queue *Wayland_CreateQueue(struct wl_display *display, const char *name);
extern void Wayland_CreateSession(SDL_VideoData *data);

extern bool Wayland_LoadLibdecor(SDL_VideoData *data, bool ignore_xdg);

extern bool Wayland_HandleDisplayDisconnected(SDL_VideoDevice *_this);

#endif // SDL_waylandvideo_h_
