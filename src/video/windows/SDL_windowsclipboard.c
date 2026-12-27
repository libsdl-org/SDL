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

#if defined(SDL_VIDEO_DRIVER_WINDOWS) && !defined(SDL_PLATFORM_XBOXONE) && !defined(SDL_PLATFORM_XBOXSERIES)

#include "SDL_windowsvideo.h"
#include "SDL_windowswindow.h"
#include "../SDL_clipboard_c.h"
#include "../../events/SDL_events_c.h"
#include "../../events/SDL_clipboardevents_c.h"

#include <shlobj.h>

#ifndef INTERNET_MAX_URL_LENGTH
#define INTERNET_MAX_URL_LENGTH 2084
#endif

#define BFT_BITMAP 0x4d42 // 'BM'

// Assume we can directly read and write BMP fields without byte swapping
SDL_COMPILE_TIME_ASSERT(verify_byte_order, SDL_BYTEORDER == SDL_LIL_ENDIAN);

static UINT GetClipboardFormatPNG(void)
{
    static UINT format;

    if (!format) {
        format = RegisterClipboardFormat(TEXT("PNG"));
    }
    return format;
}

static UINT GetClipboardFormatHTML(void)
{
    static UINT format;

    if (!format) {
        format = RegisterClipboardFormat(TEXT("HTML Format"));
    }
    return format;
}

static BOOL WIN_OpenClipboardWithAttempts(SDL_VideoDevice *_this, int max_attempts)
{
    HWND hwnd = NULL;

    for (SDL_Window *window = _this->windows; window; window = window->next) {
        if (window->internal) {
            hwnd = window->internal->hwnd;
            break;
        }
    }

    for (int attempt = 0; attempt < max_attempts - 1; ++attempt) {
        if (OpenClipboard(hwnd)) {
            return TRUE;
        }
        SDL_Delay(10);
    }
    return OpenClipboard(hwnd);
}

static BOOL WIN_OpenClipboard(SDL_VideoDevice *_this)
{
    // Retry to open the clipboard in case another application has it open
    return WIN_OpenClipboardWithAttempts(_this, 3);
}

static void WIN_CloseClipboard(void)
{
    CloseClipboard();
}

static HANDLE WIN_ConvertBMPtoDIB(const void *bmp, size_t bmp_size, UINT *format)
{
    HANDLE hMem = NULL;

    if (bmp && bmp_size > sizeof(BITMAPFILEHEADER) && ((BITMAPFILEHEADER *)bmp)->bfType == BFT_BITMAP) {
        BITMAPFILEHEADER *pbfh = (BITMAPFILEHEADER *)bmp;
        BITMAPINFOHEADER *pbih = (BITMAPINFOHEADER *)((Uint8 *)bmp + sizeof(BITMAPFILEHEADER));
        size_t bih_size = pbih->biSize + pbih->biClrUsed * sizeof(RGBQUAD);
        size_t pixels_size = pbih->biSizeImage;

        if (pbih->biSize >= sizeof(BITMAPV5HEADER)) {
            *format = CF_DIBV5;
        } else {
            *format = CF_DIB;
        }

        if (pbfh->bfOffBits >= (sizeof(BITMAPFILEHEADER) + bih_size) &&
            (pbfh->bfOffBits + pixels_size) <= bmp_size) {
            const Uint8 *pixels = (const Uint8 *)bmp + pbfh->bfOffBits;
            size_t dib_size = bih_size + pixels_size;
            hMem = GlobalAlloc(GMEM_MOVEABLE, dib_size);
            if (hMem) {
                LPVOID dst = GlobalLock(hMem);
                if (dst) {
                    SDL_memcpy(dst, pbih, bih_size);
                    SDL_memcpy((Uint8 *)dst + bih_size, pixels, pixels_size);
                    GlobalUnlock(hMem);
                } else {
                    WIN_SetError("GlobalLock()");
                    GlobalFree(hMem);
                    hMem = NULL;
                }
            } else {
                SDL_OutOfMemory();
            }
        } else {
            SDL_SetError("Invalid BMP data");
        }
    } else {
        SDL_SetError("Invalid BMP data");
    }
    return hMem;
}

static void *WIN_ConvertDIBtoBMP(HANDLE hMem, size_t *size)
{
    void *bmp = NULL;
    size_t mem_size = GlobalSize(hMem);

    if (mem_size > sizeof(BITMAPINFOHEADER)) {
        LPVOID dib = GlobalLock(hMem);
        if (dib) {
            BITMAPINFOHEADER *pbih = (BITMAPINFOHEADER *)dib;

            // https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfoheader#color-tables
            size_t color_table_size;
            switch (pbih->biCompression) {
            case BI_RGB:
                if (pbih->biBitCount <= 8) {
                    color_table_size = sizeof(RGBQUAD) * (pbih->biClrUsed == 0 ? 1 << pbih->biBitCount : pbih->biClrUsed);
                } else {
                    color_table_size = 0;
                }
                break;
            case BI_BITFIELDS:
                color_table_size = 3 * sizeof(DWORD);
                break;
            case 6 /* BI_ALPHABITFIELDS */:
                // https://learn.microsoft.com/en-us/previous-versions/windows/embedded/aa452885(v=msdn.10)
                color_table_size = 4 * sizeof(DWORD);
                break;
            default: // FOURCC
                color_table_size = sizeof(RGBQUAD) * pbih->biClrUsed;
            }

            size_t bih_size = pbih->biSize + color_table_size;
            size_t dib_size = bih_size + pbih->biSizeImage;
            if (dib_size <= mem_size) {
                size_t bmp_size = sizeof(BITMAPFILEHEADER) + mem_size;
                bmp = SDL_malloc(bmp_size);
                if (bmp) {
                    BITMAPFILEHEADER *pbfh = (BITMAPFILEHEADER *)bmp;
                    pbfh->bfType = BFT_BITMAP;
                    pbfh->bfSize = (DWORD)bmp_size;
                    pbfh->bfReserved1 = 0;
                    pbfh->bfReserved2 = 0;
                    pbfh->bfOffBits = (DWORD)(sizeof(BITMAPFILEHEADER) + pbih->biSize + color_table_size);
                    SDL_memcpy((Uint8 *)bmp + sizeof(BITMAPFILEHEADER), dib, mem_size);
                    *size = bmp_size;
                }
            } else {
                SDL_SetError("Invalid BMP data");
            }
            GlobalUnlock(hMem);
        } else {
            WIN_SetError("GlobalLock()");
        }
    } else {
        SDL_SetError("Invalid BMP data");
    }
    return bmp;
}

// The HTML clipboard format is documented here:
// https://learn.microsoft.com/en-us/windows/win32/dataxchg/html-clipboard-format

static long GetCFHTMLOffset(const char *header, const char *key)
{
    const char *value = SDL_strstr(header, key);
    if (!value) {
        return -1;
    }
    value += SDL_strlen(key);

    return SDL_strtol(value, NULL, 10);
}

static void *WIN_ConvertCFHTMLToHTML(HANDLE hMem, size_t *size)
{
    char *html = NULL;
    size_t len = GlobalSize(hMem);
    const char *mem = (const char *)GlobalLock(hMem);
    if (!mem) {
        WIN_SetError("GlobalLock()");
        return NULL;
    }

    html = (char *)SDL_malloc(len + 1);
    if (html) {
        SDL_memcpy(html, mem, len);
        html[len] = '\0';
    }
    GlobalUnlock(hMem);

    if (!html) {
        return NULL;
    }

    // The header is a set of "Key:value" lines before the HTML content
    size_t header_len = 0;
    while (header_len < len && html[header_len] != '<') {
        ++header_len;
    }
    char saved = html[header_len];
    html[header_len] = '\0';
    long start = GetCFHTMLOffset(html, "StartHTML:");
    long end = GetCFHTMLOffset(html, "EndHTML:");
    if (start < 0 || end < start || (size_t)end > len) {
        // StartHTML and EndHTML are optional, so fall back to the fragment
        start = GetCFHTMLOffset(html, "StartFragment:");
        end = GetCFHTMLOffset(html, "EndFragment:");
    }
    html[header_len] = saved;

    if (start < 0 || end < start || (size_t)end > len) {
        SDL_SetError("Invalid HTML clipboard data");
        SDL_free(html);
        return NULL;
    }

    len = (size_t)(end - start);
    SDL_memmove(html, html + start, len);
    html[len] = '\0';
    *size = len;
    return html;
}

static bool WIN_SetClipboardHTML(SDL_VideoDevice *_this)
{
    static const char header_format[] =
        "Version:0.9\r\n"
        "StartHTML:%010d\r\n"
        "EndHTML:%010d\r\n"
        "StartFragment:%010d\r\n"
        "EndFragment:%010d\r\n";
    static const char start_marker[] = "<!--StartFragment-->";
    static const char end_marker[] = "<!--EndFragment-->";
    const char *prefix = "";
    const char *suffix = "";
    size_t clipboard_data_size = 0;
    const char *clipboard_data;
    bool result = true;

    clipboard_data = (const char *)_this->clipboard_callback(_this->clipboard_userdata, "text/html", &clipboard_data_size);
    if (!clipboard_data || !clipboard_data_size) {
        return true;
    }

    // Make a null terminated copy so we can search it
    char *html = (char *)SDL_malloc(clipboard_data_size + 1);
    if (!html) {
        return false;
    }
    SDL_memcpy(html, clipboard_data, clipboard_data_size);
    html[clipboard_data_size] = '\0';
    size_t html_len = SDL_strlen(html);

    // Figure out where the fragment is, wrapping it in a document if needed
    size_t fragment_start, fragment_end;
    const char *marker = SDL_strstr(html, start_marker);
    const char *marker_end = marker ? SDL_strstr(marker, end_marker) : NULL;
    const char *body = SDL_strcasestr(html, "<body");
    const char *body_start = body ? SDL_strchr(body, '>') : NULL;
    const char *body_end = body_start ? SDL_strcasestr(body_start, "</body") : NULL;
    if (marker && marker_end) {
        fragment_start = (marker + SDL_strlen(start_marker) - html);
        fragment_end = (marker_end - html);
    } else if (body_start && body_end) {
        fragment_start = (body_start + 1 - html);
        fragment_end = (body_end - html);
    } else {
        prefix = "<html><body><!--StartFragment-->";
        suffix = "<!--EndFragment--></body></html>";
        fragment_start = SDL_strlen(prefix);
        fragment_end = fragment_start + html_len;
    }

    int header_len = SDL_snprintf(NULL, 0, header_format, 0, 0, 0, 0);
    size_t prefix_len = SDL_strlen(prefix);
    size_t suffix_len = SDL_strlen(suffix);
    size_t total_len = header_len + prefix_len + html_len + suffix_len;
    if (total_len > SDL_MAX_SINT32) {
        SDL_free(html);
        return SDL_SetError("HTML clipboard data too large");
    }

    HANDLE hMem = GlobalAlloc(GMEM_MOVEABLE, total_len + 1);
    if (hMem) {
        char *dst = (char *)GlobalLock(hMem);
        if (dst) {
            SDL_snprintf(dst, header_len + 1, header_format,
                         header_len, (int)total_len,
                         (int)(header_len + fragment_start), (int)(header_len + fragment_end));
            dst += header_len;
            SDL_memcpy(dst, prefix, prefix_len);
            dst += prefix_len;
            SDL_memcpy(dst, html, html_len);
            dst += html_len;
            SDL_memcpy(dst, suffix, suffix_len);
            dst += suffix_len;
            *dst = '\0';
            GlobalUnlock(hMem);

            if (!SetClipboardData(GetClipboardFormatHTML(), hMem)) {
                result = WIN_SetError("Couldn't set clipboard data");
                GlobalFree(hMem);
            }
        } else {
            result = WIN_SetError("GlobalLock()");
            GlobalFree(hMem);
        }
    } else {
        result = SDL_OutOfMemory();
    }
    SDL_free(html);
    return result;
}

static void *WIN_ConvertHDropToURI(const DROPFILES *files, size_t *size)
{
    SDL_VideoData *viddata = SDL_GetVideoDevice()->internal;
    int len = 0;

    // Compute the total size.
    if (files->fWide) {
        WCHAR url[INTERNET_MAX_URL_LENGTH];

        for (const WCHAR *fs = (WCHAR *)((BYTE *)files + files->pFiles); *fs; fs += SDL_wcslen(fs) + 1) {
            DWORD urlLen = SDL_arraysize(url);
            if (SUCCEEDED(viddata->UrlCreateFromPathW(fs, url, &urlLen, 0))) {
                const int utf8Len = WIN_WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, url, -1, NULL, 0, NULL, NULL);
                if (utf8Len) {
                    len += utf8Len + 1;
                }
            }
        }
    } else {
        CHAR url[INTERNET_MAX_URL_LENGTH];

        for (const CHAR *fs = (CHAR *)((BYTE *)files + files->pFiles); *fs; fs += SDL_strlen(fs) + 1) {
            DWORD urlLen = SDL_arraysize(url);
            if (SUCCEEDED(viddata->UrlCreateFromPathA(fs, url, &urlLen, 0))) {
                len += urlLen + 2;
            }
        }
    }

    if (!len) {
        WIN_SetError("Invalid DROPFILES data");
        return NULL;
    }

    ++len;
    char *buf = SDL_malloc(len);
    if (!buf) {
        return NULL;
    }
    char *pos = buf;

    // Build the URI list.
    if (files->fWide) {
        WCHAR url[INTERNET_MAX_URL_LENGTH];

        for (const WCHAR *fs = (WCHAR *)((BYTE *)files + files->pFiles); *fs; fs += SDL_wcslen(fs) + 1) {
            DWORD urlLen = SDL_arraysize(url);
            if (SUCCEEDED(viddata->UrlCreateFromPathW(fs, url, &urlLen, 0))) {
                const int utf8Len = WIN_WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, url, -1, pos, len, NULL, NULL);
                if (utf8Len) {
                    pos += utf8Len - 1; // Overwrite the trailing zero
                    *pos++ = '\r';
                    *pos++ = '\n';
                    len -= utf8Len + 1;
                }
            }
        }
    } else {
        CHAR url[INTERNET_MAX_URL_LENGTH];

        for (const CHAR *fs = (CHAR *)((BYTE *)files + files->pFiles); *fs; fs += SDL_strlen(fs) + 1) {
            DWORD urlLen = SDL_arraysize(url);
            if (SUCCEEDED(viddata->UrlCreateFromPathA(fs, url, &urlLen, 0))) {
                pos += urlLen;
                *pos++ = '\r';
                *pos++ = '\n';
                len -= urlLen + 2;
            }
        }
    }

    *pos++ = '\0';
    *size = (size_t)(pos - buf);
    return buf;
}

static bool WIN_SetClipboardHDrop(SDL_VideoDevice *_this)
{
    SDL_VideoData *viddata = SDL_GetVideoDevice()->internal;
    int len = 0;
    WCHAR url[INTERNET_MAX_URL_LENGTH];
    WCHAR path[MAX_PATH];

    size_t clipboard_data_size = 0;
    const char *uri = _this->clipboard_callback(_this->clipboard_userdata, "text/uri-list", &clipboard_data_size);
    if (!uri || !clipboard_data_size) {
        return false;
    }

    char *str = SDL_strdup(uri);
    if (!str) {
        return false;
    }

    // Calculate the total length first.
    char *saveptr = NULL;
    char *token = SDL_strtok_r(str, "\r\n", &saveptr);
    while (token) {
        if (SDL_strncasecmp(token, "file:/", 6) == 0) {
            if (MultiByteToWideChar(CP_UTF8, 0, token, -1, url, SDL_arraysize(url))) {
                DWORD pathLen = SDL_arraysize(path);
                if (SUCCEEDED(viddata->PathCreateFromUrlW(url, path, &pathLen, 0))) {
                    len += pathLen + 1; // pathLen does not contain the terminating null character.
                }
            }
        }
        token = SDL_strtok_r(NULL, "\r\n", &saveptr);
    }
    SDL_free(str);

    // No "file:/" URLs? Nothing to do.
    if (!len) {
        return false;
    }

    // The DROPFILES list terminates with a double trailing null.
    ++len;

    // Allocate for the fill pass.
    str = SDL_strdup(uri);
    if (!str) {
        return false;
    }

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + (sizeof(WCHAR) * len));
    if (!hMem) {
        SDL_OutOfMemory();
        SDL_free(str);
        return false;
    }

    DROPFILES *files = GlobalLock(hMem);
    if (!files) {
        WIN_SetError("GlobalLock()");
        GlobalFree(hMem);
        SDL_free(str);
        return false;
    }

    files->fWide = TRUE;
    files->pFiles = sizeof(DROPFILES);
    WCHAR *fs = (WCHAR *)((BYTE *)files + files->pFiles);

    saveptr = NULL;
    token = SDL_strtok_r(str, "\r\n", &saveptr);
    while (token) {
        if (SDL_strncasecmp(token, "file:/", 6) == 0) {
            if (MultiByteToWideChar(CP_UTF8, 0, token, -1, url, SDL_arraysize(url))) {
                DWORD pathLen = SDL_arraysize(path);
                if (SUCCEEDED(viddata->PathCreateFromUrlW(url, fs, &pathLen, 0))) {
                    fs += pathLen + 1; // pathLen does not contain the terminating null character.
                }
            }
        }

        token = SDL_strtok_r(NULL, "\r\n", &saveptr);
    }
    SDL_free(str);

    if (!SetClipboardData(CF_HDROP, hMem)) {
        WIN_SetError("Couldn't set clipboard data");
        return false;
    }

    return true;
}

static bool WIN_SetClipboardImage(SDL_VideoDevice *_this, const char *mime_type)
{
    UINT format = 0;
    HANDLE hMem = NULL;
    size_t clipboard_data_size;
    const void *clipboard_data;
    bool result = true;

    clipboard_data = _this->clipboard_callback(_this->clipboard_userdata, mime_type, &clipboard_data_size);
    if (clipboard_data && clipboard_data_size > 0) {
        if (SDL_strcmp(mime_type, "image/bmp") == 0) {
            hMem = WIN_ConvertBMPtoDIB(clipboard_data, clipboard_data_size, &format);
        } else if (SDL_strcmp(mime_type, "image/png") == 0) {
            format = GetClipboardFormatPNG();
            hMem = GlobalAlloc(GMEM_MOVEABLE, clipboard_data_size);
            if (hMem) {
                LPVOID dst = GlobalLock(hMem);
                if (dst) {
                    SDL_memcpy(dst, clipboard_data, clipboard_data_size);
                    GlobalUnlock(hMem);
                } else {
                    result = WIN_SetError("GlobalLock()");
                    GlobalFree(hMem);
                    hMem = NULL;
                }
            } else {
                result = SDL_OutOfMemory();
            }
        } else {
            result = SDL_SetError("Unknown image format");
        }
        if (hMem) {
            // Save the image to the clipboard
            if (!SetClipboardData(format, hMem)) {
                result = WIN_SetError("Couldn't set clipboard data");
            }
        } else {
            // WIN_ConvertBMPtoDIB() set the error
            result = false;
        }
    }
    return result;
}

static bool WIN_SetClipboardText(SDL_VideoDevice *_this, const char *mime_type)
{
    HANDLE hMem;
    size_t clipboard_data_size;
    const void *clipboard_data;
    bool result = true;

    clipboard_data = _this->clipboard_callback(_this->clipboard_userdata, mime_type, &clipboard_data_size);
    if (clipboard_data && clipboard_data_size > 0) {
        SIZE_T i, size;
        LPWSTR tstr = (WCHAR *)SDL_iconv_string("UTF-16LE", "UTF-8", (const char *)clipboard_data, clipboard_data_size);
        if (!tstr) {
            return SDL_SetError("Couldn't convert text from UTF-8");
        }

        // Find out the size of the data
        for (size = 0, i = 0; tstr[i]; ++i, ++size) {
            if (tstr[i] == '\n' && (i == 0 || tstr[i - 1] != '\r')) {
                // We're going to insert a carriage return
                ++size;
            }
        }
        size = (size + 1) * sizeof(*tstr);

        // Save the data to the clipboard
        hMem = GlobalAlloc(GMEM_MOVEABLE, size);
        if (hMem) {
            LPWSTR dst = (LPWSTR)GlobalLock(hMem);
            if (dst) {
                // Copy the text over, adding carriage returns as necessary
                for (i = 0; tstr[i]; ++i) {
                    if (tstr[i] == '\n' && (i == 0 || tstr[i - 1] != '\r')) {
                        *dst++ = '\r';
                    }
                    *dst++ = tstr[i];
                }
                *dst = 0;
                GlobalUnlock(hMem);
            }

            if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
                result = WIN_SetError("Couldn't set clipboard data");
            }
        } else {
            result = SDL_OutOfMemory();
        }
        SDL_free(tstr);
    }
    return result;
}

bool WIN_SetClipboardData(SDL_VideoDevice *_this)
{
    SDL_VideoData *data = _this->internal;
    size_t i;
    bool result = true;

    /* I investigated delayed clipboard rendering, and at least with text and image
     * formats you have to use an output window, not SDL_HelperWindow, and the system
     * requests them being rendered immediately, so there isn't any benefit.
     */

    if (WIN_OpenClipboard(_this)) {
        EmptyClipboard();

        // Set the clipboard text
        for (i = 0; i < _this->num_clipboard_mime_types; ++i) {
            const char *mime_type = _this->clipboard_mime_types[i];
            if (SDL_strcmp(mime_type, "text/html") == 0) {
                // This is set separately below
                continue;
            }

            bool is_uri_file_list = SDL_strcmp(mime_type, "text/uri-list") == 0;

            /* If a list of URLs is present, try to set CF_HDROP from them.
             * If no "file:/" URLs are present, just treat it as text.
             */
            if (is_uri_file_list) {
                is_uri_file_list = WIN_SetClipboardHDrop(_this);
            }
            if (SDL_IsTextMimeType(mime_type) && !is_uri_file_list) {
                if (!WIN_SetClipboardText(_this, mime_type)) {
                    result = false;
                }
                // Only set the first clipboard text
                break;
            }
        }

        // Set the clipboard HTML
        for (i = 0; i < _this->num_clipboard_mime_types; ++i) {
            if (SDL_strcmp(_this->clipboard_mime_types[i], "text/html") == 0) {
                if (!WIN_SetClipboardHTML(_this)) {
                    result = false;
                }
                break;
            }
        }

        // Set the clipboard image
        for (i = 0; i < _this->num_clipboard_mime_types; ++i) {
            const char *mime_type = _this->clipboard_mime_types[i];

            if (SDL_strcmp(mime_type, "image/bmp") == 0 ||
                SDL_strcmp(mime_type, "image/png") == 0) {
                if (!WIN_SetClipboardImage(_this, mime_type)) {
                    result = false;
                }
                break;
            }
        }

        data->clipboard_count = GetClipboardSequenceNumber();
        WIN_CloseClipboard();
    } else {
        result = WIN_SetError("Couldn't open clipboard");
    }
    return result;
}

void *WIN_GetClipboardData(SDL_VideoDevice *_this, const char *mime_type, size_t *size)
{
    void *data = NULL;

    if (SDL_strcmp(mime_type, "text/uri-list") == 0) {
        if (IsClipboardFormatAvailable(CF_HDROP)) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem = GetClipboardData(CF_HDROP);
                if (hMem) {
                    data = GlobalLock(hMem);
                    if (data) {
                        data = WIN_ConvertHDropToURI(data, size);
                        GlobalUnlock(hMem);
                    }
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        }
    } else if (SDL_strcmp(mime_type, "text/html") == 0) {
        if (IsClipboardFormatAvailable(GetClipboardFormatHTML())) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem = GetClipboardData(GetClipboardFormatHTML());
                if (hMem) {
                    data = WIN_ConvertCFHTMLToHTML(hMem, size);
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        }
    } else if (SDL_IsTextMimeType(mime_type)) {
        char *text = NULL;

        if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem;
                LPTSTR str;

                hMem = GetClipboardData(CF_UNICODETEXT);
                if (hMem) {
                    str = (LPTSTR)GlobalLock(hMem);
                    if (str) {
                        text = WIN_StringToUTF8W(str);
                        GlobalUnlock(hMem);
                    } else {
                        WIN_SetError("Couldn't lock clipboard data");
                    }
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        } else if (IsClipboardFormatAvailable(CF_TEXT)) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem;
                LPCSTR str;

                hMem = GetClipboardData(CF_TEXT);
                if (hMem) {
                    str = (LPCSTR)GlobalLock(hMem);
                    if (str) {
                        text = SDL_strdup(str);
                        GlobalUnlock(hMem);
                    } else {
                        WIN_SetError("Couldn't lock clipboard data");
                    }
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        }
        if (!text) {
            text = SDL_strdup("");
        }
        data = text;
        *size = SDL_strlen(text);
    } else if (SDL_strcmp(mime_type, "image/bmp") == 0) {
        if (IsClipboardFormatAvailable(CF_DIBV5)) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem = GetClipboardData(CF_DIBV5);
                if (hMem) {
                    data = WIN_ConvertDIBtoBMP(hMem, size);
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        } else if (IsClipboardFormatAvailable(CF_DIB)) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem = GetClipboardData(CF_DIB);
                if (hMem) {
                    data = WIN_ConvertDIBtoBMP(hMem, size);
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        }

    } else if (SDL_strcmp(mime_type, "image/png") == 0) {
        if (IsClipboardFormatAvailable(GetClipboardFormatPNG())) {
            if (WIN_OpenClipboard(_this)) {
                HANDLE hMem = GetClipboardData(GetClipboardFormatPNG());
                if (hMem) {
                    size_t mem_size = GlobalSize(hMem);
                    void *mem = GlobalLock(hMem);
                    if (mem) {
                        data = SDL_malloc(mem_size);
                        if (data) {
                            SDL_memcpy(data, mem, mem_size);
                            *size = mem_size;
                        }
                        GlobalUnlock(hMem);
                    } else {
                        WIN_SetError("Couldn't lock clipboard data");
                    }
                } else {
                    WIN_SetError("Couldn't get clipboard data");
                }
                WIN_CloseClipboard();
            } else {
                WIN_SetError("Couldn't open clipboard");
            }
        }

    } else {
        data = SDL_GetInternalClipboardData(_this, mime_type, size);
    }
    return data;
}

bool WIN_HasClipboardData(SDL_VideoDevice *_this, const char *mime_type)
{
    if (SDL_strcmp(mime_type, "text/html") == 0) {
        if (IsClipboardFormatAvailable(GetClipboardFormatHTML())) {
            return true;
        }
    } else if (SDL_strcmp(mime_type, "text/uri-list") == 0) {
        if (IsClipboardFormatAvailable(CF_HDROP)) {
            return true;
        }
    } else if (SDL_IsTextMimeType(mime_type)) {
        if (IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(CF_TEXT)) {
            return true;
        }
    } else if (SDL_strcmp(mime_type, "image/bmp") == 0) {
        if (IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB)) {
            return true;
        }
    } else if (SDL_strcmp(mime_type, "image/png") == 0) {
        if (IsClipboardFormatAvailable(GetClipboardFormatPNG())) {
            return true;
        }
    }
    return SDL_HasInternalClipboardData(_this, mime_type);
}

static int GetClipboardFormatMimeType(UINT format, char *name)
{
    const char *mime_type = NULL;

    switch (format) {
    case CF_TEXT:
        mime_type = "text/plain";
        break;
    case CF_UNICODETEXT:
        mime_type = "text/plain;charset=utf-8";
        break;
    case CF_DIB:
    case CF_DIBV5:
        mime_type = "image/bmp";
        break;
    case CF_HDROP:
        mime_type = "text/uri-list";
        break;
    default:
        if (format == GetClipboardFormatPNG()) {
            mime_type = "image/png";
        } else if (format == GetClipboardFormatHTML()) {
            mime_type = "text/html";
        }
        break;
    }
    if (mime_type) {
        size_t len = SDL_strlen(mime_type) + 1;
        if (name) {
            SDL_memcpy(name, mime_type, len);
        }
        return (int)len;
    }
    return 0;
}

static bool GetMimeTypes(char ***pmime_types, int *pnformats)
{
    char **new_mime_types = NULL;
    bool opened;

    *pnformats = 0;

    // This is called while polling, so don't wait if another application has the clipboard open
    opened = WIN_OpenClipboardWithAttempts(SDL_GetVideoDevice(), 1);
    if (opened) {
        int nformats = 0;
        UINT format = 0;
        int formatsSz = 0;
        bool have_image_bmp = false;
        for ( ; ; ) {
            format = EnumClipboardFormats(format);
            if (!format) {
                break;
            }

#ifdef DEBUG_CLIPBOARD
            char name[128] = { 0 };
            GetClipboardFormatNameA(format, name, sizeof(name));
            SDL_Log("Clipboard format: %d (0x%x), '%s'", format, format, name);
#endif

            if (format == CF_DIB || format == CF_DIBV5) {
                if (have_image_bmp) {
                    // We have already registered this format
                    continue;
                }
                have_image_bmp = true;
            }

            int len = GetClipboardFormatMimeType(format, NULL);
            if (len > 0) {
                ++nformats;
                formatsSz += len;
            }
        }

        have_image_bmp = false;
        new_mime_types = SDL_AllocateTemporaryMemory((nformats + 1) * sizeof(char *) + formatsSz);
        if (new_mime_types) {
            format = 0;
            char *strPtr = (char *)(new_mime_types + nformats + 1);
            int i = 0;
            for ( ; ; ) {
                format = EnumClipboardFormats(format);
                if (!format) {
                    break;
                }

                if (format == CF_DIB || format == CF_DIBV5) {
                    if (have_image_bmp) {
                        // We have already registered this format
                        continue;
                    }
                    have_image_bmp = true;
                }

                int len = GetClipboardFormatMimeType(format, strPtr);
                if (len > 0) {
                    new_mime_types[i++] = strPtr;
                    strPtr += len;
                }
            }

            new_mime_types[nformats] = NULL;
            *pnformats = nformats;
        }
        WIN_CloseClipboard();
    }
    *pmime_types = new_mime_types;
    return opened;
}

void WIN_CheckClipboardUpdate(struct SDL_VideoData *data)
{
    DWORD count = GetClipboardSequenceNumber();
    if (count != data->clipboard_count) {
        if (count) {
            char **new_mime_types = NULL;
            int nformats = 0;
            if (!GetMimeTypes(&new_mime_types, &nformats)) {
                // Another application has the clipboard open, try again later
                return;
            }
            if (new_mime_types) {
                if (data->clipboard_count > 0 || nformats > 0) {
                    SDL_SendClipboardUpdate(false, new_mime_types, nformats);
                }
            }
        }
        data->clipboard_count = count;
    }
}

#endif // SDL_VIDEO_DRIVER_WINDOWS
