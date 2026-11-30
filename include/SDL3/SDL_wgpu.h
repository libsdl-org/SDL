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

/* WIKI CATEGORY: WGPU */

/**
 * # CategoryWGPU
 *
 * Video support for WebGPU.
 */

#ifndef SDL_wgpu_h_
#define SDL_wgpu_h_

#include <SDL3/SDL_video.h>

#include <SDL3/SDL_begin_code.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef WEBGPU_H_
#define WGPU_OBJECT_ATTRIBUTE(object) typedef struct object##Impl *object;

WGPU_OBJECT_ATTRIBUTE(WGPUSurface)
WGPU_OBJECT_ATTRIBUTE(WGPUInstance)

#undef WGPU_OBJECT_ATTRIBUTE
#endif

/**
 * Create a new WebGPU surface.
 *
 * This will not configure the surface.
 *
 * \param window the window which the surface will attach itself to.
 * \param instance a WebGPU instance.
 * \param surface a pointer to a WGPUSurface handle to output the newly
 *                created WebGPU surface.
 * \returns true on success or false on failure; call SDL_GetError() for more
 *          information.
 *
 * \since This function is available since SDL 3.6.0.
 *
 * \sa SDL_WGPU_DestroySurface
 */
extern SDL_DECLSPEC bool SDLCALL SDL_WGPU_CreateSurface(SDL_Window *window, WGPUInstance instance, WGPUSurface *surface);

/**
 * Destroy a WebGPU surface.
 *
 * \param surface the surface to destroy.
 *
 * \since This function is available since SDL 3.6.0.
 *
 * \sa SDL_WGPU_CreateSurface
 */
extern SDL_DECLSPEC void SDLCALL SDL_WGPU_DestroySurface(WGPUSurface surface);

#ifdef __cplusplus
}
#endif
#include <SDL3/SDL_close_code.h>

#endif /* SDL_wgpu_h_ */
