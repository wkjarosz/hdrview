#if defined(HELLOIMGUI_HAS_METAL)

#include "gpu_blur.h"
#include "timer.h"

#include <hello_imgui/internal/backend_impls/rendering_metal.h>

#import <Metal/Metal.h>

using HelloImGui::GetMetalGlobals;

namespace
{
const char *k_source = R"(
#include <metal_stdlib>
using namespace metal;

vertex float4 corner(uint id [[vertex_id]]) { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.0, 1.0); }

// along the rows, from the four channel textures into one RGBA texture
fragment float4 horizontal(float4 pos [[position]], array<texture2d<float>, 4> c [[texture(0)]],
                           constant float *weights [[buffer(0)]], constant int &radius [[buffer(1)]])
{
    int2   p   = int2(pos.xy);
    int    end = int(c[0].get_width()) - 1;
    float4 sum = 0.0;
    for (int i = -radius; i <= radius; ++i)
    {
        uint2 q = uint2(clamp(p.x + i, 0, end), p.y);
        sum += weights[i + radius] * float4(c[0].read(q).r, c[1].read(q).r, c[2].read(q).r, c[3].read(q).r);
    }
    return sum;
}

fragment float4 vertical(float4 pos [[position]], texture2d<float> c [[texture(0)]],
                         constant float *weights [[buffer(0)]], constant int &radius [[buffer(1)]])
{
    int2   p   = int2(pos.xy);
    int    end = int(c.get_height()) - 1;
    float4 sum = 0.0;
    for (int i = -radius; i <= radius; ++i)
        sum += weights[i + radius] * c.read(uint2(p.x, clamp(p.y + i, 0, end)));
    return sum;
}
)";

id<MTLTexture> make_texture(id<MTLDevice> device, MTLPixelFormat format, int2 size, bool target)
{
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                                 width:(NSUInteger)size.x
                                                                                height:(NSUInteger)size.y
                                                                             mipmapped:NO];
    d.storageMode           = MTLStorageModePrivate;
    d.usage                 = MTLTextureUsageShaderRead | (target ? MTLTextureUsageRenderTarget : 0);
    return [device newTextureWithDescriptor:d];
}
} // namespace

std::string gpu_name() { return std::string(GetMetalGlobals().caMetalLayer.device.name.UTF8String) + ", Metal"; }

std::string gpu_blur(const std::array<Array2Df, 4> &src, const std::vector<float> &taps, std::array<Array2Df, 4> &dst,
                     GpuBlurTimes &times)
{
    @autoreleasepool
    {
        id<MTLDevice>       device = GetMetalGlobals().caMetalLayer.device;
        id<MTLCommandQueue> queue  = GetMetalGlobals().mtlCommandQueue;
        NSError            *error  = nil;

        id<MTLLibrary> library = [device newLibraryWithSource:@(k_source) options:nil error:&error];
        if (!library)
            return error.localizedDescription.UTF8String;
        id<MTLRenderPipelineState> pipelines[2];
        for (int pass = 0; pass < 2; ++pass)
        {
            MTLRenderPipelineDescriptor *d    = [MTLRenderPipelineDescriptor new];
            d.vertexFunction                  = [library newFunctionWithName:@"corner"];
            d.fragmentFunction                = [library newFunctionWithName:pass == 0 ? @"horizontal" : @"vertical"];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
            pipelines[pass]                   = [device newRenderPipelineStateWithDescriptor:d error:&error];
            if (!pipelines[pass])
                return error.localizedDescription.UTF8String;
        }

        const int2       size      = src[0].size();
        const int        radius    = int(taps.size() / 2);
        const NSUInteger row_bytes = NSUInteger(size.x) * sizeof(float), bytes = row_bytes * NSUInteger(size.y);
        const MTLSize    extent = MTLSizeMake(NSUInteger(size.x), NSUInteger(size.y), 1);
        const MTLOrigin  origin = MTLOriginMake(0, 0, 0);

        Timer                     timer;
        id<MTLTexture>            channel[4];
        id<MTLCommandBuffer>      commands = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit     = [commands blitCommandEncoder];
        for (int c = 0; c < 4; ++c)
        {
            channel[c]           = make_texture(device, MTLPixelFormatR32Float, size, false);
            id<MTLBuffer> staged = [device newBufferWithBytes:src[size_t(c)].data()
                                                       length:bytes
                                                      options:MTLResourceStorageModeShared];
            [blit copyFromBuffer:staged
                       sourceOffset:0
                  sourceBytesPerRow:row_bytes
                sourceBytesPerImage:bytes
                         sourceSize:extent
                          toTexture:channel[c]
                   destinationSlice:0
                   destinationLevel:0
                  destinationOrigin:origin];
        }
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        times.upload = timer.elapsed();

        timer.reset();
        id<MTLBuffer>  weights   = [device newBufferWithBytes:taps.data()
                                                       length:taps.size() * sizeof(float)
                                                      options:MTLResourceStorageModeShared];
        id<MTLTexture> target[2] = {make_texture(device, MTLPixelFormatRGBA32Float, size, true),
                                    make_texture(device, MTLPixelFormatRGBA32Float, size, true)};
        for (int pass = 0; pass < 2; ++pass)
        {
            const int inputs = pass == 0 ? 4 : 1;
            const int rows   = gpu_blur_strip_rows(size.x, int(taps.size()), inputs);
            for (int y = 0; y < size.y; y += rows)
            {
                MTLRenderPassDescriptor *d        = [MTLRenderPassDescriptor renderPassDescriptor];
                d.colorAttachments[0].texture     = target[pass];
                d.colorAttachments[0].loadAction  = y == 0 ? MTLLoadActionDontCare : MTLLoadActionLoad;
                d.colorAttachments[0].storeAction = MTLStoreActionStore;
                commands                          = [queue commandBuffer];
                id<MTLRenderCommandEncoder> draw  = [commands renderCommandEncoderWithDescriptor:d];
                [draw setRenderPipelineState:pipelines[pass]];
                [draw setScissorRect:MTLScissorRect{0, NSUInteger(y), NSUInteger(size.x),
                                                    NSUInteger(std::min(rows, size.y - y))}];
                for (int i = 0; i < inputs; ++i)
                    [draw setFragmentTexture:pass == 0 ? channel[i] : target[0] atIndex:NSUInteger(i)];
                [draw setFragmentBuffer:weights offset:0 atIndex:0];
                [draw setFragmentBytes:&radius length:sizeof(radius) atIndex:1];
                [draw drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [draw endEncoding];
                [commands commit];
            }
        }
        [commands waitUntilCompleted];
        times.blur = timer.elapsed();
        if (commands.error)
            return commands.error.localizedDescription.UTF8String;

        timer.reset();
        id<MTLBuffer> result = [device newBufferWithLength:4 * bytes options:MTLResourceStorageModeShared];
        commands             = [queue commandBuffer];
        blit                 = [commands blitCommandEncoder];
        [blit copyFromTexture:target[1]
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:origin
                          sourceSize:extent
                            toBuffer:result
                   destinationOffset:0
              destinationBytesPerRow:4 * row_bytes
            destinationBytesPerImage:4 * bytes];
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        const float *rgba = (const float *)result.contents;
        for (int c = 0; c < 4; ++c)
        {
            dst[size_t(c)] = Array2Df{size};
            float *out     = dst[size_t(c)].data();
            for (size_t i = 0, n = bytes / sizeof(float); i < n; ++i) out[i] = rgba[4 * i + size_t(c)];
        }
        times.readback = timer.elapsed();
    }
    return "";
}

#endif
