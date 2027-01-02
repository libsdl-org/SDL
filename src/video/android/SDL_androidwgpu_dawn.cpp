#include "SDL_internal.h"

#if defined(SDL_VIDEO_WEBGPU) && defined(SDL_VIDEO_DRIVER_ANDROID)
#include "../SDL_sysvideo.h"
#include "../SDL_wgpu_defs.h"
#include "SDL_androidwgpu.h"


bool ANDROID_WGPU_CreateSurface(SDL_VideoDevice *_this, SDL_Window *window, WGPUInstance instance, WGPUSurface *surface)
{
    SDL_PropertiesID windowProperties = SDL_GetWindowProperties(window);
    void *window_pointer = SDL_GetPointerProperty(windowProperties, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, 0);

    WGPUSurfaceDescriptor desc;
    WGPUSurfaceSourceAndroidNativeWindow source;

    source.window = window_pointer;
    source.chain.sType = WGPUSType_SurfaceSourceAndroidNativeWindow;
    source.chain.next = NULL;

    desc.label = { NULL, WGPU_STRLEN };
    desc.nextInChain = &source.chain;

    *surface = wgpuInstanceCreateSurface(instance, &desc);
    if (!*surface) {
        SDL_SetError("Failed to create WebGPU surface!");
        return false;
    }
    return true;
}

void ANDROID_WGPU_DestroySurface(WGPUSurface surface) { wgpuSurfaceRelease(surface); }

#endif
