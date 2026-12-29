/** \file metal_capture.mm
    \author Wojciech Jarosz
*/

#include "metal_capture.h"

#include "imgui_test_engine/imgui_te_engine.h"

#include <hello_imgui/hello_imgui.h>
#include <hello_imgui/internal/backend_impls/rendering_metal.h>

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "stb_image_write.h"

using HelloImGui::GetMetalGlobals;

/// The texture of the last frame; the test engine captures after the swap, when Hello ImGui has released the drawable
static id<MTLTexture> s_frame = nil;

/// The number of pixels across each point.
static int pixels_per_point() { return std::max(1, (int)std::lround(ImGui::GetIO().DisplayFramebufferScale.x)); }

/// Read a rectangle of the last frame, given in pixels, as 8-bit RGB; empty if it cannot be read.
static std::vector<unsigned char> read_frame(int x, int y, int w, int h)
{
    // a texture from before install_metal_capture() cannot be copied
    if (!s_frame || s_frame.framebufferOnly)
        return {};

    const bool is_float = s_frame.pixelFormat == MTLPixelFormatRGBA16Float;
    if (!is_float && s_frame.pixelFormat != MTLPixelFormatBGRA8Unorm)
        return {};

    const int    width = (int)s_frame.width, height = (int)s_frame.height;
    const size_t row_bytes = size_t(width) * (is_float ? 8 : 4);

    id<MTLBuffer> buffer = [GetMetalGlobals().caMetalLayer.device newBufferWithLength:row_bytes * size_t(height)
                                                                              options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer>      commands = [GetMetalGlobals().mtlCommandQueue commandBuffer];
    id<MTLBlitCommandEncoder> blit     = [commands blitCommandEncoder];
    [blit copyFromTexture:s_frame
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(s_frame.width, s_frame.height, 1)
                        toBuffer:buffer
               destinationOffset:0
          destinationBytesPerRow:row_bytes
        destinationBytesPerImage:row_bytes * size_t(height)];
    [blit endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    if (commands.status != MTLCommandBufferStatusCompleted)
        return {};

    const auto value = [&](int px, int py, int c) -> float
    {
        const size_t i = (size_t(py) * size_t(width) + size_t(px)) * 4;
        if (is_float)
            return std::clamp((float)((const __fp16 *)buffer.contents)[i + size_t(c)], 0.f, 1.f);
        return ((const unsigned char *)buffer.contents)[i + size_t(2 - c)] / 255.f; // BGRA
    };

    std::vector<unsigned char> rgb;
    rgb.reserve(size_t(w) * size_t(h) * 3);
    for (int py = y; py < y + h; ++py)
        for (int px = x; px < x + w; ++px)
            for (int c = 0; c < 3; ++c)
                rgb.push_back((unsigned char)std::lround(
                    255.f * value(std::clamp(px, 0, width - 1), std::clamp(py, 0, height - 1), c)));
    return rgb;
}

/// Copy the last frame into `pixels`, as 8-bit RGBA; x, y, w and h are in points.
static bool capture_frame(ImGuiID, int x, int y, int w, int h, unsigned int *pixels, void *)
{
    const int  scale = pixels_per_point();
    const auto rgb   = read_frame(x * scale, y * scale, w * scale, h * scale);
    if (rgb.empty())
        return false;

    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
        {
            int sum[3] = {0, 0, 0};
            for (int py = j * scale; py < (j + 1) * scale; ++py)
                for (int px = i * scale; px < (i + 1) * scale; ++px)
                    for (int c = 0; c < 3; ++c)
                        sum[c] += rgb[(size_t(py) * size_t(w * scale) + size_t(px)) * 3 + size_t(c)];
            const int  n                              = scale * scale;
            const auto mean                           = [n](int v) { return (v + n / 2) / n; };
            pixels[size_t(j) * size_t(w) + size_t(i)] = IM_COL32(mean(sum[0]), mean(sum[1]), mean(sum[2]), 255);
        }
    return true;
}

bool save_metal_frame(const char *file, const ImRect &rect)
{
    const int  scale = pixels_per_point();
    const int  w = (int)rect.GetWidth() * scale, h = (int)rect.GetHeight() * scale;
    const auto rgb = read_frame((int)rect.Min.x * scale, (int)rect.Min.y * scale, w, h);
    return !rgb.empty() && stbi_write_png(file, w, h, 3, rgb.data(), w * 3) != 0;
}

void install_metal_capture(ImGuiTestEngineIO &io)
{
    GetMetalGlobals().caMetalLayer.framebufferOnly = NO;

    HelloImGui::GetRunnerParams()->callbacks.BeforeSwap = [] { s_frame = GetMetalGlobals().caMetalDrawable.texture; };
    io.ScreenCaptureFunc                                = capture_frame;
}
