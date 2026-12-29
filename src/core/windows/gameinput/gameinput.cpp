// Copyright (c) Microsoft Corporation.
//
// This file is licensed under the MIT License.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

// Start SDL modifications
#include "SDL_internal.h"

#ifdef HAVE_GAMEINPUT_H

#ifdef _MBCS
#undef _MBCS
#endif
#define _UNICODE
#define UNICODE
// End SDL modifications

#include <windows.h>
#include <unknwn.h>
#include <stdint.h>

// Start SDL modifications

// Checks to see if two GUID are the same.
extern "C" BOOL WIN_IsEqualGUID(const GUID *a, const GUID *b);

// !! File has been modified for compatibility with pre-c++11 toolchains

#ifndef RRF_SUBKEY_WOW6432KEY
#define RRF_SUBKEY_WOW6432KEY 0x00020000
#endif

#define memcpy_s(DST, DST_SIZE, SRC, SRC_SIZE) SDL_memcpy(DST, SRC, SDL_min(DST_SIZE, SRC_SIZE))
#define wcscpy_s(DST, DST_SIZE, SRC) SDL_wcslcpy(DST, SRC, DST_SIZE)
#define wcscat_s(DST, DST_SIZE, SRC) SDL_wcslcat(DST, SRC, DST_SIZE)
#define wcslen(S) SDL_wcslen(S)

#if __cplusplus < 2011003L
#define noexcept
#define nullptr NULL
#endif

// Additional changes:
// - Removed unused `static uint32_t g_productType = PRODUCT_UNDEFINED;`
// - Removed unused `static HMODULE g_ntdllDll = nullptr;`
// End SDL modifications

namespace GameInput {


//
//  GDK Compatibility
//

/* SDL modifications: use typedef for c++98 copatibility */
typedef DWORD (WINAPI * Gi_GetFileVersionInfoSizeWFn)(
    _In_ LPCWSTR lptstrFilename,
    _Out_opt_ LPDWORD lpdwHandle);

typedef BOOL (WINAPI * Gi_GetFileVersionInfoWFn)(
    _In_ LPCWSTR lptstrFilename,
    _Reserved_ DWORD dwHandle,
    _In_ DWORD dwLen,
    _Out_writes_bytes_(dwLen) LPVOID lpData);

typedef BOOL (WINAPI * Gi_VerQueryValueWFn)(
    _In_ LPCVOID pBlock,
    _In_ LPCWSTR lpSubBlock,
    _Outptr_result_buffer_(_Inexpressible_("buffer can be PWSTR or DWORD*")) LPVOID* lplpBuffer,
    _Out_ PUINT puLen);

typedef LSTATUS (WINAPI * Gi_RegGetValueWFn)(
    _In_ HKEY hkey,
    _In_opt_ LPCWSTR lpSubKey,
    _In_opt_ LPCWSTR lpValue,
    _In_ DWORD dwFlags,
    _Out_opt_ LPDWORD pdwType,
    _Out_writes_bytes_to_opt_(*pcbData, *pcbData) PVOID pvData,
    _Inout_opt_ LPDWORD pcbData);

static const DWORD GI_RRF_RT_REG_SZ = 0x00000002;
static const DWORD GI_RRF_SUBKEY_WOW6432KEY = 0x00020000;


//
//  Constants
//

static const IID IID_IGameInput_v0 = {0x11be2a7e, 0x4254, 0x445a, {0x9c, 0x09, 0xff, 0xc4, 0x0f, 0x00, 0x69, 0x18}};


//
//  Globals
//

static HMODULE g_gameInputDll = nullptr;
static HMODULE g_advapi32Dll = nullptr;
static HMODULE g_versionDll = nullptr;


//
//  Macros
//

#define RETURN_HR_IF(hr, condition) { bool _condition = (condition); if(_condition) { return (hr); } }
#define RETURN_HR_IF_NULL(hr, ptr) RETURN_HR_IF(hr, ((ptr) == nullptr))
#define RETURN_IF_FAILED(x) { HRESULT _hr = (x); if (FAILED(_hr)) { return _hr; } }
#define RETURN_IF_NULL_ALLOC(ptr) RETURN_HR_IF_NULL(E_OUTOFMEMORY, ptr)

#define RETURN_WIN32(error) { return HRESULT_FROM_WIN32(error); }
#define RETURN_IF_WIN32_ERROR(error) { if (error != ERROR_SUCCESS) { RETURN_WIN32(error); } }
#define RETURN_IF_WIN32_BOOL_FALSE(condition) { if (condition == FALSE) { RETURN_WIN32(GetLastError()); } }
#define RETURN_LAST_ERROR_IF(condition) { bool _condition = (condition); if(_condition) { RETURN_WIN32(GetLastError()); } }
#define RETURN_LAST_ERROR_IF_NULL(ptr) RETURN_LAST_ERROR_IF((ptr) == NULL)


//
//  Containers
//

template <typename T>
class Vector
{
public:
    Vector()
        : m_data(nullptr) /* SDL modification: c++98 compatibility */
        , m_count(0)
        , m_capacity(0)
    {
    }

    ~Vector()
    {
        if (m_data != nullptr)
        {
            LocalFree(m_data);
        }
    }

    HRESULT Resize(
        size_t count) noexcept
    {
        if (count > m_capacity)
        {
            const size_t capacity = (m_capacity + count) * 2;

            T* const data = static_cast<T*>(LocalAlloc(LPTR, capacity * sizeof(T)));
            RETURN_IF_NULL_ALLOC(data);

            if (m_data != nullptr)
            {
                memcpy_s(data, count * sizeof(T), m_data, m_count * sizeof(T));
                LocalFree(m_data);
            }

            m_data = data;
            m_capacity = capacity;
        }

        m_count = count;

        return S_OK;
    }

    size_t GetCount() const noexcept
    {
        return m_count;
    }

    T& operator[](
        size_t index) noexcept
    {
        return m_data[index];
    }

    const T& operator[](
        size_t index) const noexcept
    {
        return m_data[index];
    }

    operator const T*() const noexcept
    {
        return m_data;
    }

    operator T*() noexcept
    {
        return m_data;
    }

private:
    T*     m_data;
    size_t m_count;
    size_t m_capacity;
};

template <typename T>
class String
{
public:
    HRESULT Assign(
        _In_z_ const wchar_t* string)
    {
        RETURN_IF_FAILED(Resize(wcslen(string)));
        wcscpy_s(m_string, m_string.GetCount(), string);

        return S_OK;
    }

    HRESULT Append(
        _In_z_ const T* part) noexcept
    {
        const size_t stringLength = GetLength();
        const size_t partLength = wcslen(part);
        const size_t totalLength = stringLength + partLength;

        if (totalLength >= m_string.GetCount())
        {
            RETURN_IF_FAILED(Resize(totalLength));
        }

        wcscat_s(m_string, m_string.GetCount(), part);

        return S_OK;
    }

    HRESULT Resize(
        size_t length) noexcept
    {
        if (length >= m_string.GetCount())
        {
            RETURN_IF_FAILED(m_string.Resize(length + 1));
        }

        if (m_string.GetCount() > 0)
        {
            m_string[m_string.GetCount() - 1] = 0;
        }

        return S_OK;
    }

    size_t GetLength() const noexcept
    {
        const size_t count = m_string.GetCount();
        return count == 0 ? count : count - 1;
    }

    operator const T*() const noexcept
    {
        return m_string;
    }

    operator T*() noexcept
    {
        return m_string;
    }

    const T& GetBack() const noexcept
    {
        return m_string[m_string.GetCount() - 1];
    }

private:
    Vector<T> m_string;
};

typedef String<wchar_t> WString; /* SDL modification: c++98 compatibility */


//
//  Helpers
//

template <typename T>
static HRESULT GetModuleProc(
    _In_ HMODULE module,
    _In_z_ const char* name,
    _Out_ T* proc) noexcept
{
    *proc = reinterpret_cast<T>(reinterpret_cast<uintptr_t>(GetProcAddress(module, name)));
    RETURN_LAST_ERROR_IF_NULL(*proc);

    return S_OK;
}

template <typename T>
static HRESULT LoadSystemModuleProc(
    _In_ HMODULE* module,
    _In_z_ const wchar_t* path,
    _In_z_ const char* name,
    _Out_ T* proc) noexcept
{
    *proc = nullptr;

    if (*module == nullptr)
    {
        *module = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        RETURN_LAST_ERROR_IF_NULL(*module);
    }

    RETURN_IF_FAILED(GetModuleProc(*module, name, proc));

    return S_OK;
}

static HRESULT GetSystemDirectory(
    _Inout_ WString* systemDir) noexcept
{
    uint32_t length = ::GetSystemDirectoryW(nullptr, 0);
    RETURN_LAST_ERROR_IF(length == 0);
    RETURN_IF_FAILED(systemDir->Resize(length));

    length = ::GetSystemDirectoryW(*systemDir, length) + 1;
    RETURN_LAST_ERROR_IF(length == 0);
    RETURN_IF_FAILED(systemDir->Resize(length));

    return S_OK;
}

static HRESULT GetApplicationDirectory(
    _Inout_ WString* appDir) noexcept
{
    // GetModuleFileName does not report the required buffer size; grow until the
    // full module path fits, capping retries to avoid unbounded allocation.

    DWORD capacity = MAX_PATH;
    DWORD length = 0;

    for (;;)
    {
        RETURN_IF_FAILED(appDir->Resize(capacity));

        SetLastError(ERROR_SUCCESS);
        length = ::GetModuleFileNameW(nullptr, *appDir, capacity + 1);
        RETURN_LAST_ERROR_IF(length == 0);

        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            break;
        }

        if (capacity >= 0x8000)
        {
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        capacity *= 2;
    }

    // Trim the executable filename, leaving only the directory path.

    wchar_t* const path = *appDir;
    while (length > 0 && path[length - 1] != L'\\' && path[length - 1] != L'/')
    {
        length--;
    }

    path[length] = L'\0';

    return S_OK;
}

static HRESULT GetRedistDirectory(
    _Inout_ WString* redistDir) noexcept
{
    static const wchar_t RedistDirRegPath[] = L"SOFTWARE\\Microsoft\\GameInput"; /* SDL modification: c++98 compatibility */

#if defined(_M_IX86)
    // RedistDir names the 64-bit folder and cannot be repurposed - copies of this file
    // are statically linked into shipped titles. RedistDirX86 is additive instead, so
    // an installer predating it simply fails the lookup and the caller moves on.
    static const wchar_t RedistDirValueName[] = L"RedistDirX86"; /* SDL modification: c++98 compatibility */
#else
    static const wchar_t RedistDirValueName[] = L"RedistDir"; /* SDL modification: c++98 compatibility */
#endif

    Gi_RegGetValueWFn regGetValue = nullptr;
    RETURN_IF_FAILED(LoadSystemModuleProc(
        &g_advapi32Dll,
        L"advapi32.dll",
        "RegGetValueW",
        &regGetValue));

    DWORD cbSize = 0;
    RETURN_IF_WIN32_ERROR(static_cast<DWORD>(regGetValue(
        HKEY_LOCAL_MACHINE,
        RedistDirRegPath,
        RedistDirValueName,
        GI_RRF_RT_REG_SZ | GI_RRF_SUBKEY_WOW6432KEY,
        nullptr,
        nullptr,
        &cbSize)));

    redistDir->Resize(cbSize / sizeof(wchar_t));

    RETURN_IF_WIN32_ERROR(static_cast<DWORD>(regGetValue(
        HKEY_LOCAL_MACHINE,
        RedistDirRegPath,
        RedistDirValueName,
        GI_RRF_RT_REG_SZ | GI_RRF_SUBKEY_WOW6432KEY,
        nullptr,
        *redistDir,
        &cbSize)));

    redistDir->Resize(cbSize / sizeof(wchar_t));

    return S_OK;
}

static HRESULT GetFileVersion(
    _In_z_ const wchar_t* path,
    _Out_ uint64_t* version) noexcept
{
    *version = 0;

    Gi_GetFileVersionInfoSizeWFn getFileVersionInfoSize = nullptr;
    RETURN_IF_FAILED(LoadSystemModuleProc(
        &g_versionDll,
        L"version.dll",
        "GetFileVersionInfoSizeW",
        &getFileVersionInfoSize));

    Gi_GetFileVersionInfoWFn getFileVersionInfo = nullptr;
    RETURN_IF_FAILED(LoadSystemModuleProc(
        &g_versionDll,
        L"version.dll",
        "GetFileVersionInfoW",
        &getFileVersionInfo));

    Gi_VerQueryValueWFn verQueryValue = nullptr;
    RETURN_IF_FAILED(LoadSystemModuleProc(
        &g_versionDll,
        L"version.dll",
        "VerQueryValueW",
        &verQueryValue));

    DWORD unused = 0;
    const DWORD bufferSize = getFileVersionInfoSize(path, &unused);
    RETURN_LAST_ERROR_IF(bufferSize == 0);

    Vector<uint8_t> buffer;
    RETURN_IF_FAILED(buffer.Resize(bufferSize));
    RETURN_IF_WIN32_BOOL_FALSE(getFileVersionInfo(
        path,
        0,
        static_cast<DWORD>(buffer.GetCount()),
        buffer));

    UINT verLength = 0;
    VS_FIXEDFILEINFO* verInfo = nullptr;
    RETURN_IF_WIN32_BOOL_FALSE(verQueryValue(
        buffer,
        L"\\",
        reinterpret_cast<LPVOID*>(&verInfo),
        &verLength));

    ULARGE_INTEGER li = {};
    li.HighPart = verInfo->dwFileVersionMS;
    li.LowPart = verInfo->dwFileVersionLS;

    *version = li.QuadPart;

    return S_OK;
}

static bool FileExists(
    _In_z_ const wchar_t* path) noexcept
{
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || attributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        return false;
    }

    return true;
}

static bool GetFileInfo(
    _In_z_ const wchar_t* path,
    _Out_ uint64_t* version) noexcept
{
    *version = 0;

    if (FileExists(path))
    {
        // Best effort attempt to get DLL verison; will return zero
        // on platforms which do not support this query.

        (void)GetFileVersion(path, version);
        return true;
    }

    return false;
}

static HRESULT PathJoin(
    _In_z_ const wchar_t* path1,
    _In_z_ const wchar_t* path2,
    _Inout_ WString* result) noexcept
{
    if (*path1 == 0)
    {
        return result->Assign(path2);
    }

    if (*path2 == 0)
    {
        return result->Assign(path1);
    }

    RETURN_IF_FAILED(result->Assign(path1));

    if (result->GetBack() != L'\\' && result->GetBack() != L'/')
    {
        RETURN_IF_FAILED(result->Append(L"\\"));
    }

    if (path2[0] == L'\\' || path2[0] == L'/')
    {
        RETURN_IF_FAILED(result->Append(path2 + 1));
    }
    else
    {
        RETURN_IF_FAILED(result->Append(path2));
    }

    return S_OK;
}


//
//  Loader
//

static HRESULT LoadGameInputDll(
    _Out_ HMODULE* module) noexcept
{
    *module = nullptr;

    WString systemDir;
    RETURN_IF_FAILED(GetSystemDirectory(&systemDir));

    WString inboxPath;
    uint64_t inboxVersion = 0;
    const bool validInbox =
        SUCCEEDED(PathJoin(systemDir, L"GameInput.dll", &inboxPath)) &&
        GetFileInfo(inboxPath, &inboxVersion);

    // GameInputRedist.dll can be found in System32 and Program Files;
    // check both locations for improved compatibility.

    WString redistDir;
    WString redistPath;
    uint64_t redistVersion = 0;

#if defined(_M_IX86)
    // Only the 64-bit redist is ever deployed to the system directory, and copies of it
    // exist in SysWOW64, which is where a 32-bit process resolves that directory. Probe
    // the architecture-specific Program Files location first so a wrong-bitness file
    // cannot mask it and leave the loader with a module it is unable to load.

    bool validRedist =
        SUCCEEDED(GetRedistDirectory(&redistDir)) &&
        SUCCEEDED(PathJoin(redistDir, L"GameInputRedist.dll", &redistPath)) &&
        GetFileInfo(redistPath, &redistVersion);

    if (!validRedist)
    {
        validRedist =
            SUCCEEDED(PathJoin(systemDir, L"GameInputRedist.dll", &redistPath)) &&
            GetFileInfo(redistPath, &redistVersion);
    }
#else
    bool validRedist =
        SUCCEEDED(PathJoin(systemDir, L"GameInputRedist.dll", &redistPath)) &&
        GetFileInfo(redistPath, &redistVersion);

    if (!validRedist)
    {
        validRedist =
            SUCCEEDED(GetRedistDirectory(&redistDir)) &&
            SUCCEEDED(PathJoin(redistDir, L"GameInputRedist.dll", &redistPath)) &&
            GetFileInfo(redistPath, &redistVersion);
    }
#endif

    WString appDir;
    WString sideloadedPath;
    uint64_t sideloadedVersion = 0;
    const bool validSideloaded =
        SUCCEEDED(GetApplicationDirectory(&appDir)) &&
        SUCCEEDED(PathJoin(appDir, L"GameInputRedist.dll", &sideloadedPath)) &&
        GetFileInfo(sideloadedPath, &sideloadedVersion);

    // Select the candidate with the highest version. Ties prefer redist over inbox
    // and sideloaded over both, matching the order in which candidates are evaluated.

    const wchar_t* path = nullptr;
    uint64_t version = 0;

    if (validInbox)
    {
        path = inboxPath;
        version = inboxVersion;
    }
    if (validRedist && (path == nullptr || redistVersion >= version))
    {
        path = redistPath;
        version = redistVersion;
    }
    if (validSideloaded && (path == nullptr || sideloadedVersion >= version))
    {
        path = sideloadedPath;
        version = sideloadedVersion;
    }

    RETURN_HR_IF_NULL(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), path);

    *module = LoadLibraryW(path);
    RETURN_LAST_ERROR_IF_NULL(*module);

    return S_OK;
}

static HRESULT GameInputCreateWithVersion(
    _In_ REFIID riid,
    _COM_Outptr_ LPVOID* ppv) noexcept
{
    *ppv = nullptr;

    if (g_gameInputDll == nullptr)
    {
        RETURN_IF_FAILED(LoadGameInputDll(&g_gameInputDll));
    }

    typedef HRESULT (STDAPICALLTYPE *GameInputInitializeFn)(
        _In_ REFIID riid,
        _COM_Outptr_ LPVOID* ppv);

    GameInputInitializeFn gameInputInitialize = nullptr;
    if (SUCCEEDED(GetModuleProc(g_gameInputDll, "GameInputInitialize", &gameInputInitialize)))
    {
        return gameInputInitialize(riid, ppv);
    }

    // SDL modification: use WIN_IsEqualGUID instead of ::operator== to avoid a dependency on memcmp
    if (WIN_IsEqualGUID(&riid, &IID_IGameInput_v0))
    {
        // All recent versions of GameInput support the GameInputInitialize export. As we
        // did not find it via above query, we must be running an old version of GameInput
        // which only supports the v0 API. Don't attempt to use it for newer API versions.

        typedef HRESULT (STDAPICALLTYPE *GameInputCreateFn)(
            _COM_Outptr_ LPVOID* ppv);

        GameInputCreateFn gameInputCreate = nullptr;
        if (SUCCEEDED(GetModuleProc(g_gameInputDll, "GameInputCreate", &gameInputCreate)))
        {
            return gameInputCreate(ppv);
        }

        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    return E_NOINTERFACE;
}


} // namespace GameInput


//
//  Exports
//

STDAPI GameInputInitialize(
    _In_ REFIID riid,
    _COM_Outptr_ LPVOID* ppv) noexcept
{
    return GameInput::GameInputCreateWithVersion(riid, ppv);
}

// Start SDL modifications
#endif // HAVE_GAMEINPUT_H
// End SDL modifications
