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

/* Special thanks to the kind Hayden Gray (thag_iceman/A1029384756) from the SDL community for his help! */

#include "SDL_internal.h"

#include "../../core/linux/SDL_dbus.h"

#ifdef SDL_USE_LIBDBUS

#include "../../video/SDL_surface_c.h"
#include "../../core/unix/SDL_appid.h"
#include "../SDL_tray_utils.h"
#include "SDL_unixtray.h"
#include <unistd.h>

typedef struct SDL_TrayDriverDBus
{
    SDL_DBusContext *dbus;
} SDL_TrayDriverDBus;

typedef struct SDL_TrayDBus
{
    DBusConnection *connection;
    char *service_name;

    char *tooltip;
    int num_icons;
    SDL_Surface **icons;

    SDL_TrayActivateCallback activate_cb;
    SDL_TrayActivateCallback context_menu_cb;
    SDL_TrayActivateCallback secondary_activate_cb;
    void *udata;

    bool block;

    bool visible;
} SDL_TrayDBus;

typedef struct SDL_TrayMenuDBus
{
    SDL_ListNode *menu;
    const char *menu_path;

    SDL_TrayEntry **array_representation;
} SDL_TrayMenuDBus;

typedef struct SDL_TrayEntryDBus
{
    SDL_MenuItem *item;
    SDL_TrayMenu *sub_menu;
} SDL_TrayEntryDBus;

// The panel sends a token before an activation or menu click, so that a window raised in response is allowed to take focus.
static char *SDL_tray_activation_token;
static Uint64 SDL_tray_activation_token_time;

#define SNI_INTERFACE         "org.kde.StatusNotifierItem"
#define SNI_WATCHER_SERVICE   "org.kde.StatusNotifierWatcher"
#define SNI_WATCHER_PATH      "/StatusNotifierWatcher"
#define SNI_WATCHER_INTERFACE "org.kde.StatusNotifierWatcher"
#define SNI_WATCHER_OWNER_CHANGED_RULE "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" SNI_WATCHER_SERVICE "'"
#define SNI_OBJECT_PATH       "/StatusNotifierItem"
static const char *sni_introspect = "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n<node>\n  <interface name=\"org.kde.StatusNotifierItem\">\n\n    <property name=\"Category\" type=\"s\" access=\"read\"/>\n    <property name=\"Id\" type=\"s\" access=\"read\"/>\n    <property name=\"Title\" type=\"s\" access=\"read\"/>\n    <property name=\"Status\" type=\"s\" access=\"read\"/>\n    <property name=\"WindowId\" type=\"i\" access=\"read\"/>\n\n    <!-- An additional path to add to the theme search path to find the icons specified above. -->\n    <property name=\"IconThemePath\" type=\"s\" access=\"read\"/>\n    <property name=\"Menu\" type=\"o\" access=\"read\"/>\n    <property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>\n\n\n    <!-- main icon -->\n    <!-- names are preferred over pixmaps -->\n    <property name=\"IconName\" type=\"s\" access=\"read\"/>\n\n    <!--struct containing width, height and image data-->\n    <property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\">\n      <annotation name=\"org.qtproject.QtDBus.QtTypeName\" value=\"KDbusImageVector\"/>\n    </property>\n\n    <property name=\"OverlayIconName\" type=\"s\" access=\"read\"/>\n\n    <property name=\"OverlayIconPixmap\" type=\"a(iiay)\" access=\"read\">\n      <annotation name=\"org.qtproject.QtDBus.QtTypeName\" value=\"KDbusImageVector\"/>\n    </property>\n\n\n    <!-- Requesting attention icon -->\n    <property name=\"AttentionIconName\" type=\"s\" access=\"read\"/>\n\n    <!--same definition as image-->\n    <property name=\"AttentionIconPixmap\" type=\"a(iiay)\" access=\"read\">\n      <annotation name=\"org.qtproject.QtDBus.QtTypeName\" value=\"KDbusImageVector\"/>\n    </property>\n\n    <property name=\"AttentionMovieName\" type=\"s\" access=\"read\"/>\n\n    <!-- tooltip data -->\n\n    <!--(iiay) is an image-->\n    <property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\">\n      <annotation name=\"org.qtproject.QtDBus.QtTypeName\" value=\"KDbusToolTipStruct\"/>\n    </property>\n\n    <method name=\"ProvideXdgActivationToken\">\n        <arg name=\"token\" type=\"s\" direction=\"in\"/>\n    </method>\n\n    <!-- interaction: the systemtray wants the application to do something -->\n    <method name=\"ContextMenu\">\n        <!-- we\'re passing the coordinates of the icon, so the app knows where to put the popup window -->\n        <arg name=\"x\" type=\"i\" direction=\"in\"/>\n        <arg name=\"y\" type=\"i\" direction=\"in\"/>\n    </method>\n\n    <method name=\"Activate\">\n        <arg name=\"x\" type=\"i\" direction=\"in\"/>\n        <arg name=\"y\" type=\"i\" direction=\"in\"/>\n    </method>\n\n    <method name=\"SecondaryActivate\">\n        <arg name=\"x\" type=\"i\" direction=\"in\"/>\n        <arg name=\"y\" type=\"i\" direction=\"in\"/>\n    </method>\n\n    <method name=\"Scroll\">\n      <arg name=\"delta\" type=\"i\" direction=\"in\"/>\n      <arg name=\"orientation\" type=\"s\" direction=\"in\"/>\n    </method>\n\n    <!-- Signals: the client wants to change something in the status-->\n    <signal name=\"NewTitle\">\n    </signal>\n\n    <signal name=\"NewIcon\">\n    </signal>\n\n    <signal name=\"NewAttentionIcon\">\n    </signal>\n\n    <signal name=\"NewOverlayIcon\">\n    </signal>\n\n    <signal name=\"NewMenu\">\n    </signal>\n\n    <signal name=\"NewToolTip\">\n    </signal>\n\n    <signal name=\"NewStatus\">\n      <arg name=\"status\" type=\"s\"/>\n    </signal>\n\n  </interface>\n</node>";

static int SDLCALL CompareIconSizes(const void *a, const void *b)
{
    const SDL_Surface *icon_a = *(const SDL_Surface **)a;
    const SDL_Surface *icon_b = *(const SDL_Surface **)b;
    const int size_a = icon_a->w * icon_a->h;
    const int size_b = icon_b->w * icon_b->h;

    if (size_a < size_b) {
        return -1;
    } else if (size_a > size_b) {
        return 1;
    }
    return 0;
}

static void DestroyTrayIcons(SDL_TrayDBus *tray_dbus)
{
    for (int i = 0; i < tray_dbus->num_icons; ++i) {
        SDL_DestroySurface(tray_dbus->icons[i]);
    }
    SDL_free(tray_dbus->icons);
    tray_dbus->icons = NULL;
    tray_dbus->num_icons = 0;
}

static void SetTrayIcons(SDL_TrayDBus *tray_dbus, SDL_Surface *icon)
{
    // Panels pick the closest size so make sure the sizes they use are available
    static const int standard_icon_sizes[] = {
        16, 22, 24, 32, 48
    };

    DestroyTrayIcons(tray_dbus);

    if (!icon) {
        return;
    }

    int num_icons = 0;
    SDL_Surface **icons = SDL_GetSurfaceImages(icon, &num_icons);
    if (!icons) {
        return;
    }

    tray_dbus->icons = (SDL_Surface **)SDL_calloc(num_icons + SDL_arraysize(standard_icon_sizes), sizeof(*tray_dbus->icons));
    if (tray_dbus->icons) {
        for (int i = 0; i < num_icons; ++i) {
            SDL_Surface *converted = SDL_ConvertSurface(icons[i], SDL_PIXELFORMAT_ARGB32);
            if (converted) {
                tray_dbus->icons[tray_dbus->num_icons++] = converted;
            }
        }

        for (int i = 0; i < SDL_arraysize(standard_icon_sizes); ++i) {
            int size = standard_icon_sizes[i];

            // Scale down from the smallest image at least this big, unless this size is already available
            SDL_Surface *source = NULL;
            for (int j = 0; j < num_icons; ++j) {
                if (icons[j]->h == size) {
                    source = NULL;
                    break;
                }
                if (icons[j]->h > size && (!source || icons[j]->h < source->h)) {
                    source = icons[j];
                }
            }
            if (!source) {
                continue;
            }

            int width = (int)SDL_roundf((float)(source->w * size) / source->h);
            if (width < 1) {
                width = 1;
            }
            int height = size;
            SDL_Surface *scaled = SDL_ScaleSurface(source, width, height, SDL_SCALEMODE_LINEAR);
            if (scaled) {
                if (scaled->format == SDL_PIXELFORMAT_ARGB32) {
                    tray_dbus->icons[tray_dbus->num_icons++] = scaled;
                } else {
                    SDL_Surface *converted = SDL_ConvertSurface(scaled, SDL_PIXELFORMAT_ARGB32);
                    if (converted) {
                        tray_dbus->icons[tray_dbus->num_icons++] = converted;
                    }
                    SDL_DestroySurface(scaled);
                }
            }
        }
    }
    SDL_free(icons);

    if (tray_dbus->num_icons > 0) {
        SDL_qsort(tray_dbus->icons, tray_dbus->num_icons, sizeof(*tray_dbus->icons), CompareIconSizes);
    }
}

static void AppendTrayIcons(SDL_TrayDBus *tray_dbus, SDL_TrayDriverDBus *driver, DBusMessageIter *iter)
{
    DBusMessageIter variant_iter, array_iter, struct_iter, byte_array_iter;

    driver->dbus->message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &variant_iter);
    driver->dbus->message_iter_open_container(&variant_iter, DBUS_TYPE_ARRAY, "(iiay)", &array_iter);
    for (int i = 0; i < tray_dbus->num_icons; ++i) {
        SDL_Surface *icon = tray_dbus->icons[i];

        driver->dbus->message_iter_open_container(&array_iter, DBUS_TYPE_STRUCT, NULL, &struct_iter);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_INT32, &icon->w);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_INT32, &icon->h);
        driver->dbus->message_iter_open_container(&struct_iter, DBUS_TYPE_ARRAY, "y", &byte_array_iter);
        driver->dbus->message_iter_append_fixed_array(&byte_array_iter, DBUS_TYPE_BYTE, &icon->pixels, icon->pitch * icon->h);
        driver->dbus->message_iter_close_container(&struct_iter, &byte_array_iter);
        driver->dbus->message_iter_close_container(&array_iter, &struct_iter);
    }
    driver->dbus->message_iter_close_container(&variant_iter, &array_iter);
    driver->dbus->message_iter_close_container(iter, &variant_iter);
}

static DBusHandlerResult TrayHandleGetAllProps(SDL_Tray *tray, SDL_TrayDBus *tray_dbus, SDL_TrayDriverDBus *driver, DBusMessage *msg)
{
    SDL_TrayMenuDBus *menu_dbus;
    DBusMessageIter iter, dict_iter, entry_iter, variant_iter;
    DBusMessageIter struct_iter, array_iter;
    DBusMessage *reply;
    const char *interface;
    const char *key;
    const char *value;
    const char *empty;
    dbus_uint32_t uint32_val;
    dbus_bool_t bool_value;

    empty = "";
    driver->dbus->message_iter_init(msg, &iter);
    driver->dbus->message_iter_get_basic(&iter, &interface);
    reply = driver->dbus->message_new_method_return(msg);
    driver->dbus->message_iter_init_append(reply, &iter);
    driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict_iter);

    key = "Category";
    value = "ApplicationStatus";
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "Id";
    value = SDL_GetAppID();
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "Title";
    value = SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING);
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "Status";
    if (tray_dbus->visible) {
        value = "Active";
    } else {
        value = "Passive";
    }
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "IconName";
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &empty);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "WindowId";
    uint32_val = 0;
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "i", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_INT32, &uint32_val);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    key = "ItemIsMenu";
    menu_dbus = tray->menu ? (SDL_TrayMenuDBus *)tray->menu->internal : NULL;
    if (menu_dbus && menu_dbus->menu_path && !tray_dbus->activate_cb) {
        bool_value = TRUE;
    } else {
        bool_value = FALSE;
    }
    driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
    driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
    driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "b", &variant_iter);
    driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_BOOLEAN, &bool_value);
    driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
    driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);

    if (menu_dbus && menu_dbus->menu_path) {
        key = "Menu";
        value = menu_dbus->menu_path;
        driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
        driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "o", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_OBJECT_PATH, &value);
        driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
        driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);
    } else {
        key = "Menu";
        value = "/NO_DBUSMENU";
        driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
        driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "o", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_OBJECT_PATH, &value);
        driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
        driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);
    }

    if (tray_dbus->num_icons > 0) {
        key = "IconPixmap";
        driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
        driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        AppendTrayIcons(tray_dbus, driver, &entry_iter);
        driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);
    }

    if (tray_dbus->tooltip) {
        key = "ToolTip";
        driver->dbus->message_iter_open_container(&dict_iter, DBUS_TYPE_DICT_ENTRY, NULL, &entry_iter);
        driver->dbus->message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        driver->dbus->message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &variant_iter);
        driver->dbus->message_iter_open_container(&variant_iter, DBUS_TYPE_STRUCT, NULL, &struct_iter);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &empty);
        driver->dbus->message_iter_open_container(&struct_iter, DBUS_TYPE_ARRAY, "(iiay)", &array_iter);
        driver->dbus->message_iter_close_container(&struct_iter, &array_iter);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &tray_dbus->tooltip);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &empty);
        driver->dbus->message_iter_close_container(&variant_iter, &struct_iter);
        driver->dbus->message_iter_close_container(&entry_iter, &variant_iter);
        driver->dbus->message_iter_close_container(&dict_iter, &entry_iter);
    }

    driver->dbus->message_iter_close_container(&iter, &dict_iter);
    driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
    driver->dbus->message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult TrayHandleGetProp(SDL_Tray *tray, SDL_TrayDBus *tray_dbus, SDL_TrayDriverDBus *driver, DBusMessage *msg)
{
    SDL_TrayMenuDBus *menu_dbus;
    DBusMessageIter iter, variant_iter;
    DBusMessage *reply;
    const char *interface, *property;
    const char *value;
    const char *empty;
    dbus_bool_t bool_value;

    menu_dbus = tray->menu ? (SDL_TrayMenuDBus *)tray->menu->internal : NULL;

    empty = "";
    driver->dbus->message_iter_init(msg, &iter);
    driver->dbus->message_iter_get_basic(&iter, &interface);
    driver->dbus->message_iter_next(&iter);
    driver->dbus->message_iter_get_basic(&iter, &property);

    reply = driver->dbus->message_new_method_return(msg);
    driver->dbus->message_iter_init_append(reply, &iter);

    if (!SDL_strcmp(property, "Category")) {
        value = "ApplicationStatus";
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "Id")) {
		value = SDL_GetAppID();
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "Title")) {
        value = SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING);
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "Status")) {
        if (tray_dbus->visible) {
            value = "Active";
        } else {
            value = "Passive";
        }
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &value);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "IconName")) {
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &empty);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "ItemIsMenu")) {
        if (menu_dbus && menu_dbus->menu_path && !tray_dbus->activate_cb) {
            bool_value = TRUE;
        } else {
            bool_value = FALSE;
        }
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "b", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_BOOLEAN, &bool_value);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "Menu")) {
        if (menu_dbus && menu_dbus->menu_path) {
            value = menu_dbus->menu_path;
            driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "o", &variant_iter);
            driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_OBJECT_PATH, &value);
            driver->dbus->message_iter_close_container(&iter, &variant_iter);
        } else {
            value = "/NO_DBUSMENU";
            driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "o", &variant_iter);
            driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_OBJECT_PATH, &value);
            driver->dbus->message_iter_close_container(&iter, &variant_iter);
        }
    } else if (!SDL_strcmp(property, "IconPixmap") && tray_dbus->num_icons > 0) {
        AppendTrayIcons(tray_dbus, driver, &iter);
    } else if (!SDL_strcmp(property, "ToolTip") && tray_dbus->tooltip) {
        DBusMessageIter struct_iter, array_iter;

        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &variant_iter);
        driver->dbus->message_iter_open_container(&variant_iter, DBUS_TYPE_STRUCT, NULL, &struct_iter);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &empty);
        driver->dbus->message_iter_open_container(&struct_iter, DBUS_TYPE_ARRAY, "(iiay)", &array_iter);
        driver->dbus->message_iter_close_container(&struct_iter, &array_iter);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &tray_dbus->tooltip);
        driver->dbus->message_iter_append_basic(&struct_iter, DBUS_TYPE_STRING, &empty);
        driver->dbus->message_iter_close_container(&variant_iter, &struct_iter);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else if (!SDL_strcmp(property, "WindowId")) {
        dbus_uint32_t uint32_val;

        uint32_val = 0;
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "i", &variant_iter);
        driver->dbus->message_iter_append_basic(&variant_iter, DBUS_TYPE_INT32, &uint32_val);
        driver->dbus->message_iter_close_container(&iter, &variant_iter);
    } else {
        driver->dbus->message_unref(reply);
        reply = driver->dbus->message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");
    }

    driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
    driver->dbus->message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static const SDL_FPoint *TrayGetClickPosition(SDL_TrayDriverDBus *driver, DBusMessage *msg, SDL_FPoint *position)
{
    DBusError err;
    dbus_int32_t x = 0, y = 0;
    const char *video_driver;

    driver->dbus->error_init(&err);
    if (!driver->dbus->message_get_args(msg, &err, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y, DBUS_TYPE_INVALID)) {
        driver->dbus->error_free(&err);
        return NULL;
    }

    // The coordinates are only meaningful as X11 root window coordinates,
    // and hosts send 0,0 when they don't have a position.
    video_driver = SDL_GetCurrentVideoDriver();
    if (!video_driver || SDL_strcmp(video_driver, "x11") != 0 || (x == 0 && y == 0)) {
        return NULL;
    }

    position->x = (float)x;
    position->y = (float)y;
    return position;
}

static DBusHandlerResult TrayHandleActivate(SDL_Tray *tray, SDL_TrayDBus *tray_dbus, SDL_TrayDriverDBus *driver, DBusMessage *msg, SDL_TrayActivateCallback callback)
{
    SDL_FPoint position;
    const SDL_FPoint *click_position;
    void *userdata;
    DBusMessage *reply;

    click_position = TrayGetClickPosition(driver, msg, &position);
    userdata = tray_dbus->udata;

    reply = driver->dbus->message_new_method_return(msg);
    driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
    driver->dbus->message_unref(reply);

    // The callback may destroy the tray, so don't touch it after this
    if (callback) {
        callback(userdata, tray, click_position);
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

static bool RegisterTray(SDL_TrayDBus *tray_dbus)
{
    const char *service_name = tray_dbus->service_name;

    return SDL_DBus_CallVoidMethodOnConnection(tray_dbus->connection, SNI_WATCHER_SERVICE, SNI_WATCHER_PATH, SNI_WATCHER_INTERFACE, "RegisterStatusNotifierItem", DBUS_TYPE_STRING, &service_name, DBUS_TYPE_INVALID);
}

static DBusHandlerResult TrayWatcherFilter(DBusConnection *connection, DBusMessage *msg, void *user_data)
{
    SDL_Tray *tray = (SDL_Tray *)user_data;
    SDL_TrayDBus *tray_dbus = (SDL_TrayDBus *)tray->internal;
    SDL_TrayDriverDBus *driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    const char *name, *old_owner, *new_owner;

    if (!driver->dbus->message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    if (!driver->dbus->message_get_args(msg, NULL,
                                        DBUS_TYPE_STRING, &name,
                                        DBUS_TYPE_STRING, &old_owner,
                                        DBUS_TYPE_STRING, &new_owner,
                                        DBUS_TYPE_INVALID)) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    // The watcher started or was restarted, so register with it to show the tray icon
    if (SDL_strcmp(name, SNI_WATCHER_SERVICE) == 0 && *new_owner) {
        RegisterTray(tray_dbus);
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static bool TrayCanUseActivationToken(void)
{
    const char *video_driver = SDL_GetCurrentVideoDriver();
    if (video_driver && SDL_strcmp(video_driver, "wayland") == 0) {
        // We might handle this activation token by raising a window
        // FIXME: Is there a better way to know whether we'll use it?
        return true;
    }
    return false;
}

static DBusHandlerResult TrayHandleActivationToken(SDL_TrayDBus *tray_dbus, SDL_TrayDriverDBus *driver, DBusMessage *msg)
{
    DBusMessage *reply;
    DBusError err;
    const char *token;

    // Some panels will show a busy cursor while the token is outstanding, so only accept it if we can use it
    if (!TrayCanUseActivationToken()) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    if (SDL_tray_activation_token) {
        SDL_free(SDL_tray_activation_token);
        SDL_tray_activation_token = NULL;
    }

    driver->dbus->error_init(&err);
    if (driver->dbus->message_get_args(msg, &err, DBUS_TYPE_STRING, &token, DBUS_TYPE_INVALID)) {
        SDL_tray_activation_token = SDL_strdup(token);
        SDL_tray_activation_token_time = SDL_GetTicks();
    } else {
        driver->dbus->error_free(&err);
    }

    reply = driver->dbus->message_new_method_return(msg);
    driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
    driver->dbus->message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

const char *SDL_GetTrayActivationToken(void)
{
    const char *token = NULL;

    if (SDL_tray_activation_token_time) {
        const int ACTIVATION_TOKEN_LIFETIME = 1000;
        if (SDL_GetTicks() <= (SDL_tray_activation_token_time + ACTIVATION_TOKEN_LIFETIME)) {
            token = SDL_tray_activation_token;
        }
        SDL_tray_activation_token_time = 0;
    }
    return token;
}

static DBusHandlerResult TrayMessageHandler(DBusConnection *connection, DBusMessage *msg, void *user_data)
{
    SDL_Tray *tray;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;
    DBusMessage *reply;

    tray = user_data;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;

    if (driver->dbus->message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        return TrayHandleGetProp(tray, tray_dbus, driver, msg);
    } else if (driver->dbus->message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        return TrayHandleGetAllProps(tray, tray_dbus, driver, msg);
    } else if (driver->dbus->message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        reply = driver->dbus->message_new_method_return(msg);
        driver->dbus->message_append_args(reply, DBUS_TYPE_STRING, &sni_introspect, DBUS_TYPE_INVALID);
        driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
        driver->dbus->message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    } else if (driver->dbus->message_is_method_call(msg, SNI_INTERFACE, "ContextMenu")) {
        return TrayHandleActivate(tray, tray_dbus, driver, msg, tray_dbus->context_menu_cb);
    } else if (driver->dbus->message_is_method_call(msg, SNI_INTERFACE, "Activate")) {
        return TrayHandleActivate(tray, tray_dbus, driver, msg, tray_dbus->activate_cb);
    } else if (driver->dbus->message_is_method_call(msg, SNI_INTERFACE, "SecondaryActivate")) {
        return TrayHandleActivate(tray, tray_dbus, driver, msg, tray_dbus->secondary_activate_cb);
    } else if (driver->dbus->message_is_method_call(msg, SNI_INTERFACE, "ProvideXdgActivationToken")) {
        return TrayHandleActivationToken(tray_dbus, driver, msg);
    } else if (driver->dbus->message_is_method_call(msg, SNI_INTERFACE, "Scroll")) {
        DBusError err;
        char *orientation;
        Sint32 delta;

        driver->dbus->error_init(&err);
        driver->dbus->message_get_args(msg, &err, DBUS_TYPE_INT32, &delta, DBUS_TYPE_STRING, &orientation, DBUS_TYPE_INVALID);
        if (!driver->dbus->error_is_set(&err)) {
            /* Scroll callback support will come later :) */
        } else {
            driver->dbus->error_free(&err);
        }

        reply = driver->dbus->message_new_method_return(msg);
        driver->dbus->connection_send(tray_dbus->connection, reply, NULL);
        driver->dbus->message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

SDL_Tray *CreateTray(SDL_TrayDriver *driver, SDL_PropertiesID props)
{
    SDL_TrayDriverDBus *dbus_driver;
    SDL_TrayDBus *tray_dbus;
    SDL_Tray *tray;
    SDL_Surface *icon;
    const char *tooltip;
    const char *object_path;
    DBusObjectPathVTable vtable;
    DBusError err;
    int status;
    dbus_bool_t bool_status;
#define CLEANUP()                 \
    SDL_free(tray_dbus->tooltip); \
    DestroyTrayIcons(tray_dbus);  \
    SDL_free(tray);               \
    SDL_free(tray_dbus)
#define CLEANUP2()                                              \
    dbus_driver->dbus->connection_close(tray_dbus->connection); \
    dbus_driver->dbus->connection_unref(tray_dbus->connection); \
    SDL_free(tray_dbus->service_name);                          \
    CLEANUP()

    /* Get properties */
    tooltip = SDL_GetStringProperty(props, SDL_PROP_TRAY_CREATE_TOOLTIP_STRING, NULL);
    icon = (SDL_Surface *)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_ICON_POINTER, NULL);

    /* Allocate the tray structure */
    tray_dbus = (SDL_TrayDBus *)SDL_calloc(1, sizeof(*tray_dbus));
    if (!tray_dbus) {
        return NULL;
    }
    tray = SDL_malloc(sizeof(SDL_Tray));
    if (!tray) {
        CLEANUP();
        return NULL;
    }

    /* Populate */
    tray->menu = NULL;
    tray->driver = driver;
    tray->internal = tray_dbus;
    if (tooltip) {
        tray_dbus->tooltip = SDL_strdup(tooltip);
    } else {
        tray_dbus->tooltip = NULL;
    }
    SetTrayIcons(tray_dbus, icon);
    tray_dbus->block = false;

    /* Connect */
    dbus_driver = (SDL_TrayDriverDBus *)driver->internal;
    dbus_driver->dbus->error_init(&err);
    tray_dbus->connection = dbus_driver->dbus->bus_get_private(DBUS_BUS_SESSION, &err);
    if (dbus_driver->dbus->error_is_set(&err)) {
        SDL_SetError("Unable to create tray: %s", err.message);
        dbus_driver->dbus->error_free(&err);
        CLEANUP();
        return NULL;
    }
    if (!tray_dbus->connection) {
        SDL_SetError("Unable to create tray: unable to get connection!");
        CLEANUP();
        return NULL;
    }

    /* Request name */
    driver->count++;
    if (SDL_GetSandbox() == SDL_SANDBOX_FLATPAK) {
        SDL_asprintf(&tray_dbus->service_name, "%s.tray%d", SDL_GetAppID(), driver->count);
    } else {
        SDL_asprintf(&tray_dbus->service_name, "org.kde.StatusNotifierItem-%d-%d", getpid(), driver->count);
    }
    status = dbus_driver->dbus->bus_request_name(tray_dbus->connection, tray_dbus->service_name, DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    if (dbus_driver->dbus->error_is_set(&err)) {
        SDL_SetError("Unable to create tray: %s", err.message);
        dbus_driver->dbus->error_free(&err);
        CLEANUP2();
        return NULL;
    }
    if (status != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        SDL_SetError("Unable to create tray: unable to request a unique name!");
        CLEANUP2();
        return NULL;
    }

    /* Create object */
    object_path = SNI_OBJECT_PATH;
    SDL_zero(vtable);
    vtable.message_function = TrayMessageHandler;
    bool_status = dbus_driver->dbus->connection_try_register_object_path(tray_dbus->connection, object_path, &vtable, tray, &err);
    if (dbus_driver->dbus->error_is_set(&err)) {
        SDL_SetError("Unable to create tray: %s", err.message);
        dbus_driver->dbus->error_free(&err);
        CLEANUP2();
        return NULL;
    }
    if (!bool_status) {
        SDL_SetError("Unable to create tray: unable to register object path!");
        CLEANUP2();
        return NULL;
    }

    /* Icon activation callbacks */
    tray_dbus->activate_cb = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_ACTIVATE_CALLBACK_POINTER, NULL);
    tray_dbus->context_menu_cb = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_CONTEXT_MENU_CALLBACK_POINTER, NULL);
    tray_dbus->secondary_activate_cb = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_SECONDARY_ACTIVATE_CALLBACK_POINTER, NULL);
    tray_dbus->udata = SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_USERDATA_POINTER, NULL);

    // Register again whenever the watcher starts, so the icon appears if the
    // watcher isn't running yet, and comes back if the watcher is restarted
    if (!dbus_driver->dbus->connection_add_filter(tray_dbus->connection, TrayWatcherFilter, tray, NULL)) {
        SDL_OutOfMemory();
        CLEANUP2();
        return NULL;
    }
    dbus_driver->dbus->bus_add_match(tray_dbus->connection, SNI_WATCHER_OWNER_CHANGED_RULE, NULL);

    /* Register */
    if (!RegisterTray(tray_dbus)) {
        SDL_SetError("Unable to create tray: unable to register status notifier item!");
        CLEANUP2();
        return NULL;
    }

    tray_dbus->visible = true;

    return tray;
}

void DestroyDriver(SDL_TrayDriver *driver)
{
    if (SDL_tray_activation_token) {
        SDL_free(SDL_tray_activation_token);
        SDL_tray_activation_token = NULL;
    }

    SDL_DBus_Quit();
    SDL_free(driver->internal);
    SDL_free(driver);
}

void DestroyMenu(SDL_TrayMenu *menu)
{
    SDL_TrayMenuDBus *menu_dbus;

    if (!menu) {
        return;
    }

    menu_dbus = (SDL_TrayMenuDBus *)menu->internal;

    if (menu_dbus->menu) {
        SDL_ListNode *cursor;

        cursor = menu_dbus->menu;
        while (cursor) {
            SDL_MenuItem *item;
            SDL_TrayEntry *entry;
            SDL_TrayEntryDBus *entry_dbus;

            item = cursor->entry;
            entry = item->udata;
            entry_dbus = (SDL_TrayEntryDBus *)entry->internal;

            if (entry_dbus->sub_menu) {
                DestroyMenu(entry_dbus->sub_menu);
                entry_dbus->sub_menu = NULL;
            }
            if (entry_dbus->item->utf8) {
                SDL_free((void*)entry_dbus->item->utf8);
                entry_dbus->item->utf8 = NULL;
            }
            SDL_free(item);
            SDL_free(entry_dbus);
            SDL_free(entry);

            cursor = cursor->next;
        }
        SDL_ListClear(&menu_dbus->menu);
    }

    SDL_free(menu_dbus->array_representation);

    SDL_free(menu_dbus);
    SDL_free(menu);
}

void DestroyTray(SDL_Tray *tray)
{
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;

    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;

    /* Destroy connection */
    driver->dbus->connection_remove_filter(tray_dbus->connection, TrayWatcherFilter, tray);
    driver->dbus->connection_flush(tray_dbus->connection);
    tray_dbus->block = true;
    driver->dbus->connection_close(tray_dbus->connection);
    driver->dbus->connection_unref(tray_dbus->connection);
    tray_dbus->connection = NULL;

    /* Destroy icon and tooltip */
    SDL_free(tray_dbus->tooltip);
    DestroyTrayIcons(tray_dbus);

    /* Destroy the menus and entries */
    if (tray->menu) {
        DestroyMenu(tray->menu);
        tray->menu = NULL;
    }

    /* Free the tray */
    SDL_free(tray_dbus->service_name);
    SDL_free(tray_dbus);
    SDL_free(tray);
}

void UpdateTray(SDL_Tray *tray)
{
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;

    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;

    if (!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return;
    }

    if (tray_dbus->block) {
        return;
    }

    driver->dbus->connection_read_write(tray_dbus->connection, 0);
    while (driver->dbus->connection_dispatch(tray_dbus->connection) == DBUS_DISPATCH_DATA_REMAINS) {
        if (!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
            break;
        }

        if (tray_dbus->block) {
            break;
        }

        SDL_DelayNS(SDL_US_TO_NS(10));
    }
}

void SetTrayIcon(SDL_Tray *tray, SDL_Surface *surface)
{
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;
    DBusMessage *signal;

    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;

    SetTrayIcons(tray_dbus, surface);

    signal = driver->dbus->message_new_signal(SNI_OBJECT_PATH, SNI_INTERFACE, "NewIcon");
    driver->dbus->connection_send(tray_dbus->connection, signal, NULL);
    driver->dbus->connection_flush(tray_dbus->connection);
    driver->dbus->message_unref(signal);
}

void SetTrayTooltip(SDL_Tray *tray, const char *text)
{
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;
    DBusMessage *signal;

    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;

    SDL_free(tray_dbus->tooltip);

    if (text) {
        tray_dbus->tooltip = SDL_strdup(text);
    } else {
        tray_dbus->tooltip = NULL;
    }

    signal = driver->dbus->message_new_signal(SNI_OBJECT_PATH, SNI_INTERFACE, "NewToolTip");
    driver->dbus->connection_send(tray_dbus->connection, signal, NULL);
    driver->dbus->connection_flush(tray_dbus->connection);
    driver->dbus->message_unref(signal);
}

SDL_TrayMenu *CreateTrayMenu(SDL_Tray *tray)
{
    SDL_TrayMenuDBus *menu_dbus;

    menu_dbus = SDL_malloc(sizeof(SDL_TrayMenuDBus));
    if (!menu_dbus) {
        SDL_SetError("Unable to create tray menu: allocation failure!");
        return NULL;
    }
    tray->menu = SDL_malloc(sizeof(SDL_TrayMenu));
    if (!tray->menu) {
        SDL_free(menu_dbus);
        SDL_SetError("Unable to create tray menu: allocation failure!");
        return NULL;
    }

    menu_dbus->menu = NULL;
    menu_dbus->menu_path = NULL;
    tray->menu->parent_tray = tray;
    tray->menu->parent_entry = NULL;
    tray->menu->internal = menu_dbus;
    menu_dbus->array_representation = NULL;

    return tray->menu;
}

SDL_TrayMenu *CreateTraySubmenu(SDL_TrayEntry *entry)
{
    SDL_TrayMenuDBus *menu_dbus;
    SDL_TrayMenu *menu;
    SDL_TrayEntryDBus *entry_dbus;

    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    menu_dbus = SDL_malloc(sizeof(SDL_TrayMenuDBus));
    if (!menu_dbus) {
        SDL_SetError("Unable to create tray submenu: allocation failure!");
        return NULL;
    }
    menu = SDL_malloc(sizeof(SDL_TrayMenu));
    if (!menu) {
        SDL_free(menu_dbus);
        SDL_SetError("Unable to create tray submenu: allocation failure!");
        return NULL;
    }

    menu_dbus->menu = NULL;
    menu_dbus->menu_path = NULL;
    menu->parent_tray = entry->parent->parent_tray;
    menu->parent_entry = entry;
    menu->internal = menu_dbus;
    entry_dbus->sub_menu = menu;
    menu_dbus->array_representation = NULL;

    return menu;
}

SDL_TrayMenu *GetTraySubmenu(SDL_TrayEntry *entry)
{
    SDL_TrayEntryDBus *entry_dbus;

    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;

    return entry_dbus->sub_menu;
}

void TraySendNewMenu(SDL_Tray *tray, const char *new_path)
{
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *menu_dbus;
    DBusMessage *signal;

    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    driver->dbus->connection_flush(tray_dbus->connection);

    signal = driver->dbus->message_new_signal(SNI_OBJECT_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged");
    if (signal) {
        DBusMessageIter iter, dict, ientry, value;
        const char *iface;
        const char *prop;
        const char *path;
        dbus_bool_t bool_val;

        iface = SNI_INTERFACE;
        prop = "Menu";
        if (new_path) {
            path = menu_dbus->menu_path = new_path;
        } else {
            path = menu_dbus->menu_path;
        }
        bool_val = TRUE;
        driver->dbus->message_iter_init_append(signal, &iter);
        driver->dbus->message_iter_append_basic(&iter, DBUS_TYPE_STRING, &iface);
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
        driver->dbus->message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ientry);
        driver->dbus->message_iter_append_basic(&ientry, DBUS_TYPE_STRING, &prop);
        driver->dbus->message_iter_open_container(&ientry, DBUS_TYPE_VARIANT, "o", &value);
        driver->dbus->message_iter_append_basic(&value, DBUS_TYPE_OBJECT_PATH, &path);
        driver->dbus->message_iter_close_container(&ientry, &value);
        driver->dbus->message_iter_close_container(&dict, &ientry);
        prop = "ItemIsMenu";
        driver->dbus->message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ientry);
        driver->dbus->message_iter_append_basic(&ientry, DBUS_TYPE_STRING, &prop);
        driver->dbus->message_iter_open_container(&ientry, DBUS_TYPE_VARIANT, "b", &value);
        driver->dbus->message_iter_append_basic(&value, DBUS_TYPE_BOOLEAN, &bool_val);
        driver->dbus->message_iter_close_container(&ientry, &value);
        driver->dbus->message_iter_close_container(&dict, &ientry);
        driver->dbus->message_iter_close_container(&iter, &dict);
        driver->dbus->message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &dict);
        driver->dbus->message_iter_close_container(&iter, &dict);
        driver->dbus->connection_send(tray_dbus->connection, signal, NULL);
        driver->dbus->connection_flush(tray_dbus->connection);
        driver->dbus->message_unref(signal);
    }

    signal = driver->dbus->message_new_signal(SNI_OBJECT_PATH, SNI_INTERFACE, "NewMenu");
    if (signal) {
        driver->dbus->connection_send(tray_dbus->connection, signal, NULL);
        driver->dbus->connection_flush(tray_dbus->connection);
        driver->dbus->message_unref(signal);
    }

    driver->dbus->connection_flush(tray_dbus->connection);
}

void TrayNewMenuOnMenuUpdateCallback(SDL_ListNode *menu, const char *path, void *cbdata)
{
    TraySendNewMenu((SDL_Tray *)cbdata, path);
}

SDL_TrayEntry *InsertTrayEntryAt(SDL_TrayMenu *menu, int pos, const char *label, SDL_TrayEntryFlags flags)
{
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayMenuDBus *menu_dbus;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayEntry *entry;
    SDL_TrayEntryDBus *entry_dbus;
    bool update;

    tray = menu->parent_tray;
    menu_dbus = (SDL_TrayMenuDBus *)menu->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;

    entry_dbus = SDL_malloc(sizeof(SDL_TrayEntryDBus));
    if (!entry_dbus) {
        SDL_SetError("Unable to create tray entry: allocation failure!");
        return NULL;
    }
    entry = SDL_malloc(sizeof(SDL_TrayEntry));
    if (!entry) {
        SDL_free(entry_dbus);
        SDL_SetError("Unable to create tray entry: allocation failure!");
        return NULL;
    }

    entry->parent = menu;
    entry->internal = entry_dbus;
    entry_dbus->item = SDL_DBus_CreateMenuItem();
    
    if (label) {
        entry_dbus->item->utf8 = SDL_strdup(label);
    } else {
        entry_dbus->item->utf8 = NULL;
    }
    
    if (!label) {
        entry_dbus->item->type = SDL_MENU_ITEM_TYPE_SEPERATOR;
    } else if (flags & SDL_TRAYENTRY_CHECKBOX) {
        entry_dbus->item->type = SDL_MENU_ITEM_TYPE_CHECKBOX;
    } else {
        entry_dbus->item->type = SDL_MENU_ITEM_TYPE_NORMAL;
    }
    entry_dbus->item->flags = SDL_MENU_ITEM_FLAGS_NONE;
    entry_dbus->item->cb_data = NULL;
    entry_dbus->item->cb = NULL;
    entry_dbus->item->sub_menu = NULL;
    entry_dbus->item->udata = entry;
    entry_dbus->sub_menu = NULL;

    if (menu_dbus->menu) {
        update = true;
    } else {
        update = false;
    }

    if (menu->parent_entry) {
        update = true;
    }

    SDL_ListInsertAtPosition(&menu_dbus->menu, pos, entry_dbus->item);

    if (menu->parent_entry) {
        SDL_TrayEntryDBus *parent_entry_dbus;

        parent_entry_dbus = (SDL_TrayEntryDBus *)menu->parent_entry->internal;
        parent_entry_dbus->item->sub_menu = menu_dbus->menu;
    }

    if (update) {
        SDL_TrayMenuDBus *main_menu_dbus;

        main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;
        SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
    } else {
        menu_dbus->menu_path = SDL_DBus_ExportMenu(driver->dbus, tray_dbus->connection, menu_dbus->menu);

        if (menu_dbus->menu_path) {
            TraySendNewMenu(tray, NULL);
        }
    }

    return entry;
}

SDL_TrayEntry **GetTrayEntries(SDL_TrayMenu *menu, int *count)
{
    SDL_TrayEntry **array_representation;
    SDL_TrayMenuDBus *menu_dbus;
    SDL_ListNode *cursor;
    int sz;
    int i;

    menu_dbus = (SDL_TrayMenuDBus *)menu->internal;

    SDL_free(menu_dbus->array_representation);

    sz = SDL_ListCountEntries(&menu_dbus->menu);
    array_representation = SDL_calloc(sz + 1, sizeof(SDL_TrayEntry *));
    if (!array_representation) {
        SDL_SetError("Memory allocation failure!");
        return NULL;
    }

    i = 0;
    cursor = menu_dbus->menu;
    while (cursor) {
        SDL_MenuItem *item;

        item = cursor->entry;
        array_representation[i] = item->udata;
        cursor = cursor->next;
        i++;
    }
    array_representation[sz] = NULL;

    *count = sz;
    return array_representation;
}

void RemoveTrayEntry(SDL_TrayEntry *entry)
{
    SDL_TrayEntryDBus *entry_dbus;
    SDL_TrayMenuDBus *menu_dbus;
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *main_menu_dbus;
    const char *old_path;

    tray = entry->parent->parent_tray;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    menu_dbus = (SDL_TrayMenuDBus *)entry->parent->internal;
    main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    tray_dbus->block = true;
    if (menu_dbus->menu->entry == entry_dbus->item && menu_dbus->menu->next) {
        SDL_DBus_TransferMenuItemProperties(entry_dbus->item, (SDL_MenuItem *)menu_dbus->menu->next->entry);
    }

    old_path = NULL;
    if (!main_menu_dbus->menu->next) {
        old_path = main_menu_dbus->menu_path;
    }

    driver->dbus->connection_flush(tray_dbus->connection);
    DestroyMenu(entry_dbus->sub_menu);
    SDL_ListRemove(&menu_dbus->menu, entry_dbus->item);
    if (entry_dbus->item->utf8) {
        SDL_free((void*)entry_dbus->item->utf8);
        entry_dbus->item->utf8 = NULL;
    }
    SDL_free(entry_dbus->item);
    SDL_free(entry_dbus);
    SDL_free(entry);

    if (old_path) {
        SDL_DBus_RetractMenu(driver->dbus, tray_dbus->connection, &main_menu_dbus->menu_path);
    }
    SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
    driver->dbus->connection_flush(tray_dbus->connection);
    tray_dbus->block = false;
}

void EntryCallback(SDL_MenuItem *item, void *udata)
{
    SDL_TrayCallback entry_cb;

    entry_cb = item->udata2;
    entry_cb(udata, item->udata);
}

void SetTrayEntryCallback(SDL_TrayEntry *entry, SDL_TrayCallback callback, void *userdata)
{
    SDL_TrayEntryDBus *entry_dbus;
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *main_menu_dbus;

    tray = entry->parent->parent_tray;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    entry_dbus->item->cb = EntryCallback;
    entry_dbus->item->cb_data = userdata;
    entry_dbus->item->udata2 = callback;

    SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
}

void SetTrayEntryLabel(SDL_TrayEntry *entry, const char *label)
{
    SDL_TrayEntryDBus *entry_dbus;
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *main_menu_dbus;

    tray = entry->parent->parent_tray;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    if (entry_dbus->item->utf8) {
        SDL_free((void*)entry_dbus->item->utf8);
    }

    if (label) {
        entry_dbus->item->utf8 = (const char*)SDL_strdup(label);
    } else {
        entry_dbus->item->utf8 = NULL;
    }

    SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
}

const char *GetTrayEntryLabel(SDL_TrayEntry *entry)
{
    return ((SDL_TrayEntryDBus *)entry->internal)->item->utf8;
}

void SetTrayEntryChecked(SDL_TrayEntry *entry, bool val)
{
    SDL_TrayEntryDBus *entry_dbus;
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *main_menu_dbus;

    tray = entry->parent->parent_tray;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    if (val) {
        entry_dbus->item->flags |= SDL_MENU_ITEM_FLAGS_CHECKED;
    } else {
        entry_dbus->item->flags &= ~(SDL_MENU_ITEM_FLAGS_CHECKED);
    }

    SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
}

bool GetTrayEntryChecked(SDL_TrayEntry *entry)
{
    return ((SDL_TrayEntryDBus *)entry->internal)->item->flags & SDL_MENU_ITEM_FLAGS_CHECKED;
}

void SetTrayEntryEnabled(SDL_TrayEntry *entry, bool val)
{
    SDL_TrayEntryDBus *entry_dbus;
    SDL_Tray *tray;
    SDL_TrayDriverDBus *driver;
    SDL_TrayDBus *tray_dbus;
    SDL_TrayMenuDBus *main_menu_dbus;

    tray = entry->parent->parent_tray;
    tray_dbus = (SDL_TrayDBus *)tray->internal;
    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    entry_dbus = (SDL_TrayEntryDBus *)entry->internal;
    main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

    if (!val) {
        entry_dbus->item->flags |= SDL_MENU_ITEM_FLAGS_DISABLED;
    } else {
        entry_dbus->item->flags &= ~(SDL_MENU_ITEM_FLAGS_DISABLED);
    }

    SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
}

bool GetTrayEntryEnabled(SDL_TrayEntry *entry)
{
    return !(((SDL_TrayEntryDBus *)entry->internal)->item->flags & SDL_MENU_ITEM_FLAGS_DISABLED);
}

void ClickTrayEntry(SDL_TrayEntry *entry)
{
    SDL_TrayEntryDBus *dbus_entry;
    SDL_TrayCallback entry_cb;

    dbus_entry = (SDL_TrayEntryDBus *)entry->internal;
    if (dbus_entry->item->type == SDL_MENU_ITEM_TYPE_CHECKBOX) {
        SDL_Tray *tray;
        SDL_TrayDriverDBus *driver;
        SDL_TrayDBus *tray_dbus;
        SDL_TrayMenuDBus *main_menu_dbus;

        tray = entry->parent->parent_tray;
        tray_dbus = (SDL_TrayDBus *)tray->internal;
        driver = (SDL_TrayDriverDBus *)tray->driver->internal;
        main_menu_dbus = (SDL_TrayMenuDBus *)tray->menu->internal;

        dbus_entry->item->flags ^= SDL_MENU_ITEM_FLAGS_CHECKED;
        SDL_DBus_UpdateMenu(driver->dbus, tray_dbus->connection, main_menu_dbus->menu, main_menu_dbus->menu_path, TrayNewMenuOnMenuUpdateCallback, tray, SDL_DBUS_UPDATE_MENU_FLAGS_NONE);
    }
    entry_cb = dbus_entry->item->udata2;
    entry_cb(dbus_entry->item->cb_data, dbus_entry->item->udata);
}

bool SetTrayVisible(SDL_Tray *tray, bool visible)
{
    SDL_TrayDBus *tray_dbus;
    SDL_TrayDriverDBus *driver;
    DBusMessage *signal;
    const char *value;

    driver = (SDL_TrayDriverDBus *)tray->driver->internal;
    tray_dbus = (SDL_TrayDBus *)tray->internal;

    if (visible == tray_dbus->visible) {
        return true;
    }
    tray_dbus->visible = visible;

    if (visible) {
        value = "Active";
    } else {
        value = "Passive";
    }

    signal = driver->dbus->message_new_signal(SNI_OBJECT_PATH, SNI_INTERFACE, "NewStatus");
    if (!signal) {
        return SDL_OutOfMemory();
    }
    driver->dbus->message_append_args(signal, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID);
    driver->dbus->connection_send(tray_dbus->connection, signal, NULL);
    driver->dbus->connection_flush(tray_dbus->connection);
    driver->dbus->message_unref(signal);
    return true;
}

bool GetTrayVisible(SDL_Tray *tray)
{
    return ((SDL_TrayDBus *)tray->internal)->visible;
}

SDL_TrayDriver *SDL_Tray_CreateDBusDriver(void)
{
    SDL_TrayDriverDBus *dbus_driver;
    SDL_TrayDriver *driver;
    SDL_DBusContext *ctx;

    /* Init DBus and get context */
    SDL_DBus_Init();
    ctx = SDL_DBus_GetContext();
    if (!ctx) {
        return NULL;
    }

    /* Allocate the driver struct */
    dbus_driver = SDL_malloc(sizeof(SDL_TrayDriverDBus));
    if (!dbus_driver) {
        SDL_DBus_Quit();
        return NULL;
    }
    driver = SDL_malloc(sizeof(SDL_TrayDriver));
    if (!driver) {
        SDL_free(dbus_driver);
        SDL_DBus_Quit();
        return NULL;
    }

    /* Populate */
    dbus_driver->dbus = ctx;
    driver->internal = dbus_driver;
    driver->name = "dbus";
    driver->count = 0;
    driver->CreateTray = CreateTray;
    driver->DestroyTray = DestroyTray;
    driver->UpdateTray = UpdateTray;
    driver->SetTrayIcon = SetTrayIcon;
    driver->SetTrayTooltip = SetTrayTooltip;
    driver->CreateTrayMenu = CreateTrayMenu;
    driver->InsertTrayEntryAt = InsertTrayEntryAt;
    driver->CreateTraySubmenu = CreateTraySubmenu;
    driver->GetTraySubmenu = GetTraySubmenu;
    driver->GetTrayEntries = GetTrayEntries;
    driver->RemoveTrayEntry = RemoveTrayEntry;
    driver->SetTrayEntryCallback = SetTrayEntryCallback;
    driver->SetTrayEntryLabel = SetTrayEntryLabel;
    driver->GetTrayEntryLabel = GetTrayEntryLabel;
    driver->SetTrayEntryChecked = SetTrayEntryChecked;
    driver->GetTrayEntryChecked = GetTrayEntryChecked;
    driver->SetTrayEntryEnabled = SetTrayEntryEnabled;
    driver->GetTrayEntryEnabled = GetTrayEntryEnabled;
    driver->ClickTrayEntry = ClickTrayEntry;
    driver->SetTrayVisible = SetTrayVisible;
    driver->GetTrayVisible = GetTrayVisible;
    driver->DestroyDriver = DestroyDriver;

    return driver;
}

#endif // SDL_USE_LIBDBUS
