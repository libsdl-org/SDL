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

#ifdef SDL_VIDEO_RENDER_GPU

#include "../../events/SDL_windowevents_c.h"
#include "../../video/SDL_pixels_c.h"
#include "../../video/SDL_sysvideo.h"
#include "../../video/SDL_yuv_c.h"
#include "../SDL_d3dmath.h"
#include "../SDL_sysrender.h"
#include "SDL_gpu_util.h"
#include "SDL_pipeline_gpu.h"
#include "SDL_shaders_gpu.h"

typedef struct GPU_VertexShaderUniformData
{
    Float4X4 mvp;
} GPU_VertexShaderUniformData;

typedef struct GPU_SimpleFragmentShaderUniformData
{
    float color_scale;
} GPU_SimpleFragmentShaderUniformData;

typedef struct GPU_AdvancedFragmentShaderUniformData
{
    float output_type;
    float texture_type;
    float input_type;
    float color_scale;

    float texel_width;
    float texel_height;
    float texture_width;
    float texture_height;

    float tonemap_method;
    float tonemap_factor1;
    float tonemap_factor2;
    float sdr_white_point;

    float YCbCr_matrix[16];
} GPU_AdvancedFragmentShaderUniformData;

// These should mirror the definitions in shaders/texture_advanced.frag.hlsl
static const float TONEMAP_NONE = 0;
//static const float TONEMAP_LINEAR = 1;
static const float TONEMAP_CHROME = 2;

//static const float TEXTURETYPE_NONE = 0;
static const float TEXTURETYPE_RGB = 1;
static const float TEXTURETYPE_RGB_PIXELART = 2;
static const float TEXTURETYPE_RGBA = 3;
static const float TEXTURETYPE_RGBA_PIXELART = 4;
static const float TEXTURETYPE_PALETTE_NEAREST = 5;
static const float TEXTURETYPE_PALETTE_LINEAR = 6;
static const float TEXTURETYPE_PALETTE_PIXELART = 7;
static const float TEXTURETYPE_NV12 = 8;
static const float TEXTURETYPE_NV21 = 9;
static const float TEXTURETYPE_YUV = 10;

static const float INPUTTYPE_UNSPECIFIED = 0;
static const float INPUTTYPE_SRGB = 1;
static const float INPUTTYPE_SCRGB = 2;
static const float INPUTTYPE_HDR10 = 3;

static const float OUTPUTTYPE_SRGB = 1;
static const float OUTPUTTYPE_SCRGB = 2;
static const float OUTPUTTYPE_HDR10 = 3;

typedef struct GPU_RenderData
{
    bool external_device;
    SDL_GPUDevice *device;
    GPU_Shaders shaders;
    GPU_PipelineCache pipeline_cache;

    struct
    {
        SDL_GPUTexture *texture;
        SDL_GPUTextureFormat format;
        Uint32 width;
        Uint32 height;
    } backbuffer;

    bool pixel_size_changed;

    struct
    {
        SDL_GPUSwapchainComposition composition;
        SDL_GPUPresentMode present_mode;
    } swapchain;

    struct
    {
        SDL_GPUTransferBuffer *transfer_buf;
        SDL_GPUBuffer *buffer;
        Uint32 buffer_size;
    } vertices;

    struct
    {
        SDL_GPURenderPass *render_pass;
        SDL_Texture *render_target;
        SDL_GPUCommandBuffer *command_buffer;
        SDL_GPUColorTargetInfo color_attachment;
        SDL_GPUViewport viewport;
        SDL_Rect scissor;
        bool scissor_enabled;
        bool scissor_was_enabled;
    } state;

    SDL_GPUSampler *samplers[RENDER_SAMPLER_COUNT];
} GPU_RenderData;

typedef struct GPU_PaletteData
{
    SDL_GPUTexture *texture;
} GPU_PaletteData;

typedef struct GPU_TextureData
{
    bool external_texture;
    SDL_GPUTexture *texture;
    SDL_GPUTextureFormat format;
    SDL_GPUTransferBuffer *transfer_buffer;
    bool locked;
    SDL_Rect locked_rect;
    int locked_pitch;
    const float *YCbCr_matrix;
    // YV12 texture support
    bool yuv;
    bool external_texture_u;
    bool external_texture_v;
    SDL_GPUTexture *textureU;
    SDL_GPUTexture *textureV;

    // NV12 texture support
    bool nv12;
    bool external_texture_nv;
    SDL_GPUTexture *textureNV;
} GPU_TextureData;

// TODO: Sort this list based on what the GPU driver prefers?
static const SDL_PixelFormat supported_formats[] = {
    SDL_PIXELFORMAT_BGRA32, // SDL_PIXELFORMAT_ARGB8888 on little endian systems
    SDL_PIXELFORMAT_RGBA32,
    SDL_PIXELFORMAT_BGRX32,
    SDL_PIXELFORMAT_RGBX32,
    SDL_PIXELFORMAT_ABGR2101010,
    SDL_PIXELFORMAT_RGBA64_FLOAT,
    SDL_PIXELFORMAT_RGB565,
    SDL_PIXELFORMAT_ARGB1555,
    SDL_PIXELFORMAT_ARGB4444
};

static bool CreateBackbuffer(SDL_Renderer *renderer, Uint32 w, Uint32 h)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    SDL_GPUTextureCreateInfo tci;
    SDL_zero(tci);
    tci.width = w;
    tci.height = h;
    tci.format = SDL_GetGPUSwapchainTextureFormat(data->device, renderer->window);
    tci.layer_count_or_depth = 1;
    tci.num_levels = 1;
    tci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    tci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

    SDL_ReleaseGPUTexture(data->device, data->backbuffer.texture);

    SDL_zero(data->backbuffer);

    data->backbuffer.texture = SDL_CreateGPUTexture(data->device, &tci);
    if (!data->backbuffer.texture) {
        return false;
    }

    data->backbuffer.width = tci.width;
    data->backbuffer.height = tci.height;
    data->backbuffer.format = tci.format;

    return true;
}

// This method is called when the window's size changes.
static void GPU_UpdateForWindowSizeChange(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    int w, h;

    if (SDL_GetWindowSizeInPixels(renderer->window, &w, &h) && w > 0 && h > 0 &&
        ((Uint32)w != data->backbuffer.width || (Uint32)h != data->backbuffer.height)) {
        CreateBackbuffer(renderer, w, h);
    }
}

static void GPU_WindowEvent(SDL_Renderer *renderer, const SDL_WindowEvent *event)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        data->pixel_size_changed = true;
    }
}

static bool GPU_SupportsBlendMode(SDL_Renderer *renderer, SDL_BlendMode blendMode)
{
    SDL_BlendFactor srcColorFactor = SDL_GetBlendModeSrcColorFactor(blendMode);
    SDL_BlendFactor srcAlphaFactor = SDL_GetBlendModeSrcAlphaFactor(blendMode);
    SDL_BlendOperation colorOperation = SDL_GetBlendModeColorOperation(blendMode);
    SDL_BlendFactor dstColorFactor = SDL_GetBlendModeDstColorFactor(blendMode);
    SDL_BlendFactor dstAlphaFactor = SDL_GetBlendModeDstAlphaFactor(blendMode);
    SDL_BlendOperation alphaOperation = SDL_GetBlendModeAlphaOperation(blendMode);

    if (GPU_ConvertBlendFactor(srcColorFactor) == SDL_GPU_BLENDFACTOR_INVALID ||
        GPU_ConvertBlendFactor(srcAlphaFactor) == SDL_GPU_BLENDFACTOR_INVALID ||
        GPU_ConvertBlendOperation(colorOperation) == SDL_GPU_BLENDOP_INVALID ||
        GPU_ConvertBlendFactor(dstColorFactor) == SDL_GPU_BLENDFACTOR_INVALID ||
        GPU_ConvertBlendFactor(dstAlphaFactor) == SDL_GPU_BLENDFACTOR_INVALID ||
        GPU_ConvertBlendOperation(alphaOperation) == SDL_GPU_BLENDOP_INVALID) {
        return false;
    }

    return true;
}

static bool GPU_CreatePalette(SDL_Renderer *renderer, SDL_TexturePalette *palette)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    GPU_PaletteData *palettedata = (GPU_PaletteData *)SDL_calloc(1, sizeof(*palettedata));
    if (!palettedata) {
        return false;
    }
    palette->internal = palettedata;

    SDL_GPUTextureCreateInfo tci;
    SDL_zero(tci);
    tci.format = SDL_GetGPUTextureFormatFromPixelFormat(SDL_PIXELFORMAT_RGBA32);
    tci.layer_count_or_depth = 1;
    tci.num_levels = 1;
    tci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tci.width = 256;
    tci.height = 1;
    tci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    palettedata->texture = SDL_CreateGPUTexture(data->device, &tci);
    if (!palettedata->texture) {
        return false;
    }
    return true;
}

static bool GPU_UpdatePalette(SDL_Renderer *renderer, SDL_TexturePalette *palette, int ncolors, SDL_Color *colors)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    GPU_PaletteData *palettedata = (GPU_PaletteData *)palette->internal;
    const Uint32 data_size = ncolors * sizeof(*colors);

    SDL_GPUTransferBufferCreateInfo tbci;
    SDL_zero(tbci);
    tbci.size = data_size;
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;

    SDL_GPUTransferBuffer *tbuf = SDL_CreateGPUTransferBuffer(data->device, &tbci);
    if (tbuf == NULL) {
        return false;
    }

    Uint8 *output = SDL_MapGPUTransferBuffer(data->device, tbuf, false);
    SDL_memcpy(output, colors, data_size);
    SDL_UnmapGPUTransferBuffer(data->device, tbuf);

    SDL_GPUCommandBuffer *cbuf = data->state.command_buffer;
    SDL_GPUCopyPass *cpass = SDL_BeginGPUCopyPass(cbuf);

    SDL_GPUTextureTransferInfo tex_src;
    SDL_zero(tex_src);
    tex_src.transfer_buffer = tbuf;
    tex_src.rows_per_layer = 1;
    tex_src.pixels_per_row = ncolors;

    SDL_GPUTextureRegion tex_dst;
    SDL_zero(tex_dst);
    tex_dst.texture = palettedata->texture;
    tex_dst.x = 0;
    tex_dst.y = 0;
    tex_dst.w = ncolors;
    tex_dst.h = 1;
    tex_dst.d = 1;

    SDL_UploadToGPUTexture(cpass, &tex_src, &tex_dst, false);
    SDL_EndGPUCopyPass(cpass);
    SDL_ReleaseGPUTransferBuffer(data->device, tbuf);

    return true;
}

static void GPU_DestroyPalette(SDL_Renderer *renderer, SDL_TexturePalette *palette)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    GPU_PaletteData *palettedata = (GPU_PaletteData *)palette->internal;

    if (palettedata) {
        SDL_ReleaseGPUTexture(data->device, palettedata->texture);
        SDL_free(palettedata);
    }
}

static bool GPU_CreateUploadBuffer(GPU_RenderData *renderdata, SDL_Texture *texture, const SDL_Rect *rect, SDL_GPUTransferBuffer **tbuf);

static bool GPU_CreateTexture(SDL_Renderer *renderer, SDL_Texture *texture, SDL_PropertiesID create_props)
{
    GPU_RenderData *renderdata = (GPU_RenderData *)renderer->internal;
    GPU_TextureData *data;
    SDL_GPUTextureFormat format;
    SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;

    data = (GPU_TextureData *)SDL_calloc(1, sizeof(*data));
    if (!data) {
        return false;
    }
    texture->internal = data;

    switch (texture->format) {
    case SDL_PIXELFORMAT_INDEX8:
    case SDL_PIXELFORMAT_YV12:
    case SDL_PIXELFORMAT_IYUV:
    case SDL_PIXELFORMAT_I444:
    case SDL_PIXELFORMAT_NV12:
    case SDL_PIXELFORMAT_NV21:
        format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        break;
    case SDL_PIXELFORMAT_P010:
    case SDL_PIXELFORMAT_I0FL:
    case SDL_PIXELFORMAT_I4FL:
        format = SDL_GPU_TEXTUREFORMAT_R16_UNORM;
        break;
    default:
        format = SDL_GetGPUTextureFormatFromPixelFormat(texture->format);
        break;
    }
    // Render targets use formats matching their own colorspace, so an sRGB target behaves like an sRGB swap chain
    const SDL_Colorspace format_colorspace = (texture->access == SDL_TEXTUREACCESS_TARGET) ? texture->colorspace : renderer->output_colorspace;
    if (format_colorspace == SDL_COLORSPACE_SRGB_LINEAR) {
        switch (format) {
        case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
            format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
            break;
        case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
            format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
            break;
        default:
            break;
        }
    }
    if (format == SDL_GPU_TEXTUREFORMAT_INVALID) {
        return SDL_SetError("Texture format %s not supported by SDL_GPU",
                            SDL_GetPixelFormatName(texture->format));
    }
    data->format = format;

    if (texture->access == SDL_TEXTUREACCESS_TARGET) {
        usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    }

    SDL_GPUTextureCreateInfo tci;
    SDL_zero(tci);
    tci.format = format;
    tci.layer_count_or_depth = 1;
    tci.num_levels = 1;
    tci.usage = usage;
    tci.width = texture->w;
    tci.height = texture->h;
    tci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    tci.props = create_props;

    data->texture = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, NULL);
    if (data->texture) {
        data->external_texture = true;
    } else {
        data->texture = SDL_CreateGPUTexture(renderdata->device, &tci);
        if (!data->texture) {
            return false;
        }
    }

    SDL_PropertiesID props = SDL_GetTextureProperties(texture);
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, data->texture);

    if (texture->format == SDL_PIXELFORMAT_YV12 ||
        texture->format == SDL_PIXELFORMAT_IYUV ||
        texture->format == SDL_PIXELFORMAT_I0FL) {
        data->yuv = true;

        tci.width = (tci.width + 1) / 2;
        tci.height = (tci.height + 1) / 2;

        data->textureU = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_U_POINTER, NULL);
        if (data->textureU) {
            data->external_texture_u = true;
        } else {
            data->textureU = SDL_CreateGPUTexture(renderdata->device, &tci);
            if (!data->textureU) {
                return false;
            }
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_U_POINTER, data->textureU);

        data->textureV = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_V_POINTER, NULL);
        if (data->textureV) {
            data->external_texture_v = true;
        } else {
            data->textureV = SDL_CreateGPUTexture(renderdata->device, &tci);
            if (!data->textureV) {
                return false;
            }
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_V_POINTER, data->textureV);

        const int bits_per_pixel = (texture->format == SDL_PIXELFORMAT_I0FL) ? 16 : 8;
        data->YCbCr_matrix = SDL_GetYCbCRtoRGBConversionMatrix(texture->colorspace, texture->w, texture->h, bits_per_pixel);
        if (!data->YCbCr_matrix) {
            return SDL_SetError("Unsupported YUV colorspace");
        }
    }
    if (texture->format == SDL_PIXELFORMAT_I444 ||
        texture->format == SDL_PIXELFORMAT_I4FL) {
        data->yuv = true;

        data->textureU = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_U_POINTER, NULL);
        if (data->textureU) {
            data->external_texture_u = true;
        } else {
            data->textureU = SDL_CreateGPUTexture(renderdata->device, &tci);
            if (!data->textureU) {
                return false;
            }
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_U_POINTER, data->textureU);

        data->textureV = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_V_POINTER, NULL);
        if (data->textureV) {
            data->external_texture_v = true;
        } else {
            data->textureV = SDL_CreateGPUTexture(renderdata->device, &tci);
            if (!data->textureV) {
                return false;
            }
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_V_POINTER, data->textureV);

        const int bits_per_pixel = (texture->format == SDL_PIXELFORMAT_I4FL) ? 16 : 8;
        data->YCbCr_matrix = SDL_GetYCbCRtoRGBConversionMatrix(texture->colorspace, texture->w, texture->h, bits_per_pixel);
        if (!data->YCbCr_matrix) {
            return SDL_SetError("Unsupported YUV colorspace");
        }
    }
    if (texture->format == SDL_PIXELFORMAT_NV12 ||
        texture->format == SDL_PIXELFORMAT_NV21 ||
        texture->format == SDL_PIXELFORMAT_P010) {
        data->nv12 = true;

        data->textureNV = SDL_GetPointerProperty(create_props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_UV_POINTER, NULL);
        if (data->textureNV) {
            data->external_texture_nv = true;
        } else {
            tci.width = ((tci.width + 1) / 2);
            tci.height = ((tci.height + 1) / 2);
            if (texture->format == SDL_PIXELFORMAT_P010) {
                tci.format = SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
            } else {
                tci.format = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
            }

            data->textureNV = SDL_CreateGPUTexture(renderdata->device, &tci);
            if (!data->textureNV) {
                return false;
            }
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_GPU_TEXTURE_UV_POINTER, data->textureNV);

        const int bits_per_pixel = (texture->format == SDL_PIXELFORMAT_P010) ? 10 : 8;
        data->YCbCr_matrix = SDL_GetYCbCRtoRGBConversionMatrix(texture->colorspace, texture->w, texture->h, bits_per_pixel);
        if (!data->YCbCr_matrix) {
            return SDL_SetError("Unsupported YUV colorspace");
        }
    }

    if (texture->access == SDL_TEXTUREACCESS_STREAMING) {
        const SDL_Rect rect = { 0, 0, texture->w, texture->h };
        if (!GPU_CreateUploadBuffer(renderdata, texture, &rect, &data->transfer_buffer)) {
            return false;
        }
    }
    return true;
}

typedef struct GPU_UploadPlane
{
    SDL_GPUTexture *texture;
    int texel_size;
    int x, y, w, h;
    Uint64 offset;
    int pitch;
} GPU_UploadPlane;

static int GPU_GetUploadPitch(SDL_Texture *texture, int w)
{
    // D3D12 requires 256 byte aligned rows for texture uploads
    const int GPU_UPLOAD_PITCH_ALIGNMENT = 256;
    const int row_size = w * SDL_BYTESPERPIXEL(texture->format);
    return (row_size + (GPU_UPLOAD_PITCH_ALIGNMENT - 1)) & ~(GPU_UPLOAD_PITCH_ALIGNMENT - 1);
}

static int GPU_GetUploadPlanes(SDL_Texture *texture, const SDL_Rect *rect, int pitch, GPU_UploadPlane planes[3], Uint64 *size)
{
    GPU_TextureData *data = (GPU_TextureData *)texture->internal;
    const int bpp = SDL_BYTESPERPIXEL(texture->format);
    int num_planes = 0;
    Uint64 offset = 0;

    GPU_UploadPlane *plane = &planes[num_planes++];
    plane->texture = data->texture;
    plane->texel_size = bpp;
    plane->x = rect->x;
    plane->y = rect->y;
    plane->w = rect->w;
    plane->h = rect->h;
    plane->offset = offset;
    plane->pitch = pitch;
    offset += (Uint64)plane->h * plane->pitch;

    if (data->nv12) {
        plane = &planes[num_planes++];
        plane->texture = data->textureNV;
        plane->texel_size = bpp * 2;
        plane->x = rect->x / 2;
        plane->y = rect->y / 2;
        plane->w = (rect->w + 1) / 2;
        plane->h = (rect->h + 1) / 2;
        plane->offset = offset;
        if (texture->format == SDL_PIXELFORMAT_P010) {
            plane->pitch = (pitch + 3) & ~3;
        } else {
            plane->pitch = (pitch + 1) & ~1;
        }
        offset += (Uint64)plane->h * plane->pitch;

    } else if (data->yuv) {
        const bool full_chroma = (texture->format == SDL_PIXELFORMAT_I444 || texture->format == SDL_PIXELFORMAT_I4FL);

        for (int i = 0; i < 2; ++i) {
            plane = &planes[num_planes++];
            // YV12 has the V plane first
            if (texture->format == SDL_PIXELFORMAT_YV12) {
                plane->texture = (i == 0) ? data->textureV : data->textureU;
            } else {
                plane->texture = (i == 0) ? data->textureU : data->textureV;
            }
            plane->texel_size = bpp;
            if (full_chroma) {
                plane->x = rect->x;
                plane->y = rect->y;
                plane->w = rect->w;
                plane->h = rect->h;
                plane->pitch = pitch;
            } else {
                plane->x = rect->x / 2;
                plane->y = rect->y / 2;
                plane->w = (rect->w + 1) / 2;
                plane->h = (rect->h + 1) / 2;
                plane->pitch = ((pitch / bpp + 1) / 2) * bpp;
            }
            plane->offset = offset;
            offset += (Uint64)plane->h * plane->pitch;
        }
    }

    *size = offset;
    return num_planes;
}

static bool GPU_CreateUploadBuffer(GPU_RenderData *renderdata, SDL_Texture *texture, const SDL_Rect *rect, SDL_GPUTransferBuffer **tbuf)
{
    GPU_UploadPlane planes[3];
    Uint64 size;

    GPU_GetUploadPlanes(texture, rect, GPU_GetUploadPitch(texture, rect->w), planes, &size);
    if (size > SDL_MAX_UINT32) {
        return SDL_SetError("update size overflow");
    }

    SDL_GPUTransferBufferCreateInfo tbci;
    SDL_zero(tbci);
    tbci.size = (Uint32)size;
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;

    *tbuf = SDL_CreateGPUTransferBuffer(renderdata->device, &tbci);
    if (!*tbuf) {
        return false;
    }
    return true;
}

static bool GPU_UploadPlanes(GPU_RenderData *renderdata, SDL_GPUTransferBuffer *tbuf, const GPU_UploadPlane *planes, int num_planes)
{
    SDL_GPUCopyPass *cpass = SDL_BeginGPUCopyPass(renderdata->state.command_buffer);
    if (!cpass) {
        return false;
    }

    for (int i = 0; i < num_planes; ++i) {
        const GPU_UploadPlane *plane = &planes[i];

        SDL_GPUTextureTransferInfo tex_src;
        SDL_zero(tex_src);
        tex_src.transfer_buffer = tbuf;
        tex_src.offset = (Uint32)plane->offset;
        tex_src.pixels_per_row = plane->pitch / plane->texel_size;
        tex_src.rows_per_layer = plane->h;

        SDL_GPUTextureRegion tex_dst;
        SDL_zero(tex_dst);
        tex_dst.texture = plane->texture;
        tex_dst.x = plane->x;
        tex_dst.y = plane->y;
        tex_dst.w = plane->w;
        tex_dst.h = plane->h;
        tex_dst.d = 1;

        SDL_UploadToGPUTexture(cpass, &tex_src, &tex_dst, false);
    }

    SDL_EndGPUCopyPass(cpass);
    return true;
}

static bool GPU_UpdateTexturePlanes(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_Rect *rect, const Uint8 *const pixels[3], const int pitches[3])
{
    GPU_RenderData *renderdata = (GPU_RenderData *)renderer->internal;
    GPU_TextureData *data = (GPU_TextureData *)texture->internal;
    GPU_UploadPlane planes[3];
    SDL_GPUTransferBuffer *tbuf = NULL;
    Uint64 size;
    bool cycle;

    const int pitch = GPU_GetUploadPitch(texture, rect->w);
    const int num_planes = GPU_GetUploadPlanes(texture, rect, pitch, planes, &size);

    if (data->transfer_buffer && !data->locked) {
        cycle = true;
        tbuf = data->transfer_buffer;
    } else {
        cycle = false;
        if (!GPU_CreateUploadBuffer(renderdata, texture, rect, &tbuf)) {
            return false;
        }
    }

    Uint8 *output = SDL_MapGPUTransferBuffer(renderdata->device, tbuf, cycle);
    if (!output) {
        if (tbuf != data->transfer_buffer) {
            SDL_ReleaseGPUTransferBuffer(renderdata->device, tbuf);
        }
        return false;
    }

    for (int i = 0; i < num_planes; ++i) {
        const GPU_UploadPlane *plane = &planes[i];
        const size_t row_size = (size_t)plane->w * plane->texel_size;
        const Uint8 *src = pixels[i];
        Uint8 *dst = output + plane->offset;

        if ((size_t)pitches[i] == row_size && (size_t)plane->pitch == row_size) {
            SDL_memcpy(dst, src, row_size * plane->h);
        } else {
            for (int row = 0; row < plane->h; ++row) {
                SDL_memcpy(dst, src, row_size);
                dst += plane->pitch;
                src += pitches[i];
            }
        }
    }
    SDL_UnmapGPUTransferBuffer(renderdata->device, tbuf);

    bool result = GPU_UploadPlanes(renderdata, tbuf, planes, num_planes);
    if (tbuf != data->transfer_buffer) {
        SDL_ReleaseGPUTransferBuffer(renderdata->device, tbuf);
    }
    return result;
}

static bool GPU_UpdateTexture(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch)
{
    GPU_UploadPlane planes[3];
    const Uint8 *plane_pixels[3];
    int plane_pitches[3];
    Uint64 size;

    const int num_planes = GPU_GetUploadPlanes(texture, rect, pitch, planes, &size);
    for (int i = 0; i < num_planes; ++i) {
        plane_pixels[i] = (const Uint8 *)pixels + planes[i].offset;
        plane_pitches[i] = planes[i].pitch;
    }
    return GPU_UpdateTexturePlanes(renderer, texture, rect, plane_pixels, plane_pitches);
}

static bool GPU_UpdateTextureYUV(SDL_Renderer *renderer, SDL_Texture *texture,
                                  const SDL_Rect *rect,
                                  const Uint8 *Yplane, int Ypitch,
                                  const Uint8 *Uplane, int Upitch,
                                  const Uint8 *Vplane, int Vpitch)
{
    const Uint8 *plane_pixels[3];
    int plane_pitches[3];

    plane_pixels[0] = Yplane;
    plane_pitches[0] = Ypitch;
    if (texture->format == SDL_PIXELFORMAT_YV12) {
        plane_pixels[1] = Vplane;
        plane_pitches[1] = Vpitch;
        plane_pixels[2] = Uplane;
        plane_pitches[2] = Upitch;
    } else {
        plane_pixels[1] = Uplane;
        plane_pitches[1] = Upitch;
        plane_pixels[2] = Vplane;
        plane_pitches[2] = Vpitch;
    }
    return GPU_UpdateTexturePlanes(renderer, texture, rect, plane_pixels, plane_pitches);
}

static bool GPU_UpdateTextureNV(SDL_Renderer *renderer, SDL_Texture *texture,
                                 const SDL_Rect *rect,
                                 const Uint8 *Yplane, int Ypitch,
                                 const Uint8 *UVplane, int UVpitch)
{
    const Uint8 *plane_pixels[3] = { Yplane, UVplane, NULL };
    const int plane_pitches[3] = { Ypitch, UVpitch, 0 };

    return GPU_UpdateTexturePlanes(renderer, texture, rect, plane_pixels, plane_pitches);
}

static bool GPU_LockTexture(SDL_Renderer *renderer, SDL_Texture *texture,
                            const SDL_Rect *rect, void **pixels, int *pitch)
{
    GPU_RenderData *renderdata = (GPU_RenderData *)renderer->internal;
    GPU_TextureData *data = (GPU_TextureData *)texture->internal;

    // The application writes directly into the transfer buffer, which is sized for the whole texture.
    // Cycling keeps us from overwriting data from a previous lock that hasn't been uploaded yet.
    Uint8 *output = SDL_MapGPUTransferBuffer(renderdata->device, data->transfer_buffer, true);
    if (!output) {
        return false;
    }

    data->locked = true;
    data->locked_rect = *rect;
    data->locked_pitch = GPU_GetUploadPitch(texture, rect->w);
    *pixels = output;
    *pitch = data->locked_pitch;
    return true;
}

static void GPU_UnlockTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    GPU_RenderData *renderdata = (GPU_RenderData *)renderer->internal;
    GPU_TextureData *data = (GPU_TextureData *)texture->internal;
    GPU_UploadPlane planes[3];
    Uint64 size;

    SDL_UnmapGPUTransferBuffer(renderdata->device, data->transfer_buffer);
    data->locked = false;

    const int num_planes = GPU_GetUploadPlanes(texture, &data->locked_rect, data->locked_pitch, planes, &size);
    GPU_UploadPlanes(renderdata, data->transfer_buffer, planes, num_planes);
}

static bool GPU_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    data->state.render_target = texture;

    return true;
}

static bool GPU_QueueNoOp(SDL_Renderer *renderer, SDL_RenderCommand *cmd)
{
    return true; // nothing to do in this backend.
}

static bool GPU_QueueDrawPoints(SDL_Renderer *renderer, SDL_RenderCommand *cmd, const SDL_FPoint *points, int count)
{
    float *verts;
    size_t sz = 2 * sizeof(float) + 4 * sizeof(float);
    SDL_FColor color = cmd->data.draw.color;
    bool convert_color = SDL_RenderingLinearSpace(renderer);

    verts = (float *)SDL_AllocateRenderVertices(renderer, count * sz, 0, &cmd->data.draw.first);
    if (!verts) {
        return false;
    }

    if (convert_color) {
        SDL_ConvertToLinear(renderer, &color);
    }

    cmd->data.draw.count = count;
    for (int i = 0; i < count; i++) {
        *(verts++) = 0.5f + points[i].x;
        *(verts++) = 0.5f + points[i].y;

        *(verts++) = color.r;
        *(verts++) = color.g;
        *(verts++) = color.b;
        *(verts++) = color.a;
    }
    return true;
}

static bool GPU_QueueGeometry(SDL_Renderer *renderer, SDL_RenderCommand *cmd, SDL_Texture *texture,
                              const float *xy, int xy_stride, const SDL_FColor *color, int color_stride, const float *uv, int uv_stride,
                              int num_vertices, const void *indices, int num_indices, int size_indices,
                              float scale_x, float scale_y)
{
    int i;
    int count = indices ? num_indices : num_vertices;
    float *verts;
    size_t sz = 2 * sizeof(float) + 4 * sizeof(float) + 2 * sizeof(float);
    bool convert_color = SDL_RenderingLinearSpace(renderer);

    verts = (float *)SDL_AllocateRenderVertices(renderer, count * sz, 0, &cmd->data.draw.first);
    if (!verts) {
        return false;
    }

    cmd->data.draw.count = count;
    size_indices = indices ? size_indices : 0;

    for (i = 0; i < count; i++) {
        int j;
        float *xy_;
        SDL_FColor col_;
        if (size_indices == 4) {
            j = ((const Uint32 *)indices)[i];
        } else if (size_indices == 2) {
            j = ((const Uint16 *)indices)[i];
        } else if (size_indices == 1) {
            j = ((const Uint8 *)indices)[i];
        } else {
            j = i;
        }

        xy_ = (float *)((char *)xy + j * xy_stride);

        *(verts++) = xy_[0] * scale_x;
        *(verts++) = xy_[1] * scale_y;

        col_ = *(SDL_FColor *)((char *)color + j * color_stride);
        if (convert_color) {
            SDL_ConvertToLinear(renderer, &col_);
        }

        *(verts++) = col_.r;
        *(verts++) = col_.g;
        *(verts++) = col_.b;
        *(verts++) = col_.a;

        if (uv) {
            float *uv_ = (float *)((char *)uv + j * uv_stride);
            *(verts++) = uv_[0];
            *(verts++) = uv_[1];
        } else {
            *(verts++) = 0.0f;
            *(verts++) = 0.0f;
        }
    }
    return true;
}

static void GPU_InvalidateCachedState(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    data->state.scissor_enabled = false;
}

static SDL_GPURenderPass *RestartRenderPass(GPU_RenderData *data)
{
    if (data->state.render_pass) {
        SDL_EndGPURenderPass(data->state.render_pass);
    }

    data->state.render_pass = SDL_BeginGPURenderPass(
        data->state.command_buffer, &data->state.color_attachment, 1, NULL);

    // *** FIXME ***
    // This is busted. We should be able to know which load op to use.
    // LOAD is incorrect behavior most of the time, unless we had to break a render pass.
    // -cosmonaut
    data->state.color_attachment.load_op = SDL_GPU_LOADOP_LOAD;
    data->state.scissor_was_enabled = false;

    return data->state.render_pass;
}

static void PushVertexUniforms(GPU_RenderData *data, SDL_RenderCommand *cmd)
{
    GPU_VertexShaderUniformData uniforms;
    SDL_zero(uniforms);
    uniforms.mvp.m[0][0] = 2.0f / data->state.viewport.w;
    uniforms.mvp.m[1][1] = -2.0f / data->state.viewport.h;
    uniforms.mvp.m[2][2] = 1.0f;
    uniforms.mvp.m[3][0] = -1.0f;
    uniforms.mvp.m[3][1] = 1.0f;
    uniforms.mvp.m[3][3] = 1.0f;

    SDL_PushGPUVertexUniformData(data->state.command_buffer, 0, &uniforms, sizeof(uniforms));
}

static void SetScissor(GPU_RenderData *data, const SDL_Rect *rect)
{
    SDL_Rect output;
    SDL_Rect clip;

    // Metal and Vulkan reject scissor rects that extend outside the render target
    output.x = 0;
    output.y = 0;
    if (data->state.render_target) {
        output.w = data->state.render_target->w;
        output.h = data->state.render_target->h;
    } else {
        output.w = (int)data->backbuffer.width;
        output.h = (int)data->backbuffer.height;
    }
    if (!SDL_GetRectIntersection(&output, rect, &clip)) {
        SDL_zero(clip);
    }
    SDL_SetGPUScissor(data->state.render_pass, &clip);
}

static void SetViewportAndScissor(GPU_RenderData *data)
{
    SDL_SetGPUViewport(data->state.render_pass, &data->state.viewport);

    if (data->state.scissor_enabled) {
        SetScissor(data, &data->state.scissor);
        data->state.scissor_was_enabled = true;
    } else if (data->state.scissor_was_enabled) {
        SDL_Rect r;
        r.x = (int)data->state.viewport.x;
        r.y = (int)data->state.viewport.y;
        r.w = (int)data->state.viewport.w;
        r.h = (int)data->state.viewport.h;
        SetScissor(data, &r);
        data->state.scissor_was_enabled = false;
    }
}

static SDL_GPUSampler *GetSampler(GPU_RenderData *data, SDL_PixelFormat format, SDL_ScaleMode scale_mode, SDL_TextureAddressMode address_u, SDL_TextureAddressMode address_v)
{
    if (format == SDL_PIXELFORMAT_INDEX8) {
        // We'll do linear sampling in the shader if needed
        scale_mode = SDL_SCALEMODE_NEAREST;
    }

    Uint32 key = RENDER_SAMPLER_HASHKEY(scale_mode, address_u, address_v);
    SDL_assert(key < SDL_arraysize(data->samplers));
    if (!data->samplers[key]) {
        SDL_GPUSamplerCreateInfo sci;
        SDL_zero(sci);
        switch (scale_mode) {
        case SDL_SCALEMODE_NEAREST:
            sci.min_filter = SDL_GPU_FILTER_NEAREST;
            sci.mag_filter = SDL_GPU_FILTER_NEAREST;
            sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            break;
        case SDL_SCALEMODE_PIXELART:    // Uses linear sampling
        case SDL_SCALEMODE_LINEAR:
            sci.min_filter = SDL_GPU_FILTER_LINEAR;
            sci.mag_filter = SDL_GPU_FILTER_LINEAR;
            sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
            break;
        default:
            SDL_SetError("Unknown scale mode: %d", scale_mode);
            return NULL;
        }
        switch (address_u) {
        case SDL_TEXTURE_ADDRESS_CLAMP:
            sci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            break;
        case SDL_TEXTURE_ADDRESS_WRAP:
            sci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            break;
        default:
            SDL_SetError("Unknown texture address mode: %d", address_u);
            return NULL;
        }
        switch (address_v) {
        case SDL_TEXTURE_ADDRESS_CLAMP:
            sci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            break;
        case SDL_TEXTURE_ADDRESS_WRAP:
            sci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            break;
        default:
            SDL_SetError("Unknown texture address mode: %d", address_v);
            return NULL;
        }
        sci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

        data->samplers[key] = SDL_CreateGPUSampler(data->device, &sci);
    }
    return data->samplers[key];
}

// Returns the input type for sRGB textures, based on whether the sampler converts them to linear
static float GetSRGBInputType(SDL_Renderer *renderer, SDL_GPUTextureFormat format)
{
    const bool srgb_view = (format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB ||
                            format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB);

    if (SDL_RenderingLinearSpace(renderer)) {
        if (!srgb_view) {
            // The shader needs to convert from sRGB to linear
            return INPUTTYPE_SRGB;
        }
    } else {
        if (srgb_view) {
            // The sampler converts to linear, so the shader needs to convert back to sRGB
            return INPUTTYPE_SCRGB;
        }
    }
    // The texture is already in the colorspace we're rendering in
    return INPUTTYPE_UNSPECIFIED;
}

static void CalculateAdvancedShaderConstants(SDL_Renderer *renderer, const SDL_RenderCommand *cmd, const SDL_Texture *texture, GPU_AdvancedFragmentShaderUniformData *constants)
{
    float output_headroom;

    SDL_zerop(constants);

    switch (renderer->current_colorspace) {
    case SDL_COLORSPACE_SRGB_LINEAR:
        constants->output_type = OUTPUTTYPE_SCRGB;
        break;
    case SDL_COLORSPACE_HDR10:
        constants->output_type = OUTPUTTYPE_HDR10;
        break;
    default:
        constants->output_type = OUTPUTTYPE_SRGB;
        break;
    }
    constants->color_scale = cmd->data.draw.color_scale;

    switch (texture->format) {
    case SDL_PIXELFORMAT_INDEX8:
        switch (cmd->data.draw.texture_scale_mode) {
        case SDL_SCALEMODE_NEAREST:
            constants->texture_type = TEXTURETYPE_PALETTE_NEAREST;
            break;
        case SDL_SCALEMODE_LINEAR:
            constants->texture_type = TEXTURETYPE_PALETTE_LINEAR;
            break;
        case SDL_SCALEMODE_PIXELART:
            constants->texture_type = TEXTURETYPE_PALETTE_PIXELART;
            break;
        default:
            SDL_assert(!"Unknown scale mode");
            break;
        }
        {
            // The palette is stored in an RGBA32 texture
            const SDL_GPUTextureFormat palette_format = SDL_GetGPUTextureFormatFromPixelFormat(SDL_PIXELFORMAT_RGBA32);
            constants->input_type = GetSRGBInputType(renderer, palette_format);
        }
        break;
    case SDL_PIXELFORMAT_YV12:
    case SDL_PIXELFORMAT_IYUV:
    case SDL_PIXELFORMAT_I444:
    case SDL_PIXELFORMAT_I0FL:
    case SDL_PIXELFORMAT_I4FL:
        constants->texture_type = TEXTURETYPE_YUV;
        break;
    case SDL_PIXELFORMAT_NV12:
    case SDL_PIXELFORMAT_P010:
        constants->texture_type = TEXTURETYPE_NV12;
        break;
    case SDL_PIXELFORMAT_NV21:
        constants->texture_type = TEXTURETYPE_NV21;
        break;
    default:
        switch (texture->format) {
        case SDL_PIXELFORMAT_BGRX32:
        case SDL_PIXELFORMAT_RGBX32:
            if (cmd->data.draw.texture_scale_mode == SDL_SCALEMODE_PIXELART) {
                constants->texture_type = TEXTURETYPE_RGB_PIXELART;
            } else {
                constants->texture_type = TEXTURETYPE_RGB;
            }
            break;
        default:
            if (cmd->data.draw.texture_scale_mode == SDL_SCALEMODE_PIXELART) {
                constants->texture_type = TEXTURETYPE_RGBA_PIXELART;
            } else {
                constants->texture_type = TEXTURETYPE_RGBA;
            }
            break;
        }
        switch (SDL_COLORSPACETRANSFER(texture->colorspace)) {
        case SDL_TRANSFER_CHARACTERISTICS_LINEAR:
            constants->input_type = INPUTTYPE_SCRGB;
            break;
        case SDL_TRANSFER_CHARACTERISTICS_PQ:
            constants->input_type = INPUTTYPE_HDR10;
            break;
        default:
            constants->input_type = GetSRGBInputType(renderer, ((GPU_TextureData *)texture->internal)->format);
            break;
        }
        break;
    }

    if (constants->texture_type == TEXTURETYPE_YUV ||
        constants->texture_type == TEXTURETYPE_NV12 ||
        constants->texture_type == TEXTURETYPE_NV21) {
        if (SDL_COLORSPACETRANSFER(texture->colorspace) == SDL_TRANSFER_CHARACTERISTICS_PQ) {
            constants->input_type = INPUTTYPE_HDR10;
        } else {
            constants->input_type = INPUTTYPE_SRGB;
        }
    }

    if (constants->texture_type == TEXTURETYPE_PALETTE_LINEAR ||
        constants->texture_type == TEXTURETYPE_PALETTE_PIXELART ||
        constants->texture_type == TEXTURETYPE_RGB_PIXELART ||
        constants->texture_type == TEXTURETYPE_RGBA_PIXELART) {
        constants->texture_width = texture->w;
        constants->texture_height = texture->h;
        constants->texel_width = 1.0f / constants->texture_width;
        constants->texel_height = 1.0f / constants->texture_height;
    }

    constants->sdr_white_point = texture->SDR_white_point;

    if (renderer->target) {
        output_headroom = renderer->target->HDR_headroom;
    } else {
        output_headroom = renderer->HDR_headroom;
    }

    if (texture->HDR_headroom > output_headroom && output_headroom > 0.0f) {
        constants->tonemap_method = TONEMAP_CHROME;
        constants->tonemap_factor1 = (output_headroom / (texture->HDR_headroom * texture->HDR_headroom));
        constants->tonemap_factor2 = (1.0f / output_headroom);
    }

    GPU_TextureData *data = (GPU_TextureData *)texture->internal;
    if (data->yuv || data->nv12) {
        SDL_memcpy(constants->YCbCr_matrix, data->YCbCr_matrix, sizeof(constants->YCbCr_matrix));
    }
}

static void Draw(
    SDL_Renderer *renderer, GPU_RenderData *data, SDL_RenderCommand *cmd,
    Uint32 num_verts,
    Uint32 offset,
    SDL_GPUPrimitiveType prim)
{
    if (!data->state.render_pass || data->state.color_attachment.load_op == SDL_GPU_LOADOP_CLEAR) {
        RestartRenderPass(data);
    }

    SDL_GPURenderPass *pass = data->state.render_pass;
    SDL_GPURenderState *custom_state = cmd->data.draw.gpu_render_state;
    SDL_GPUShader *custom_frag_shader = custom_state ? custom_state->fragment_shader : NULL;
    GPU_VertexShaderID v_shader;
    GPU_FragmentShaderID f_shader;
    GPU_SimpleFragmentShaderUniformData simple_constants = { cmd->data.draw.color_scale };
    GPU_AdvancedFragmentShaderUniformData advanced_constants;
    const bool HDR10_output = (renderer->current_colorspace == SDL_COLORSPACE_HDR10);

    if (prim == SDL_GPU_PRIMITIVETYPE_TRIANGLELIST) {
        SDL_Texture *texture = cmd->data.draw.texture;
        if (texture) {
            v_shader = VERT_SHADER_TRI_TEXTURE;

            CalculateAdvancedShaderConstants(renderer, cmd, texture, &advanced_constants);
            if ((advanced_constants.texture_type == TEXTURETYPE_RGB ||
                 advanced_constants.texture_type == TEXTURETYPE_RGBA) &&
                advanced_constants.input_type == INPUTTYPE_UNSPECIFIED &&
                advanced_constants.tonemap_method == TONEMAP_NONE &&
                !HDR10_output) {
                if (texture->format == SDL_PIXELFORMAT_RGBA32 ||
                    texture->format == SDL_PIXELFORMAT_BGRA32) {
                    f_shader = FRAG_SHADER_TEXTURE_RGBA;
                } else {
                    f_shader = FRAG_SHADER_TEXTURE_RGB;
                }
            } else {
                f_shader = FRAG_SHADER_TEXTURE_ADVANCED;
            }
        } else {
            v_shader = VERT_SHADER_TRI_COLOR;
            if (HDR10_output) {
                f_shader = FRAG_SHADER_COLOR_PQ;
            } else {
                f_shader = FRAG_SHADER_COLOR;
            }
        }
    } else {
        v_shader = VERT_SHADER_LINEPOINT;
        if (HDR10_output) {
            f_shader = FRAG_SHADER_COLOR_PQ;
        } else {
            f_shader = FRAG_SHADER_COLOR;
        }
    }

    if (custom_frag_shader) {
        f_shader = FRAG_SHADER_TEXTURE_CUSTOM;
        data->shaders.frag_shaders[FRAG_SHADER_TEXTURE_CUSTOM] = custom_frag_shader;
    }

    GPU_PipelineParameters pipe_params;
    SDL_zero(pipe_params);
    pipe_params.blend_mode = cmd->data.draw.blend;
    pipe_params.vert_shader = v_shader;
    pipe_params.frag_shader = f_shader;
    pipe_params.primitive_type = prim;
    pipe_params.custom_frag_shader = custom_frag_shader;

    if (data->state.render_target) {
        pipe_params.attachment_format = ((GPU_TextureData *)data->state.render_target->internal)->format;
    } else {
        pipe_params.attachment_format = data->backbuffer.format;
    }

    SDL_GPUGraphicsPipeline *pipe = GPU_GetPipeline(&data->pipeline_cache, &data->shaders, data->device, &pipe_params);
    if (!pipe) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(pass, pipe);

    Uint32 sampler_slot = 0;
    if (cmd->data.draw.texture) {
        SDL_Texture *texture = cmd->data.draw.texture;
        GPU_TextureData *tdata = (GPU_TextureData *)texture->internal;
        SDL_GPUTextureSamplerBinding sampler_bind;
        SDL_zero(sampler_bind);
        sampler_bind.sampler = GetSampler(data, texture->format, cmd->data.draw.texture_scale_mode, cmd->data.draw.texture_address_mode_u, cmd->data.draw.texture_address_mode_v);
        sampler_bind.texture = tdata->texture;
        SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);

        if (f_shader == FRAG_SHADER_TEXTURE_ADVANCED) {
            if (texture->palette) {
                GPU_PaletteData *palette = (GPU_PaletteData *)texture->palette->internal;

                sampler_bind.sampler = GetSampler(data, SDL_PIXELFORMAT_UNKNOWN, SDL_SCALEMODE_NEAREST, SDL_TEXTURE_ADDRESS_CLAMP, SDL_TEXTURE_ADDRESS_CLAMP);
                sampler_bind.texture = palette->texture;
                SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);
            } else if (tdata->yuv) {
                sampler_bind.texture = tdata->textureU;
                SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);
                sampler_bind.texture = tdata->textureV;
                SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);
            } else if (tdata->nv12) {
                sampler_bind.texture = tdata->textureNV;
                SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);
            }

            // We need to fill 3 sampler slots for the advanced shader
            while (sampler_slot < 3) {
                SDL_BindGPUFragmentSamplers(pass, sampler_slot++, &sampler_bind, 1);
            }
        }
    }
    if (custom_state) {
        if (custom_state->num_sampler_bindings > 0) {
            SDL_BindGPUFragmentSamplers(pass, sampler_slot, custom_state->sampler_bindings, custom_state->num_sampler_bindings);
        }
        if (custom_state->num_storage_textures > 0) {
            SDL_BindGPUFragmentStorageTextures(pass, 0, custom_state->storage_textures, custom_state->num_storage_textures);
        }
        if (custom_state->num_storage_buffers > 0) {
            SDL_BindGPUFragmentStorageBuffers(pass, 0, custom_state->storage_buffers, custom_state->num_storage_buffers);
        }
        if (custom_state->num_uniform_buffers > 0) {
            for (int i = 0; i < custom_state->num_uniform_buffers; i++) {
                SDL_GPURenderStateUniformBuffer *ub = &custom_state->uniform_buffers[i];
                SDL_PushGPUFragmentUniformData(data->state.command_buffer, ub->slot_index, ub->data, ub->length);
            }
        }
    } else {
        if (f_shader == FRAG_SHADER_TEXTURE_ADVANCED) {
            SDL_PushGPUFragmentUniformData(data->state.command_buffer, 0, &advanced_constants, sizeof(advanced_constants));
        } else {
            SDL_PushGPUFragmentUniformData(data->state.command_buffer, 0, &simple_constants, sizeof(simple_constants));
        }
    }

    SDL_GPUBufferBinding buffer_bind;
    SDL_zero(buffer_bind);
    buffer_bind.buffer = data->vertices.buffer;
    buffer_bind.offset = offset;
    SDL_BindGPUVertexBuffers(pass, 0, &buffer_bind, 1);
    PushVertexUniforms(data, cmd);

    SetViewportAndScissor(data);

    SDL_DrawGPUPrimitives(pass, num_verts, 1, 0, 0);
}

static void ReleaseVertexBuffer(GPU_RenderData *data)
{
    if (data->vertices.buffer) {
        SDL_ReleaseGPUBuffer(data->device, data->vertices.buffer);
    }

    if (data->vertices.transfer_buf) {
        SDL_ReleaseGPUTransferBuffer(data->device, data->vertices.transfer_buf);
    }

    data->vertices.buffer_size = 0;
}

static bool InitVertexBuffer(GPU_RenderData *data, Uint32 size)
{
    SDL_GPUBufferCreateInfo bci;
    SDL_zero(bci);
    bci.size = size;
    bci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;

    data->vertices.buffer = SDL_CreateGPUBuffer(data->device, &bci);

    if (!data->vertices.buffer) {
        return false;
    }

    SDL_GPUTransferBufferCreateInfo tbci;
    SDL_zero(tbci);
    tbci.size = size;
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;

    data->vertices.transfer_buf = SDL_CreateGPUTransferBuffer(data->device, &tbci);

    if (!data->vertices.transfer_buf) {
        return false;
    }

    data->vertices.buffer_size = size;

    return true;
}

static bool UploadVertices(GPU_RenderData *data, void *vertices, size_t vertsize)
{
    if (vertsize == 0) {
        return true;
    }

    if (vertsize > data->vertices.buffer_size) {
        ReleaseVertexBuffer(data);
        if (!InitVertexBuffer(data, (Uint32)vertsize)) {
            return false;
        }
    }

    void *staging_buf = SDL_MapGPUTransferBuffer(data->device, data->vertices.transfer_buf, true);
    SDL_memcpy(staging_buf, vertices, vertsize);
    SDL_UnmapGPUTransferBuffer(data->device, data->vertices.transfer_buf);

    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(data->state.command_buffer);

    if (!pass) {
        return false;
    }

    SDL_GPUTransferBufferLocation src;
    SDL_zero(src);
    src.transfer_buffer = data->vertices.transfer_buf;

    SDL_GPUBufferRegion dst;
    SDL_zero(dst);
    dst.buffer = data->vertices.buffer;
    dst.size = (Uint32)vertsize;

    SDL_UploadToGPUBuffer(pass, &src, &dst, true);
    SDL_EndGPUCopyPass(pass);

    return true;
}

// *** FIXME ***
// We might be able to run these data uploads on a separate command buffer
// which would allow us to avoid breaking render passes.
// Honestly I'm a little skeptical of this entire approach,
// we already have a command buffer structure
// so it feels weird to be deferring the operations manually.
// We could also fairly easily run the geometry transformations
// on compute shaders instead of the CPU, which would be a HUGE performance win.
// -cosmonaut
static bool GPU_RunCommandQueue(SDL_Renderer *renderer, SDL_RenderCommand *cmd, void *vertices, size_t vertsize)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    if (data->pixel_size_changed) {
        GPU_UpdateForWindowSizeChange(renderer);
        data->pixel_size_changed = false;
    }

    if (!UploadVertices(data, vertices, vertsize)) {
        return false;
    }

    data->state.color_attachment.load_op = SDL_GPU_LOADOP_LOAD;

    if (renderer->target) {
        GPU_TextureData *tdata = renderer->target->internal;
        data->state.color_attachment.texture = tdata->texture;
    } else {
        data->state.color_attachment.texture = data->backbuffer.texture;
    }

    if (!data->state.color_attachment.texture) {
        return SDL_SetError("Render target texture is NULL");
    }

    while (cmd) {
        switch (cmd->command) {
        case SDL_RENDERCMD_SETDRAWCOLOR:
        {
            break; // this isn't currently used in this render backend.
        }

        case SDL_RENDERCMD_SETVIEWPORT:
        {
            SDL_Rect *viewport = &cmd->data.viewport.rect;
            data->state.viewport.x = viewport->x;
            data->state.viewport.y = viewport->y;
            data->state.viewport.w = viewport->w;
            data->state.viewport.h = viewport->h;
            break;
        }

        case SDL_RENDERCMD_SETCLIPRECT:
        {
            const SDL_Rect *rect = &cmd->data.cliprect.rect;
            data->state.scissor.x = (int)data->state.viewport.x + rect->x;
            data->state.scissor.y = (int)data->state.viewport.y + rect->y;
            data->state.scissor.w = rect->w;
            data->state.scissor.h = rect->h;
            data->state.scissor_enabled = cmd->data.cliprect.enabled;
            break;
        }

        case SDL_RENDERCMD_CLEAR:
        {
            bool convert_color = SDL_RenderingLinearSpace(renderer);
            SDL_FColor color = cmd->data.color.color;
            if (convert_color) {
                SDL_ConvertToLinear(renderer, &color);
            }
            color.r *= cmd->data.color.color_scale;
            color.g *= cmd->data.color.color_scale;
            color.b *= cmd->data.color.color_scale;

            if (renderer->current_colorspace == SDL_COLORSPACE_HDR10) {
                color.r = SDL_PQfromNits(color.r * SCRGB_NITS);
                color.g = SDL_PQfromNits(color.g * SCRGB_NITS);
                color.b = SDL_PQfromNits(color.b * SCRGB_NITS);
            }

            data->state.color_attachment.clear_color = color;
            data->state.color_attachment.load_op = SDL_GPU_LOADOP_CLEAR;
            break;
        }

        case SDL_RENDERCMD_FILL_RECTS: // unused
            break;

        case SDL_RENDERCMD_COPY: // unused
            break;

        case SDL_RENDERCMD_COPY_EX: // unused
            break;

        case SDL_RENDERCMD_DRAW_LINES:
        {
            Uint32 count = (Uint32)cmd->data.draw.count;
            Uint32 offset = (Uint32)cmd->data.draw.first;

            if (count > 2) {
                // joined lines cannot be grouped
                Draw(renderer, data, cmd, count, offset, SDL_GPU_PRIMITIVETYPE_LINESTRIP);
            } else {
                // let's group non joined lines
                SDL_RenderCommand *finalcmd = cmd;
                SDL_RenderCommand *nextcmd;
                float thiscolorscale = cmd->data.draw.color_scale;
                SDL_BlendMode thisblend = cmd->data.draw.blend;
                SDL_GPURenderState *thisrenderstate = cmd->data.draw.gpu_render_state;

                for (nextcmd = cmd->next; nextcmd; nextcmd = nextcmd->next) {
                    const SDL_RenderCommandType nextcmdtype = nextcmd->command;
                    if (nextcmdtype != SDL_RENDERCMD_DRAW_LINES) {
                        if (nextcmdtype == SDL_RENDERCMD_SETDRAWCOLOR) {
                            // The vertex data has the draw color built in, ignore this
                            continue;
                        }
                        break; // can't go any further on this draw call, different render command up next.
                    } else if (nextcmd->data.draw.count != 2) {
                        break; // can't go any further on this draw call, those are joined lines
                    } else if (nextcmd->data.draw.blend != thisblend ||
                               nextcmd->data.draw.color_scale != thiscolorscale ||
                               nextcmd->data.draw.gpu_render_state != thisrenderstate) {
                        break; // can't go any further on this draw call, different blendmode copy up next.
                    } else {
                        finalcmd = nextcmd; // we can combine copy operations here. Mark this one as the furthest okay command.
                        count += (Uint32)nextcmd->data.draw.count;
                    }
                }

                Draw(renderer, data, cmd, count, offset, SDL_GPU_PRIMITIVETYPE_LINELIST);
                cmd = finalcmd; // skip any copy commands we just combined in here.
            }
            break;
        }

        case SDL_RENDERCMD_DRAW_POINTS:
        case SDL_RENDERCMD_GEOMETRY:
        {
            /* as long as we have the same copy command in a row, with the
               same texture, we can combine them all into a single draw call. */
            float thiscolorscale = cmd->data.draw.color_scale;
            SDL_Texture *thistexture = cmd->data.draw.texture;
            SDL_BlendMode thisblend = cmd->data.draw.blend;
            SDL_ScaleMode thisscalemode = cmd->data.draw.texture_scale_mode;
            SDL_TextureAddressMode thisaddressmode_u = cmd->data.draw.texture_address_mode_u;
            SDL_TextureAddressMode thisaddressmode_v = cmd->data.draw.texture_address_mode_v;
            SDL_GPURenderState *thisrenderstate = cmd->data.draw.gpu_render_state;
            const SDL_RenderCommandType thiscmdtype = cmd->command;
            SDL_RenderCommand *finalcmd = cmd;
            SDL_RenderCommand *nextcmd;
            Uint32 count = (Uint32)cmd->data.draw.count;
            Uint32 offset = (Uint32)cmd->data.draw.first;

            for (nextcmd = cmd->next; nextcmd; nextcmd = nextcmd->next) {
                const SDL_RenderCommandType nextcmdtype = nextcmd->command;
                if (nextcmdtype != thiscmdtype) {
                    if (nextcmdtype == SDL_RENDERCMD_SETDRAWCOLOR) {
                        // The vertex data has the draw color built in, ignore this
                        continue;
                    }
                    break; // can't go any further on this draw call, different render command up next.
                } else if (nextcmd->data.draw.texture != thistexture ||
                           nextcmd->data.draw.texture_scale_mode != thisscalemode ||
                           nextcmd->data.draw.texture_address_mode_u != thisaddressmode_u ||
                           nextcmd->data.draw.texture_address_mode_v != thisaddressmode_v ||
                           nextcmd->data.draw.blend != thisblend ||
                           nextcmd->data.draw.color_scale != thiscolorscale ||
                           nextcmd->data.draw.gpu_render_state != thisrenderstate) {
                    break; // can't go any further on this draw call, different texture/blendmode copy up next.
                } else {
                    finalcmd = nextcmd; // we can combine copy operations here. Mark this one as the furthest okay command.
                    count += (Uint32)nextcmd->data.draw.count;
                }
            }

            SDL_GPUPrimitiveType prim;
            if (thiscmdtype == SDL_RENDERCMD_GEOMETRY) {
                prim = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            } else {
                prim = SDL_GPU_PRIMITIVETYPE_POINTLIST;
            }
            Draw(renderer, data, cmd, count, offset, prim);

            cmd = finalcmd; // skip any copy commands we just combined in here.
            break;
        }

        case SDL_RENDERCMD_NO_OP:
            break;
        }

        cmd = cmd->next;
    }

    if (data->state.color_attachment.load_op == SDL_GPU_LOADOP_CLEAR) {
        RestartRenderPass(data);
    }

    if (data->state.render_pass) {
        SDL_EndGPURenderPass(data->state.render_pass);
        data->state.render_pass = NULL;
    }

    return true;
}

static SDL_Surface *GPU_RenderReadPixels(SDL_Renderer *renderer, const SDL_Rect *rect)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    SDL_GPUTexture *gpu_tex;
    SDL_PixelFormat pixfmt;

    if (data->state.render_target) {
        SDL_Texture *texture = data->state.render_target;
        GPU_TextureData *texdata = texture->internal;
        gpu_tex = texdata->texture;
        pixfmt = texture->format;
    } else {
        gpu_tex = data->backbuffer.texture;
        pixfmt = SDL_GetPixelFormatFromGPUTextureFormat(data->backbuffer.format);

        if (pixfmt == SDL_PIXELFORMAT_UNKNOWN) {
            SDL_SetError("Unsupported backbuffer format");
            return NULL;
        }
    }

    Uint32 bpp = SDL_BYTESPERPIXEL(pixfmt);
    size_t row_size, image_size;

    if (!SDL_size_mul_check_overflow(rect->w, bpp, &row_size) ||
        !SDL_size_mul_check_overflow(rect->h, row_size, &image_size)) {
        SDL_SetError("read size overflow");
        return NULL;
    }

    SDL_Surface *surface = SDL_CreateSurfaceUninitialized(rect->w, rect->h, pixfmt);
    if (!surface) {
        return NULL;
    }

    SDL_GPUTransferBufferCreateInfo tbci;
    SDL_zero(tbci);
    tbci.size = (Uint32)image_size;
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;

    SDL_GPUTransferBuffer *tbuf = SDL_CreateGPUTransferBuffer(data->device, &tbci);
    if (!tbuf) {
        SDL_DestroySurface(surface);
        return NULL;
    }

    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(data->state.command_buffer);

    SDL_GPUTextureRegion src;
    SDL_zero(src);
    src.texture = gpu_tex;
    src.x = rect->x;
    src.y = rect->y;
    src.w = rect->w;
    src.h = rect->h;
    src.d = 1;

    SDL_GPUTextureTransferInfo dst;
    SDL_zero(dst);
    dst.transfer_buffer = tbuf;
    dst.rows_per_layer = rect->h;
    dst.pixels_per_row = rect->w;

    SDL_DownloadFromGPUTexture(pass, &src, &dst);
    SDL_EndGPUCopyPass(pass);

    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(data->state.command_buffer);
    data->state.command_buffer = SDL_AcquireGPUCommandBuffer(data->device);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(data->device, tbuf);
        SDL_DestroySurface(surface);
        return NULL;
    }
    SDL_WaitForGPUFences(data->device, true, &fence, 1);
    SDL_ReleaseGPUFence(data->device, fence);

    void *mapped_tbuf = SDL_MapGPUTransferBuffer(data->device, tbuf, false);
    if (!mapped_tbuf) {
        SDL_ReleaseGPUTransferBuffer(data->device, tbuf);
        SDL_DestroySurface(surface);
        return NULL;
    }

    if ((size_t)surface->pitch == row_size) {
        SDL_memcpy(surface->pixels, mapped_tbuf, image_size);
    } else {
        Uint8 *input = mapped_tbuf;
        Uint8 *output = surface->pixels;

        for (int row = 0; row < rect->h; ++row) {
            SDL_memcpy(output, input, row_size);
            output += surface->pitch;
            input += row_size;
        }
    }

    SDL_UnmapGPUTransferBuffer(data->device, tbuf);
    SDL_ReleaseGPUTransferBuffer(data->device, tbuf);

    return surface;
}

static bool GPU_RenderPresent(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    if (renderer->window) {
        SDL_GPUTexture *swapchain;
        Uint32 swapchain_texture_width, swapchain_texture_height;
        bool result = SDL_WaitAndAcquireGPUSwapchainTexture(data->state.command_buffer, renderer->window, &swapchain, &swapchain_texture_width, &swapchain_texture_height);

        if (!result) {
            SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Failed to acquire swapchain texture: %s", SDL_GetError());
        }

        if (swapchain != NULL) {
            if (data->backbuffer.texture) {
                SDL_GPUBlitInfo blit_info;
                SDL_zero(blit_info);

                blit_info.source.texture = data->backbuffer.texture;
                blit_info.source.w = data->backbuffer.width;
                blit_info.source.h = data->backbuffer.height;
                blit_info.destination.texture = swapchain;
                blit_info.destination.w = swapchain_texture_width;
                blit_info.destination.h = swapchain_texture_height;
                blit_info.load_op = SDL_GPU_LOADOP_DONT_CARE;
                blit_info.filter = SDL_GPU_FILTER_LINEAR;

                SDL_BlitGPUTexture(data->state.command_buffer, &blit_info);
            }

            SDL_SubmitGPUCommandBuffer(data->state.command_buffer);

            if (swapchain_texture_width != data->backbuffer.width ||
                swapchain_texture_height != data->backbuffer.height) {
                if (CreateBackbuffer(renderer, swapchain_texture_width, swapchain_texture_height)) {
                    // Notify the application that it needs to redraw this frame
                    SDL_SendWindowEvent(renderer->window, SDL_EVENT_WINDOW_EXPOSED, 0, 0);
                }
            }
        } else {
            SDL_SubmitGPUCommandBuffer(data->state.command_buffer);
        }
    } else {
        SDL_SubmitGPUCommandBuffer(data->state.command_buffer);
    }

    data->state.command_buffer = SDL_AcquireGPUCommandBuffer(data->device);

    return true;
}

static void GPU_DestroyTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    GPU_RenderData *renderdata = (GPU_RenderData *)renderer->internal;
    GPU_TextureData *data = (GPU_TextureData *)texture->internal;

    if (renderdata->state.render_target == texture) {
        renderdata->state.render_target = NULL;
    }

    if (!data) {
        return;
    }

    if (!data->external_texture) {
        SDL_ReleaseGPUTexture(renderdata->device, data->texture);
    }
    if (!data->external_texture_u) {
        SDL_ReleaseGPUTexture(renderdata->device, data->textureU);
    }
    if (!data->external_texture_v) {
        SDL_ReleaseGPUTexture(renderdata->device, data->textureV);
    }
    if (!data->external_texture_nv) {
        SDL_ReleaseGPUTexture(renderdata->device, data->textureNV);
    }
    if (data->transfer_buffer) {
        SDL_ReleaseGPUTransferBuffer(renderdata->device, data->transfer_buffer);
    }
    SDL_free(data);
    texture->internal = NULL;
}

#ifdef SDL_PLATFORM_GDK

static void GPU_GDKSuspendRenderer(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    SDL_GDKSuspendGPU(data->device);
}

static void GPU_GDKResumeRenderer(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    SDL_GDKResumeGPU(data->device);
}

#endif

static void GPU_DestroyRenderer(SDL_Renderer *renderer)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;

    if (!data) {
        return;
    }

    if (data->state.command_buffer) {
        SDL_CancelGPUCommandBuffer(data->state.command_buffer);
        data->state.command_buffer = NULL;
    }

    for (Uint32 i = 0; i < SDL_arraysize(data->samplers); ++i) {
        if (data->samplers[i]) {
            SDL_ReleaseGPUSampler(data->device, data->samplers[i]);
        }
    }

    if (data->backbuffer.texture) {
        SDL_ReleaseGPUTexture(data->device, data->backbuffer.texture);
    }

    if (renderer->window && data->device) {
        SDL_ReleaseWindowFromGPUDevice(data->device, renderer->window);
    }

    ReleaseVertexBuffer(data);
    GPU_DestroyPipelineCache(&data->pipeline_cache);

    if (data->device) {
        GPU_ReleaseShaders(&data->shaders, data->device);
        if (!data->external_device) {
            SDL_DestroyGPUDevice(data->device);
        }
    }

    SDL_free(data);
}

static bool ChoosePresentMode(SDL_GPUDevice *device, SDL_Window *window, const int vsync, SDL_GPUPresentMode *out_mode)
{
    SDL_GPUPresentMode mode;

    switch (vsync) {
    case 0:
        mode = SDL_GPU_PRESENTMODE_IMMEDIATE;

        if (!SDL_WindowSupportsGPUPresentMode(device, window, mode)) {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;

            if (!SDL_WindowSupportsGPUPresentMode(device, window, mode)) {
                mode = SDL_GPU_PRESENTMODE_VSYNC;
            }
        }

        // FIXME should we return an error if both mailbox and immediate fail?
        break;

    case 1:
        mode = SDL_GPU_PRESENTMODE_VSYNC;
        break;

    default:
        return SDL_Unsupported();
    }

    *out_mode = mode;
    return true;
}

static bool GPU_SetVSync(SDL_Renderer *renderer, const int vsync)
{
    GPU_RenderData *data = (GPU_RenderData *)renderer->internal;
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;

    if (!renderer->window) {
        if (!vsync) {
            return true;
        } else {
            return SDL_Unsupported();
        }
    }

    if (!ChoosePresentMode(data->device, renderer->window, vsync, &mode)) {
        return false;
    }

    if (mode != data->swapchain.present_mode) {
        // XXX returns bool instead of SDL-style error code
        if (SDL_SetGPUSwapchainParameters(data->device, renderer->window, data->swapchain.composition, mode)) {
            data->swapchain.present_mode = mode;
            return true;
        } else {
            return false;
        }
    }

    return true;
}

static bool GPU_CreateRenderer(SDL_Renderer *renderer, SDL_Window *window, SDL_PropertiesID create_props)
{
    GPU_RenderData *data = NULL;

    // Clear any OpenGL properties on the window to avoid potential driver conflicts.
    SDL_WindowFlags flags = window ? SDL_GetWindowFlags(window) : 0;
    if (flags & SDL_WINDOW_OPENGL) {
        flags &= ~SDL_WINDOW_OPENGL;
        SDL_ReconfigureWindow(window, flags);
    }

    SDL_SetupRendererColorspace(renderer, create_props);

    if (renderer->output_colorspace != SDL_COLORSPACE_SRGB &&
        renderer->output_colorspace != SDL_COLORSPACE_SRGB_LINEAR &&
        renderer->output_colorspace != SDL_COLORSPACE_HDR10) {
        return SDL_SetError("Unsupported output colorspace");
    }

    data = (GPU_RenderData *)SDL_calloc(1, sizeof(*data));
    if (!data) {
        return false;
    }

    renderer->WindowEvent = GPU_WindowEvent;
    renderer->SupportsBlendMode = GPU_SupportsBlendMode;
    renderer->CreatePalette = GPU_CreatePalette;
    renderer->UpdatePalette = GPU_UpdatePalette;
    renderer->DestroyPalette = GPU_DestroyPalette;
    renderer->CreateTexture = GPU_CreateTexture;
    renderer->UpdateTexture = GPU_UpdateTexture;
    renderer->UpdateTextureYUV = GPU_UpdateTextureYUV;
    renderer->UpdateTextureNV = GPU_UpdateTextureNV;
    renderer->LockTexture = GPU_LockTexture;
    renderer->UnlockTexture = GPU_UnlockTexture;
    renderer->SetRenderTarget = GPU_SetRenderTarget;
    renderer->QueueSetViewport = GPU_QueueNoOp;
    renderer->QueueSetDrawColor = GPU_QueueNoOp;
    renderer->QueueDrawPoints = GPU_QueueDrawPoints;
    renderer->QueueDrawLines = GPU_QueueDrawPoints; // lines and points queue vertices the same way.
    renderer->QueueGeometry = GPU_QueueGeometry;
    renderer->InvalidateCachedState = GPU_InvalidateCachedState;
    renderer->RunCommandQueue = GPU_RunCommandQueue;
    renderer->RenderReadPixels = GPU_RenderReadPixels;
    renderer->RenderPresent = GPU_RenderPresent;
    renderer->DestroyTexture = GPU_DestroyTexture;
    renderer->DestroyRenderer = GPU_DestroyRenderer;
    renderer->SetVSync = GPU_SetVSync;
#ifdef SDL_PLATFORM_GDK
    renderer->GDKSuspendRenderer = GPU_GDKSuspendRenderer;
    renderer->GDKResumeRenderer = GPU_GDKResumeRenderer;
#endif
    renderer->internal = data;
    renderer->window = window;
    renderer->name = GPU_RenderDriver.name;

    data->device = SDL_GetPointerProperty(create_props, SDL_PROP_RENDERER_CREATE_GPU_DEVICE_POINTER, NULL);
    if (data->device) {
        data->external_device = true;
    } else {
        bool debug = SDL_GetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
        bool lowpower = SDL_GetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, false);

        // Prefer environment variables/hints if they exist, otherwise defer to properties
        debug = SDL_GetHintBoolean(SDL_HINT_RENDER_GPU_DEBUG, debug);
        lowpower = SDL_GetHintBoolean(SDL_HINT_RENDER_GPU_LOW_POWER, lowpower);

        SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
        SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, lowpower);

        // Vulkan windows get the Vulkan GPU backend by default
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING) &&
            (SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN)) {
            SDL_SetStringProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
        }

        // Set hints for the greatest hardware compatibility
        // This property allows using the renderer on Intel Haswell and Broadwell GPUs.
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN, true);
        }
        // These properties allow using the renderer on more Android devices.
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        }
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
        }
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        }
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
        }
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_VERTEX_STAGE_STORAGE_WRITE_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_VERTEX_STAGE_STORAGE_WRITE_BOOLEAN, false);
        }
        // These properties allow using the renderer on more macOS devices.
        if (!SDL_HasProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_METAL_ALLOW_MACFAMILY1_BOOLEAN)) {
            SDL_SetBooleanProperty(create_props, SDL_PROP_GPU_DEVICE_CREATE_METAL_ALLOW_MACFAMILY1_BOOLEAN, false);
        }

        GPU_FillSupportedShaderFormats(create_props);
        data->device = SDL_CreateGPUDeviceWithProperties(create_props);

        if (!data->device) {
            return false;
        }
    }

    if (!GPU_InitShaders(&data->shaders, data->device)) {
        return false;
    }

    if (!GPU_InitPipelineCache(&data->pipeline_cache, data->device)) {
        return false;
    }

    // FIXME: What's a good initial size?
    if (!InitVertexBuffer(data, 1 << 16)) {
        return false;
    }

    if (window) {
        if (!SDL_ClaimWindowForGPUDevice(data->device, window)) {
            return false;
        }

        switch (renderer->output_colorspace) {
        case SDL_COLORSPACE_SRGB_LINEAR:
            data->swapchain.composition = SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
            break;
        case SDL_COLORSPACE_HDR10:
            data->swapchain.composition = SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084;
            break;
        case SDL_COLORSPACE_SRGB:
        default:
            data->swapchain.composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
            break;
        }
        data->swapchain.present_mode = SDL_GPU_PRESENTMODE_VSYNC;

        int vsync = (int)SDL_GetNumberProperty(create_props, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, 0);
        ChoosePresentMode(data->device, window, vsync, &data->swapchain.present_mode);

        if (!SDL_WindowSupportsGPUSwapchainComposition(data->device, window, data->swapchain.composition)) {
            return SDL_SetError("Unsupported output colorspace");
        }

        if (!SDL_SetGPUSwapchainParameters(data->device, window, data->swapchain.composition, data->swapchain.present_mode)) {
            return false;
        }

        SDL_SetGPUAllowedFramesInFlight(data->device, 1);

        int w, h;
        SDL_GetWindowSizeInPixels(window, &w, &h);

        if (!CreateBackbuffer(renderer, w, h)) {
            return false;
        }
    }

    for (int i = 0; i < SDL_arraysize(supported_formats); i++) {
        if (SDL_GPUTextureSupportsFormat(data->device,
                                         SDL_GetGPUTextureFormatFromPixelFormat(supported_formats[i]),
                                         SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
            SDL_AddSupportedTextureFormat(renderer, supported_formats[i]);
        }
    }
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_INDEX8);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_YV12);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_IYUV);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_I444);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_NV12);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_NV21);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_P010);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_I0FL);
    SDL_AddSupportedTextureFormat(renderer, SDL_PIXELFORMAT_I4FL);

    SDL_SetNumberProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 16384);

    data->state.viewport.min_depth = 0;
    data->state.viewport.max_depth = 1;
    data->state.command_buffer = SDL_AcquireGPUCommandBuffer(data->device);

    SDL_SetPointerProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, data->device);

    return true;
}

SDL_RenderDriver GPU_RenderDriver = {
    GPU_CreateRenderer, "gpu"
};

#endif // SDL_VIDEO_RENDER_GPU
