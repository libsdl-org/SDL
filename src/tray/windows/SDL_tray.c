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

#include "../SDL_tray_utils.h"
#include "../../core/windows/SDL_windows.h"
#include "../../video/SDL_surface_c.h"

#include <windowsx.h>
#include <shellapi.h>

#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif
#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_KEYSELECT
#define NIN_KEYSELECT (NIN_SELECT | 0x1)
#endif

// Shell_NotifyIconGetRect() requires Windows 7, so it's loaded dynamically
typedef struct SDL_NOTIFYICONIDENTIFIER
{
    DWORD cbSize;
    HWND hWnd;
    UINT uID;
    GUID guidItem;
} SDL_NOTIFYICONIDENTIFIER;

typedef HRESULT (WINAPI *pfnShell_NotifyIconGetRect)(const SDL_NOTIFYICONIDENTIFIER *identifier, RECT *iconLocation);

// SetThreadDpiAwarenessContext() requires Windows 10 version 1607, so it's loaded dynamically
typedef HANDLE (WINAPI *pfnSetThreadDpiAwarenessContext)(HANDLE context);
#define SDL_DPI_AWARENESS_CONTEXT_SYSTEM_AWARE ((HANDLE)-2)

#define WM_TRAYICON (WM_USER + 1)
#define WM_TRAYSHOWMENU (WM_USER + 2)

struct SDL_TrayMenu {
    HMENU hMenu;

    int nEntries;
    SDL_TrayEntry **entries;

    SDL_Tray *parent_tray;
    SDL_TrayEntry *parent_entry;

    void *userdata;
    SDL_TrayMenuOpenCallback callback;
};

struct SDL_TrayEntry {
    SDL_TrayMenu *parent;
    UINT_PTR id;

    char label_cache[4096];
    SDL_TrayEntryFlags flags;
    SDL_TrayCallback callback;
    void *userdata;
    SDL_TrayMenu *submenu;
};

struct SDL_Tray {
    NOTIFYICONDATAW nid;
    HWND hwnd;
    HICON icon;
    SDL_TrayMenu *menu;

    void *userdata;
    SDL_TrayActivateCallback activate_callback;
    SDL_TrayActivateCallback context_menu_callback;
    SDL_TrayActivateCallback secondary_activate_callback;
    bool menu_pending;
    POINT menu_position;
};

static void ShowTrayMenuAt(SDL_Tray *tray, int x, int y)
{
    SetForegroundWindow(tray->hwnd);
    TrackPopupMenu(tray->menu->hMenu, TPM_BOTTOMALIGN | TPM_RIGHTALIGN, x, y, 0, tray->hwnd, NULL);
}

static UINT_PTR get_next_id(void)
{
    static UINT_PTR next_id = 0;
    return ++next_id;
}

static SDL_TrayEntry *find_entry_in_menu(SDL_TrayMenu *menu, UINT_PTR id)
{
    for (int i = 0; i < menu->nEntries; i++) {
        SDL_TrayEntry *entry = menu->entries[i];

        if (entry->id == id) {
            return entry;
        }

        if (entry->submenu) {
            SDL_TrayEntry *e = find_entry_in_menu(entry->submenu, id);

            if (e) {
                return e;
            }
        }
    }

    return NULL;
}

static SDL_TrayEntry *find_entry_with_id(SDL_Tray *tray, UINT_PTR id)
{
    if (!tray->menu) {
        return NULL;
    }

    return find_entry_in_menu(tray->menu, id);
}

static SDL_TrayMenu *find_menu_from_hmenu(SDL_TrayMenu *menu, HMENU hMenu)
{
    if (menu->hMenu == hMenu) {
        return menu;
    }

    for (int i = 0; i < menu->nEntries; i++) {
        SDL_TrayEntry *entry = menu->entries[i];

        if (entry->submenu) {
            SDL_TrayMenu *m = find_menu_from_hmenu(entry->submenu, hMenu);

            if (m) {
                return m;
            }
        }
    }

    return NULL;
}

LRESULT CALLBACK TrayWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    SDL_Tray *tray = (SDL_Tray *) GetWindowLongPtr(hwnd, GWLP_USERDATA);
    SDL_TrayMenu *menu = NULL;
    SDL_TrayEntry *entry = NULL;

    if (!tray) {
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static UINT s_taskbarRestart = 0;
    if (s_taskbarRestart == 0) {
        s_taskbarRestart = RegisterWindowMessage(TEXT("TaskbarCreated"));
    }
    if (uMsg == s_taskbarRestart) {
        Shell_NotifyIconW(NIM_ADD, &tray->nid);
        Shell_NotifyIconW(NIM_SETVERSION, &tray->nid);
    }

    switch (uMsg) {
        case WM_TRAYICON:
            {
                SDL_TrayActivateCallback callback = NULL;
                bool show_menu = false;

                switch (LOWORD(lParam)) {
                    case NIN_SELECT:
                    case NIN_KEYSELECT:
                        callback = tray->activate_callback;
                        if (!callback) {
                            show_menu = true;
                        }
                        break;

                    case WM_CONTEXTMENU:
                        callback = tray->context_menu_callback;
                        if (!callback) {
                            show_menu = true;
                        }
                        break;

                    case WM_MBUTTONUP:
                        callback = tray->secondary_activate_callback;
                        break;
                }

                // With NOTIFYICON_VERSION_4, wParam has the anchor point in screen coordinates
                if (callback) {
                    SDL_FPoint position;

                    position.x = (float)GET_X_LPARAM(wParam);
                    position.y = (float)GET_Y_LPARAM(wParam);

                    // The callback may destroy the tray, so don't touch it after this
                    callback(tray->userdata, tray, &position);
                } else if (show_menu && tray->menu) {
                    ShowTrayMenuAt(tray, GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam));
                }
            }
            break;

        case WM_TRAYSHOWMENU:
            tray->menu_pending = false;
            if (tray->menu) {
                ShowTrayMenuAt(tray, tray->menu_position.x, tray->menu_position.y);
            }
            break;

        case WM_COMMAND:
            entry = find_entry_with_id(tray, LOWORD(wParam));

            if (entry && (entry->flags & SDL_TRAYENTRY_CHECKBOX)) {
                SDL_SetTrayEntryChecked(entry, !SDL_GetTrayEntryChecked(entry));
            }

            if (entry && entry->callback) {
                entry->callback(entry->userdata, entry);
            }
            break;

        case WM_SETTINGCHANGE:
            if (wParam == 0 && lParam != 0 && SDL_wcscmp((wchar_t *)lParam, L"ImmersiveColorSet") == 0) {
                WIN_UpdateDarkModeForHWND(hwnd);
            }
            break;


        case WM_INITMENUPOPUP:
            if (!tray->menu) {
                break;
            }

            menu = find_menu_from_hmenu(tray->menu, (HMENU) wParam);

            if (menu && menu->callback) {
                menu->callback(menu->userdata, menu, true);
            }
            break;

        case WM_UNINITMENUPOPUP:
            if (!tray->menu) {
                break;
            }

            menu = find_menu_from_hmenu(tray->menu, (HMENU) wParam);

            if (menu && menu->callback) {
                menu->callback(menu->userdata, menu, false);
            }
            break;

        default:
            return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }
    return 0;
}

static void DestroySDLMenu(SDL_TrayMenu *menu)
{
    for (int i = 0; i < menu->nEntries; i++) {
        if (menu->entries[i] && menu->entries[i]->submenu) {
            DestroySDLMenu(menu->entries[i]->submenu);
        }
        SDL_free(menu->entries[i]);
    }
    SDL_free(menu->entries);
    DestroyMenu(menu->hMenu);
    SDL_free(menu);
}

static wchar_t *escape_label(const char *in)
{
    const char *c;
    char *c2;
    int len = 0;

    for (c = in; *c; c++) {
        len += (*c == '&') ? 2 : 1;
    }

    char *escaped = (char *)SDL_malloc(SDL_strlen(in) + len + 1);
    if (!escaped) {
        return NULL;
    }

    for (c = in, c2 = escaped; *c;) {
        if (*c == '&') {
            *c2++ = *c;
        }

        *c2++ = *c++;
    }

    *c2 = '\0';

    wchar_t *out = WIN_UTF8ToStringW(escaped);
    SDL_free(escaped);

    return out;
}

static HICON LoadDefaultIcon(void)
{
    HINSTANCE hInstance = GetModuleHandle(NULL);
    if (!hInstance) {
        return LoadIcon(NULL, IDI_APPLICATION);
    }

    const char *hint = SDL_GetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL);
    if (hint && *hint) {
        HICON icon = LoadIcon(hInstance, MAKEINTRESOURCE(SDL_atoi(hint)));
        return icon ? icon : LoadIcon(NULL, IDI_APPLICATION);
    }

    hint = SDL_GetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON);
    if (hint && *hint) {
        HICON icon = LoadIcon(hInstance, MAKEINTRESOURCE(SDL_atoi(hint)));
        return icon ? icon : LoadIcon(NULL, IDI_APPLICATION);
    }

    return LoadIcon(NULL, IDI_APPLICATION);
}

static HICON CreateTrayIcon(SDL_Surface *icon)
{
    HICON hicon = NULL;
    const int icon_size = SDL_max(icon->w, icon->h);

    if (icon_size <= 0) {
        return NULL;
    }

    // The notification area shows small square icons, so use the image closest to that size.
    // The taskbar uses the system DPI even if we're not DPI aware, so get the size for that.
    int size;
    pfnSetThreadDpiAwarenessContext pSetThreadDpiAwarenessContext = (pfnSetThreadDpiAwarenessContext)GetProcAddress(GetModuleHandle(TEXT("user32.dll")), "SetThreadDpiAwarenessContext");
    if (pSetThreadDpiAwarenessContext) {
        HANDLE previous_context = pSetThreadDpiAwarenessContext(SDL_DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
        size = GetSystemMetrics(SM_CXSMICON);
        if (previous_context) {
            pSetThreadDpiAwarenessContext(previous_context);
        }
    } else {
        size = GetSystemMetrics(SM_CXSMICON);
    }
    SDL_Surface *image = SDL_GetSurfaceImage(icon, (float)size / icon_size);
    if (image) {
        hicon = WIN_CreateIconFromSurface(image);
        SDL_DestroySurface(image);
    }
    return hicon;
}

void SDL_UpdateTrays(void)
{
}

static void SDL_PropTrayCleanupCb(void *userdata, void *cls)
{
    WNDCLASSEX wcex;

    wcex.hIcon = NULL;
    wcex.hIconSm = NULL;
    HINSTANCE h = GetModuleHandle(NULL);
    if (GetClassInfoEx(h, cls, &wcex)) {
        UnregisterClass(cls, h);
    }
}

static bool SDL_RegisterTrayClass(LPCWSTR className)
{
    SDL_PropertiesID props = SDL_GetGlobalProperties();
    if (!props) {
        return false;
    }
    if (SDL_GetPointerProperty(props, SDL_PROP_TRAY_CLEANUP, NULL) != NULL) {
        return true;
    }

    WNDCLASSEX wcex;

    wcex.cbSize = sizeof(WNDCLASSEX);
    wcex.hCursor = NULL;
    wcex.hIcon = NULL;
    wcex.hIconSm = NULL;
    wcex.lpszMenuName = NULL;
    wcex.lpszClassName = className;
    wcex.style = 0;
    wcex.hbrBackground = NULL;
    wcex.lpfnWndProc = TrayWindowProc;
    wcex.hInstance = NULL;
    wcex.cbClsExtra = 0;
    wcex.cbWndExtra = 0;

    if (!RegisterClassEx(&wcex)) {
        return SDL_SetError("Couldn't register tray class");
    }

    SDL_SetPointerPropertyWithCleanup(props, SDL_PROP_TRAY_CLEANUP, (void *)wcex.lpszClassName, SDL_PropTrayCleanupCb, NULL);
    return true;
}

SDL_Tray *SDL_CreateTrayWithProperties(SDL_PropertiesID props)
{
    if (!SDL_IsMainThread()) {
        SDL_SetError("This function should be called on the main thread");
        return NULL;
    }

    SDL_Tray *tray = (SDL_Tray *)SDL_calloc(1, sizeof(*tray));

    if (!tray) {
        return NULL;
    }

    SDL_Surface *icon = (SDL_Surface *)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_ICON_POINTER, NULL);
    const char *tooltip = SDL_GetStringProperty(props, SDL_PROP_TRAY_CREATE_TOOLTIP_STRING, NULL);

    tray->userdata = SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_USERDATA_POINTER, NULL);
    tray->activate_callback = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_ACTIVATE_CALLBACK_POINTER, NULL);
    tray->context_menu_callback = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_CONTEXT_MENU_CALLBACK_POINTER, NULL);
    tray->secondary_activate_callback = (SDL_TrayActivateCallback)SDL_GetPointerProperty(props, SDL_PROP_TRAY_CREATE_SECONDARY_ACTIVATE_CALLBACK_POINTER, NULL);

    tray->menu = NULL;
    if (!SDL_RegisterTrayClass(TEXT("SDL_TRAY"))) {
        SDL_SetError("Failed to register SDL_TRAY window class");
        SDL_free(tray);
        return NULL;
    }
    tray->hwnd = CreateWindowEx(0, TEXT("SDL_TRAY"), NULL, WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, 0, CW_USEDEFAULT, 0, NULL, NULL, NULL, NULL);

    WIN_UpdateDarkModeForHWND(tray->hwnd);

    SDL_zero(tray->nid);
    tray->nid.cbSize = sizeof(NOTIFYICONDATAW);
    tray->nid.hWnd = tray->hwnd;
    tray->nid.uID = (UINT) get_next_id();
    tray->nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP | NIF_STATE;
    tray->nid.dwStateMask = NIS_HIDDEN;
    tray->nid.dwState = 0;
    tray->nid.uCallbackMessage = WM_TRAYICON;
    tray->nid.uVersion = NOTIFYICON_VERSION_4;
    if (tooltip) {
        wchar_t *tooltipw = WIN_UTF8ToStringW(tooltip);
        if(tooltipw) {
            SDL_wcslcpy(tray->nid.szTip, tooltipw, sizeof(tray->nid.szTip) / sizeof(*tray->nid.szTip));
            SDL_free(tooltipw);
        }
    }

    // Only icons we create are owned by the tray, the default icon is shared
    if (icon) {
        tray->icon = CreateTrayIcon(icon);
    }
    if (tray->icon) {
        tray->nid.hIcon = tray->icon;
    } else {
        tray->nid.hIcon = LoadDefaultIcon();
    }

    Shell_NotifyIconW(NIM_ADD, &tray->nid);
    Shell_NotifyIconW(NIM_SETVERSION, &tray->nid);

    SetWindowLongPtr(tray->hwnd, GWLP_USERDATA, (LONG_PTR) tray);

    SDL_RegisterTray(tray);

    return tray;
}

SDL_Tray *SDL_CreateTray(SDL_Surface *icon, const char *tooltip)
{
    SDL_Tray *tray;
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) {
        return NULL;
    }
    if (icon) {
        SDL_SetPointerProperty(props, SDL_PROP_TRAY_CREATE_ICON_POINTER, icon);
    }
    if (tooltip) {
        SDL_SetStringProperty(props, SDL_PROP_TRAY_CREATE_TOOLTIP_STRING, tooltip);
    }
    tray = SDL_CreateTrayWithProperties(props);
    SDL_DestroyProperties(props);
    return tray;
}

void SDL_SetTrayIcon(SDL_Tray *tray, SDL_Surface *icon)
{
    if (!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return;
    }

    HICON old_icon = tray->icon;

    // Only icons we create are owned by the tray, the default icon is shared
    tray->icon = NULL;
    if (icon) {
        tray->icon = CreateTrayIcon(icon);
    }
    if (tray->icon) {
        tray->nid.hIcon = tray->icon;
    } else {
        tray->nid.hIcon = LoadDefaultIcon();
    }

    Shell_NotifyIconW(NIM_MODIFY, &tray->nid);

    if (old_icon) {
        DestroyIcon(old_icon);
    }
}

void SDL_SetTrayTooltip(SDL_Tray *tray, const char *tooltip)
{
    if (!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return;
    }

    if (tooltip) {
        wchar_t *tooltipw = WIN_UTF8ToStringW(tooltip);
        SDL_wcslcpy(tray->nid.szTip, tooltipw, sizeof(tray->nid.szTip) / sizeof(*tray->nid.szTip));
        SDL_free(tooltipw);
    } else {
        tray->nid.szTip[0] = '\0';
    }

    Shell_NotifyIconW(NIM_MODIFY, &tray->nid);
}

SDL_TrayMenu *SDL_CreateTrayMenu(SDL_Tray *tray)
{
    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        SDL_InvalidParamError("tray");
        return NULL;
    }

    tray->menu = (SDL_TrayMenu *)SDL_calloc(1, sizeof(*tray->menu));

    if (!tray->menu) {
        return NULL;
    }

    tray->menu->hMenu = CreatePopupMenu();
    tray->menu->parent_tray = tray;
    tray->menu->parent_entry = NULL;

    return tray->menu;
}

SDL_TrayMenu *SDL_GetTrayMenu(SDL_Tray *tray)
{
    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        SDL_InvalidParamError("tray");
        return NULL;
    }

    return tray->menu;
}

SDL_TrayMenu *SDL_CreateTraySubmenu(SDL_TrayEntry *entry)
{
    CHECK_PARAM(!entry) {
        SDL_InvalidParamError("entry");
        return NULL;
    }

    if (!entry->submenu) {
        SDL_SetError("Cannot create submenu for entry not created with SDL_TRAYENTRY_SUBMENU");
        return NULL;
    }

    return entry->submenu;
}

SDL_TrayMenu *SDL_GetTraySubmenu(SDL_TrayEntry *entry)
{
    CHECK_PARAM(!entry) {
        SDL_InvalidParamError("entry");
        return NULL;
    }

    return entry->submenu;
}

const SDL_TrayEntry **SDL_GetTrayEntries(SDL_TrayMenu *menu, int *count)
{
    CHECK_PARAM(!menu) {
        SDL_InvalidParamError("menu");
        return NULL;
    }

    if (count) {
        *count = menu->nEntries;
    }
    return (const SDL_TrayEntry **)menu->entries;
}

void SDL_RemoveTrayEntry(SDL_TrayEntry *entry)
{
    if (!entry) {
        return;
    }

    SDL_TrayMenu *menu = entry->parent;

    bool found = false;
    for (int i = 0; i < menu->nEntries - 1; i++) {
        if (menu->entries[i] == entry) {
            found = true;
        }

        if (found) {
            menu->entries[i] = menu->entries[i + 1];
        }
    }

    if (entry->submenu) {
        DestroySDLMenu(entry->submenu);
    }

    menu->nEntries--;
    SDL_TrayEntry **new_entries = (SDL_TrayEntry **)SDL_realloc(menu->entries, (menu->nEntries + 1) * sizeof(*new_entries));

    /* Not sure why shrinking would fail, but even if it does, we can live with a "too big" array */
    if (new_entries) {
        menu->entries = new_entries;
        menu->entries[menu->nEntries] = NULL;
    }

    if (!DeleteMenu(menu->hMenu, (UINT) entry->id, MF_BYCOMMAND)) {
        /* This is somewhat useless since we don't return anything, but might help with eventual bugs */
        SDL_SetError("Couldn't destroy tray entry");
    }

    SDL_free(entry);
}

SDL_TrayEntry *SDL_InsertTrayEntryAt(SDL_TrayMenu *menu, int pos, const char *label, SDL_TrayEntryFlags flags)
{
    CHECK_PARAM(!menu) {
        SDL_InvalidParamError("menu");
        return NULL;
    }

    CHECK_PARAM(pos < -1 || pos > menu->nEntries) {
        SDL_InvalidParamError("pos");
        return NULL;
    }

    int windows_compatible_pos = pos;

    if (pos == -1) {
        pos = menu->nEntries;
    } else if (pos == menu->nEntries) {
        windows_compatible_pos = -1;
    }

    SDL_TrayEntry *entry = (SDL_TrayEntry *)SDL_calloc(1, sizeof(*entry));
    if (!entry) {
        return NULL;
    }

    wchar_t *label_w = NULL;

    if (label && (label_w = escape_label(label)) == NULL) {
        SDL_free(entry);
        return NULL;
    }

    entry->parent = menu;
    entry->flags = flags;
    entry->callback = NULL;
    entry->userdata = NULL;
    entry->submenu = NULL;
    SDL_snprintf(entry->label_cache, sizeof(entry->label_cache), "%s", label ? label : "");

    if (label != NULL && flags & SDL_TRAYENTRY_SUBMENU) {
        entry->submenu = (SDL_TrayMenu *)SDL_calloc(1, sizeof(*entry->submenu));
        if (!entry->submenu) {
            SDL_free(entry);
            SDL_free(label_w);
            return NULL;
        }

        entry->submenu->hMenu = CreatePopupMenu();
        entry->submenu->nEntries = 0;
        entry->submenu->entries = NULL;
        entry->submenu->parent_entry = entry;
        entry->submenu->parent_tray = NULL;

        entry->id = (UINT_PTR) entry->submenu->hMenu;
    } else {
        entry->id = get_next_id();
    }

    SDL_TrayEntry **new_entries = (SDL_TrayEntry **)SDL_realloc(menu->entries, (menu->nEntries + 2) * sizeof(*new_entries));
    if (!new_entries) {
        SDL_free(entry);
        SDL_free(label_w);
        if (entry->submenu) {
            DestroyMenu(entry->submenu->hMenu);
            SDL_free(entry->submenu);
        }
        return NULL;
    }

    menu->entries = new_entries;
    menu->nEntries++;

    for (int i = menu->nEntries - 1; i > pos; i--) {
        menu->entries[i] = menu->entries[i - 1];
    }

    new_entries[pos] = entry;
    new_entries[menu->nEntries] = NULL;

    if (label == NULL) {
        InsertMenuW(menu->hMenu, windows_compatible_pos, MF_SEPARATOR | MF_BYPOSITION, entry->id, NULL);
    } else {
        UINT mf = MF_STRING | MF_BYPOSITION;
        if (flags & SDL_TRAYENTRY_SUBMENU) {
            mf = MF_POPUP;
        }

        if (flags & SDL_TRAYENTRY_DISABLED) {
            mf |= MF_DISABLED | MF_GRAYED;
        }

        if (flags & SDL_TRAYENTRY_CHECKED) {
            mf |= MF_CHECKED;
        }

        InsertMenuW(menu->hMenu, windows_compatible_pos, mf, entry->id, label_w);

        SDL_free(label_w);
    }

    return entry;
}

void SDL_SetTrayEntryLabel(SDL_TrayEntry *entry, const char *label)
{
    if (!entry) {
        return;
    }

    SDL_snprintf(entry->label_cache, sizeof(entry->label_cache), "%s", label);

    wchar_t *label_w = escape_label(label);

    if (!label_w) {
        return;
    }

    MENUITEMINFOW mii;
    mii.cbSize = sizeof(MENUITEMINFOW);
    mii.fMask = MIIM_STRING;

    mii.dwTypeData = label_w;
    mii.cch = (UINT) SDL_wcslen(label_w);

    if (!SetMenuItemInfoW(entry->parent->hMenu, (UINT) entry->id, FALSE, &mii)) {
        SDL_SetError("Couldn't update tray entry label");
    }

    SDL_free(label_w);
}

const char *SDL_GetTrayEntryLabel(SDL_TrayEntry *entry)
{
    CHECK_PARAM(!entry) {
        SDL_InvalidParamError("entry");
        return NULL;
    }

    return entry->label_cache;
}

void SDL_SetTrayEntryChecked(SDL_TrayEntry *entry, bool checked)
{
    if (!entry || !(entry->flags & SDL_TRAYENTRY_CHECKBOX)) {
        return;
    }

    CheckMenuItem(entry->parent->hMenu, (UINT) entry->id, checked ? MF_CHECKED : MF_UNCHECKED);
}

bool SDL_SetTrayVisible(SDL_Tray *tray, bool visible)
{
    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return SDL_InvalidParamError("tray");
    }

    if (visible) {
        tray->nid.dwState = 0;
    } else {
        tray->nid.dwState = NIS_HIDDEN;
    }
    if (!Shell_NotifyIconW(NIM_MODIFY, &tray->nid)) {
        return WIN_SetError("Shell_NotifyIcon");
    }
    return true;
}

bool SDL_GetTrayVisible(SDL_Tray *tray)
{
    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        SDL_InvalidParamError("tray");
        return false;
    }

    return !(tray->nid.dwState & NIS_HIDDEN);
}

bool SDL_ShowTrayMenu(SDL_Tray *tray, const SDL_FPoint *position)
{
    POINT pt;

    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return SDL_InvalidParamError("tray");
    }

    if (!tray->menu) {
        return SDL_SetError("The tray doesn't have a menu");
    }

    if (position) {
        pt.x = (LONG)SDL_floorf(position->x);
        pt.y = (LONG)SDL_floorf(position->y);
    } else if (!GetCursorPos(&pt)) {
        return WIN_SetError("GetCursorPos");
    }
    tray->menu_position = pt;

    if (tray->menu_pending) {
        return true;
    }

    // Show the menu after control returns to the event loop
    if (!PostMessage(tray->hwnd, WM_TRAYSHOWMENU, 0, 0)) {
        return WIN_SetError("PostMessage");
    }
    tray->menu_pending = true;
    return true;
}

bool SDL_GetTrayIconRect(SDL_Tray *tray, SDL_Rect *rect)
{
    CHECK_PARAM(!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return SDL_InvalidParamError("tray");
    }
    CHECK_PARAM(!rect) {
        return SDL_InvalidParamError("rect");
    }

    pfnShell_NotifyIconGetRect pShell_NotifyIconGetRect = NULL;
    HMODULE lib = GetModuleHandle(TEXT("shell32.dll"));
    if (lib) {
        pShell_NotifyIconGetRect = (pfnShell_NotifyIconGetRect)GetProcAddress(lib, "Shell_NotifyIconGetRect");
    }
    if (!pShell_NotifyIconGetRect) {
        return SDL_Unsupported();
    }

    RECT location;
    SDL_NOTIFYICONIDENTIFIER identifier;
    SDL_zero(identifier);
    identifier.cbSize = sizeof(identifier);
    identifier.hWnd = tray->hwnd;
    identifier.uID = tray->nid.uID;
    HRESULT result = pShell_NotifyIconGetRect(&identifier, &location);
    if (FAILED(result)) {
        return WIN_SetErrorFromHRESULT("Shell_NotifyIconGetRect", result);
    }

    rect->x = location.left;
    rect->y = location.top;
    rect->w = location.right - location.left;
    rect->h = location.bottom - location.top;
    return true;
}

bool SDL_GetTrayEntryChecked(SDL_TrayEntry *entry)
{
    if (!entry || !(entry->flags & SDL_TRAYENTRY_CHECKBOX)) {
        return false;
    }

    MENUITEMINFOW mii;
    mii.cbSize = sizeof(MENUITEMINFOW);
    mii.fMask = MIIM_STATE;

    GetMenuItemInfoW(entry->parent->hMenu, (UINT) entry->id, FALSE, &mii);

    return ((mii.fState & MFS_CHECKED) != 0);
}

void SDL_SetTrayEntryEnabled(SDL_TrayEntry *entry, bool enabled)
{
    if (!entry) {
        return;
    }

    EnableMenuItem(entry->parent->hMenu, (UINT) entry->id, MF_BYCOMMAND | (enabled ? MF_ENABLED : (MF_DISABLED | MF_GRAYED)));
}

bool SDL_GetTrayEntryEnabled(SDL_TrayEntry *entry)
{
    if (!entry) {
        return false;
    }

    MENUITEMINFOW mii;
    mii.cbSize = sizeof(MENUITEMINFOW);
    mii.fMask = MIIM_STATE;

    GetMenuItemInfoW(entry->parent->hMenu, (UINT) entry->id, FALSE, &mii);

    return ((mii.fState & MFS_ENABLED) != 0);
}

void SDL_SetTrayEntryCallback(SDL_TrayEntry *entry, SDL_TrayCallback callback, void *userdata)
{
    if (!entry) {
        return;
    }

    entry->callback = callback;
    entry->userdata = userdata;
}

bool SDL_SetTrayMenuOpenCallback(SDL_TrayMenu *menu, SDL_TrayMenuOpenCallback callback, void *userdata)
{
    CHECK_PARAM(!menu) {
        return SDL_InvalidParamError("menu");
    }

    menu->callback = callback;
    menu->userdata = userdata;
    return true;
}

void SDL_ClickTrayEntry(SDL_TrayEntry *entry)
{
	if (!entry) {
		return;
	}

	if (entry->flags & SDL_TRAYENTRY_CHECKBOX) {
		SDL_SetTrayEntryChecked(entry, !SDL_GetTrayEntryChecked(entry));
	}

	if (entry->callback) {
		entry->callback(entry->userdata, entry);
	}
}

SDL_TrayMenu *SDL_GetTrayEntryParent(SDL_TrayEntry *entry)
{
    CHECK_PARAM(!entry) {
        SDL_InvalidParamError("entry");
        return NULL;
    }

    return entry->parent;
}

SDL_TrayEntry *SDL_GetTrayMenuParentEntry(SDL_TrayMenu *menu)
{
    CHECK_PARAM(!menu) {
        SDL_InvalidParamError("menu");
        return NULL;
    }

    return menu->parent_entry;
}

SDL_Tray *SDL_GetTrayMenuParentTray(SDL_TrayMenu *menu)
{
    CHECK_PARAM(!menu) {
        SDL_InvalidParamError("menu");
        return NULL;
    }

    return menu->parent_tray;
}

void SDL_DestroyTray(SDL_Tray *tray)
{
    if (!SDL_ObjectValid(tray, SDL_OBJECT_TYPE_TRAY)) {
        return;
    }

    SDL_UnregisterTray(tray);

    Shell_NotifyIconW(NIM_DELETE, &tray->nid);

    if (tray->menu) {
        DestroySDLMenu(tray->menu);
    }

    if (tray->icon) {
        DestroyIcon(tray->icon);
    }

    if (tray->hwnd) {
        DestroyWindow(tray->hwnd);
    }

    SDL_free(tray);
}
