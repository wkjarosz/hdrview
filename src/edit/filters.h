//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "box.h"
#include "edit/progress.h"

#include <vector>

/**
    These neighborhood filters each work on one channel. Each computes only \p region of \p src, reading past it
    as far as the kernel extends, and returns a new array of region.size(). The blurs clamp at the channel edge; the
    resampling filters take a BorderMode. The caller must discard the partial result of a canceled filter.
*/

/// How a filter reads past the edge of a channel.
/**
    We choose it per axis, since an image can tile along one axis and not the other.
*/
using BorderMode = int;
enum BorderMode_ : BorderMode
{
    BorderMode_Black = 0, ///< Samples outside are zero
    BorderMode_Edge,      ///< The nearest edge sample
    BorderMode_Repeat,    ///< The channel tiles
    BorderMode_Mirror,    ///< The channel tiles with every other copy reflected, which avoids seams

    BorderMode_COUNT
};

const char *border_mode_name(int mode);

/// The coordinate \p mode maps \p p to in a channel of size \p extent, or -1 for a zero sample.
int wrap_coord(int p, int extent, int mode);

/// How a filter reconstructs between samples.
/**
    All three agree at whole-sample offsets, so the choice has no effect for an integral offset.
*/
using Sampler = int;
enum Sampler_ : Sampler
{
    Sampler_Nearest = 0,
    Sampler_Bilinear,
    Sampler_Bicubic,

    Sampler_COUNT
};

const char *sampler_name(int sampler);

/// Move the samples by \p dx, \p dy, with \p border_x and \p border_y at the edges.
/**
    Positive offsets move the image right and down. The offsets may be fractional; \p sampler reconstructs between
    samples and has no effect when both are integral. With BorderMode_Repeat the shift wraps, so a tiling texture
    still tiles.
*/
Array2Df shifted(const Array2Df &src, const Box2i &region, float dx, float dy, int sampler = Sampler_Bilinear,
                 int border_x = BorderMode_Repeat, int border_y = BorderMode_Repeat);

/// Blur separably with a Gaussian of the given standard deviations, in samples; a sigma of 0 skips that axis.
/**
    The cost is O(radius) per sample, with a sampled Gaussian kernel. fast_gaussian_blurred() is an
    approximation that is cheaper for wide blurs.
*/
Array2Df gaussian_blurred(const Array2Df &src, const Box2i &region, float sigma_x, float sigma_y,
                          AtomicProgress progress = {});

/// Average over a box of the given half-widths, \p iterations times, in time independent of the widths.
/**
    Iterating widens the blur. fast_gaussian_blurred() approximates a Gaussian of a given width instead.
*/
Array2Df box_blurred(const Array2Df &src, const Box2i &region, int half_width_x, int half_width_y, int iterations = 1,
                     AtomicProgress progress = {});

/// Approximate a Gaussian blur by repeated box blurs, in time independent of \p sigma_x and \p sigma_y.
/**
    We solve for the box widths from \p sigma (box_widths_for_sigma()), so \p iterations changes only how close
    the result is to a Gaussian, not its width. Three passes are already hard to tell from a Gaussian.
*/
Array2Df fast_gaussian_blurred(const Array2Df &src, const Box2i &region, float sigma_x, float sigma_y,
                               int iterations = 6, AtomicProgress progress = {});

/// Median over the disc (or square, if !\p disc) of radius \p radius around each sample.
/**
    It removes fireflies without smearing them. It has no separable form and costs O(radius^2) per sample, so it
    reports \p progress.
*/
Array2Df median_filtered(const Array2Df &src, const Box2i &region, float radius, bool disc = true,
                         AtomicProgress progress = {});

/// Replace every non-finite sample with the median of its finite neighbors.
/**
    We leave finite samples unchanged, however extreme. We use \p replacement only where a sample has no finite
    neighbor.
*/
Array2Df zapped_gremlins(const Array2Df &src, const Box2i &region, float replacement = 0.f);

/// Sharpen by adding back \p amount times what a blur of \p sigma removed.
/**
    An \p amount of 0 leaves the image unchanged and 1 doubles that detail. A small \p sigma sharpens fine
    texture; a large one raises local contrast.
*/
Array2Df unsharp_masked(const Array2Df &src, const Box2i &region, float sigma, float amount,
                        AtomicProgress progress = {});

/// The filter that produces a mip level from the one before it.
using MipFilter = int;
enum MipFilter_ : MipFilter
{
    MipFilter_Box = 0,  ///< The average of what each sample covers
    MipFilter_Mitchell, ///< Mitchell and Netravali's cubic, stb's default for downsampling
    MipFilter_Gaussian, ///< A Gaussian of a given width, in the level's own samples

    MipFilter_COUNT
};

/// The name the mip dialog shows for \p filter, a MipFilter.
const char *mip_filter_name(int filter);

/// The sizes of the levels below an image of \p size, \p per_octave of them to each halving, down to a single sample.
/**
    Level l is the size times 2^(-l / per_octave), rounded down, so a level a whole number of octaves down matches
    repeated halving with rounding down. We omit a level that would have the size of the one before it, which
    happens at small sizes with several levels per octave.
*/
std::vector<int2> mip_level_sizes(int2 size, int per_octave);

/// The mip level of \p size below \p previous, filtered from it by \p filter, a MipFilter.
/**
    Box and Mitchell use stb's resampler. A Gaussian blurs the level by \p sigma of its own samples, which are r
    samples of \p previous, given that \p previous is already blurred by \p blurred of its own samples. We read the
    level bilinearly from \p previous at its sample centers, which adds a blur of variance v, so we first blur
    \p previous by the remainder, sqrt((r sigma)^2 - blurred^2 - v). Gaussians compose, so each level of a chain of
    these is as if filtered directly from the image, which has no blur of its own.
*/
Array2Df mip_level(const Array2Df &previous, int2 size, int filter, float sigma = 0.5f, float blurred = 0.f);
