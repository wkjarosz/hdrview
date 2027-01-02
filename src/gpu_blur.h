/** \file gpu_blur.h
    Prototype: a Gaussian blur in fragment shaders, and a benchmark against the CPU filter.
*/
#pragma once

#include "array2d.h"
#include <array>
#include <string>
#include <vector>

/// How long each step of a GPU blur took, in milliseconds.
struct GpuBlurTimes
{ double upload = 0., blur = 0., readback = 0.; };

/// Blur the four channels \p src on the GPU with the separable kernel \p taps, and read the result back into \p dst.
/**
    Samples outside the image clamp to its edge, as in gaussian_blurred(). Returns an error message, or "" on success.
    We must call this on the main thread.
*/
std::string gpu_blur(const std::array<Array2Df, 4> &src, const std::vector<float> &taps, std::array<Array2Df, 4> &dst,
                     GpuBlurTimes &times);

/// The name of the GPU and its API.
std::string gpu_name();

/// Run the benchmark when the user requested it, and show its results in a window.
/**
    We start it on the desktop if the environment variable HDRVIEW_GPU_BENCH is set, and then quit once it is done. On
    the web, we start it if the page's address contains "gpubench".
*/
void gpu_blur_benchmark_frame();

/// The rows per draw call that keep each call short, so that a long blur does not trip the GPU driver's watchdog.
inline int gpu_blur_strip_rows(int width, int num_taps, int num_textures)
{
    const double per_row = double(width) * num_taps * num_textures;
    return std::max(1, int(double(1 << 28) / per_row));
}
