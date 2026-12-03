/** \file dither.h
    This file defines the noise HDRView adds before quantizing, which the shaders and C++ compile from one source;
    see shim.h for the dialect.

    Both languages read a blue-noise texture of 8-bit ranks, the shaders through a sampler and C++ through
    dither_texture_data(). These functions convert a rank into noise.
*/

#ifndef HDRVIEW_SHARED_DITHER_H
#define HDRVIEW_SHARED_DITHER_H

#ifdef __cplusplus
#include "shim.h"
#endif

SHARED_BEGIN

/// Uniform noise in (-0.5, 0.5), centered on zero, from one of the dither texture's ranks, 0 to 255.
SHARED_FN float box_from_rank(float rank) { return (rank + 0.5f) / 256.0f - 0.5f; }

/// Triangular noise in (-0.5, 0.5), peaked at zero, from uniform noise \p box in (-0.5, 0.5).
/**
    We invert the triangle's distribution function on each side of zero. The sum of two independent uniform
    variables has this distribution, which, at twice this width, makes the mean and variance of the quantization
    error independent of the signal.
*/
SHARED_FN float tent_from_box(float box)
{
    const float r = 2.0f * box;
    return 0.5f * copysign(1.0f - sqrt(1.0f - abs(r)), r);
}

SHARED_END

#endif
