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

#ifndef SDL_iokitjoystick_mfi_h_
#define SDL_iokitjoystick_mfi_h_

// Used by the MFi driver to identify controllers seen by IOKit and decide which driver handles them

// Information about a device seen by IOKit
typedef struct
{
    Uint16 bus;
    Uint16 vendor_id;
    Uint16 product_id;
    char *name;      // Should be freed with SDL_free()
    bool opened;     // IOKit opened a joystick for this device
    SDL_GUID guid;   // The IOKit joystick GUID, if opened
} DARWIN_KnownDeviceInfo;

extern void DARWIN_UpdateDevices(void);
extern bool DARWIN_ClaimKnownDevice(const void *owner, const char *product_string, Uint16 vendor_id, Uint16 product_id, DARWIN_KnownDeviceInfo *info);
extern void DARWIN_BeginClaims(const void **owners, int num_owners);
extern void DARWIN_SetPreferMFi(const void *owner, bool prefer_MFI);

#endif // SDL_iokitjoystick_mfi_h_
