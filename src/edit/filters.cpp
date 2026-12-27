//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/filters.h"

#include "common.h"
#include "shared/shim.h"
#include "stb_image_resize2.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <smallthreadpool.h>
#include <stdexcept>
#include <vector>

namespace shader
{
using ResampleValue = float;

/// The image as resample.h reads it on the CPU.
struct ResampleSource
{
    ivec2           size;
    const Array2Df *image;
};

inline float resample_fetch(ResampleSource src, ivec2 p) { return (*src.image)(p.x, p.y); }
} // namespace shader

#include "shared/resample.h"

static_assert(BorderMode_Black == shader::BORDER_BLACK && BorderMode_Edge == shader::BORDER_EDGE &&
                  BorderMode_Repeat == shader::BORDER_REPEAT && BorderMode_Mirror == shader::BORDER_MIRROR,
              "BorderMode must match src/shared/resample.h");
static_assert(Sampler_Nearest == shader::SAMPLER_NEAREST && Sampler_Bilinear == shader::SAMPLER_BILINEAR &&
                  Sampler_Bicubic == shader::SAMPLER_BICUBIC,
              "Sampler must match src/shared/resample.h");

int wrap_coord(int p, int extent, int mode) { return shader::resample_wrap(p, extent, mode); }

namespace
{

/// The radius at which Gaussian taps of \p sigma stop, three standard deviations out.
/**
    Past three sigma the taps carry well under a thousandth of the weight.
*/
int gaussian_radius(float sigma) { return std::max(1, int(std::ceil(3.f * sigma))); }

/// Normalized 1D Gaussian taps of \p sigma, \p radius to a side.
std::vector<float> gaussian_taps(float sigma, int radius)
{
    std::vector<float> taps(size_t(2 * radius + 1));

    float sum = 0.f;
    for (int i = -radius; i <= radius; ++i)
    {
        const float t            = std::exp(-float(i * i) / (2.f * sigma * sigma));
        taps[size_t(i + radius)] = t;
        sum += t;
    }
    // normalize the truncated taps so they sum to 1
    for (auto &t : taps) t /= sum;

    return taps;
}

/// Normalized 1D Gaussian taps whose variance is exactly \p sigma squared, or none for a sigma of zero.
/**
    Sampled at whole samples, a Gaussian narrower than a sample or so has far less variance than its own, and as good
    as none below half of one. These are a sampled Gaussian of whatever width gives the taps the variance asked for,
    which a chain of small blurs needs, as each must add exactly its share.
*/
std::vector<float> variance_matched_gaussian_taps(float sigma)
{
    if (sigma <= 0.f)
        return {};

    auto variance = [](const std::vector<float> &taps)
    {
        const int radius = int(taps.size() / 2);
        float     v      = 0.f;
        for (int i = -radius; i <= radius; ++i) v += taps[size_t(i + radius)] * float(i * i);
        return v;
    };

    // the variance grows with the width, so bisect on it, at the radius sigma itself would stop at
    const int radius = gaussian_radius(sigma);
    float     lo = 1e-3f, hi = sigma + 1.f;
    for (int iteration = 0; iteration < 40; ++iteration)
    {
        const float mid                                                  = 0.5f * (lo + hi);
        (variance(gaussian_taps(mid, radius)) < sigma * sigma ? lo : hi) = mid;
    }
    return gaussian_taps(0.5f * (lo + hi), radius);
}

/// Convolve \p region of \p src with the separable kernel \p taps_x by \p taps_y.
/**
    The horizontal pass covers the region's columns over rows grown by the vertical radius, which is the set
    the vertical pass then reads. An empty tap list along an axis leaves that axis alone.
*/
Array2Df convolve_separable(const Array2Df &src, const Box2i &region, const std::vector<float> &taps_x,
                            const std::vector<float> &taps_y, AtomicProgress progress)
{
    const int  rx     = taps_x.empty() ? 0 : int(taps_x.size() / 2);
    const int  ry     = taps_y.empty() ? 0 : int(taps_y.size() / 2);
    const int  kx     = int(taps_x.size());
    const int  ky     = int(taps_y.size());
    const int  src_w  = src.width();
    const int  src_h  = src.height();
    const int2 extent = region.size();

    if (extent.x <= 0 || extent.y <= 0 || src_w <= 0 || src_h <= 0)
        return Array2Df{extent};

    // rows the vertical pass will reach for
    const int rows = extent.y + 2 * ry;

    // Columns of the output region whose horizontal support lies strictly inside [0, src_w).
    const int in_begin = int(std::clamp<int64_t>(int64_t(rx) - region.min.x, 0, extent.x));
    const int in_end   = int(std::clamp<int64_t>(int64_t(src_w) - rx - region.min.x, in_begin, extent.x));

    Array2Df  horizontal{int2{extent.x, rows}};
    const int block_size = std::max(1, 1024 * 1024 / std::max(1, extent.x));

    // a pass each, so each reports over half of this filter's share
    AtomicProgress h_progress{progress, 0.5f};
    h_progress.set_num_steps(rows);

    stp::parallel_for(stp::blocked_range<int>(0, rows, block_size),
                      [&](int j0, int j1, int, int)
                      {
                          for (int j = j0; j < j1; ++j)
                          {
                              if (h_progress.canceled())
                                  return;
                              const int    y       = region.min.y - ry + j;
                              const int    cy      = std::clamp(y, 0, src_h - 1);
                              const float *src_row = src.data() + size_t(cy) * size_t(src_w);
                              float       *dst_row = horizontal.data() + size_t(j) * size_t(extent.x);

                              if (taps_x.empty())
                              {
                                  for (int i = 0; i < in_begin; ++i)
                                      dst_row[i] = src_row[std::clamp(region.min.x + i, 0, src_w - 1)];
                                  if (in_end > in_begin)
                                      std::copy_n(src_row + (region.min.x + in_begin), size_t(in_end - in_begin),
                                                  dst_row + in_begin);
                                  for (int i = in_end; i < extent.x; ++i)
                                      dst_row[i] = src_row[std::clamp(region.min.x + i, 0, src_w - 1)];
                                  ++h_progress;
                                  continue;
                              }

                              // Left border: clamp each tap against [0, src_w).
                              for (int i = 0; i < in_begin; ++i)
                              {
                                  const int x   = region.min.x + i;
                                  float     sum = 0.f;
                                  for (int t = 0; t < kx; ++t)
                                      sum += taps_x[size_t(t)] * src_row[std::clamp(x - rx + t, 0, src_w - 1)];
                                  dst_row[i] = sum;
                              }

                              // Interior: unclamped, tap-outer unit-stride accumulation. horizontal is
                              // zero-initialized, so starting at t = 0 preserves the sequential summation order.
                              if (in_end > in_begin)
                              {
                                  const int    in_count = in_end - in_begin;
                                  const float *s_base   = src_row + (region.min.x + in_begin - rx);
                                  float       *d_base   = dst_row + in_begin;
                                  for (int t = 0; t < kx; ++t)
                                  {
                                      const float  w = taps_x[size_t(t)];
                                      const float *s = s_base + t;
                                      for (int i = 0; i < in_count; ++i) d_base[i] += w * s[i];
                                  }
                              }

                              // Right border: clamp each tap against [0, src_w).
                              for (int i = in_end; i < extent.x; ++i)
                              {
                                  const int x   = region.min.x + i;
                                  float     sum = 0.f;
                                  for (int t = 0; t < kx; ++t)
                                      sum += taps_x[size_t(t)] * src_row[std::clamp(x - rx + t, 0, src_w - 1)];
                                  dst_row[i] = sum;
                              }
                              ++h_progress;
                          }
                      });

    Array2Df       out{extent};
    AtomicProgress v_progress{progress, 0.5f};
    v_progress.set_num_steps(extent.y);

    stp::parallel_for(stp::blocked_range<int>(0, extent.y, block_size),
                      [&](int y0, int y1, int, int)
                      {
                          for (int y = y0; y < y1; ++y)
                          {
                              if (v_progress.canceled())
                                  return;
                              // the region's row y sits at index y + ry in the taller intermediate
                              const float *horiz_base = horizontal.data() + size_t(y) * size_t(extent.x);
                              float       *out_row    = out.data() + size_t(y) * size_t(extent.x);

                              if (taps_y.empty())
                              {
                                  std::copy_n(horiz_base + size_t(ry) * size_t(extent.x), size_t(extent.x), out_row);
                                  ++v_progress;
                                  continue;
                              }

                              // out is zero-initialized, so accumulating tap-outer preserves the sequential summation
                              // order while reading and writing contiguous rows.
                              for (int t = 0; t < ky; ++t)
                              {
                                  const float  w      = taps_y[size_t(t)];
                                  const float *in_row = horiz_base + size_t(t) * size_t(extent.x);
                                  for (int x = 0; x < extent.x; ++x) out_row[x] += w * in_row[x];
                              }
                              ++v_progress;
                          }
                      });

    return out;
}

/**
    One separable box pass, costing the same per sample whatever the half-widths: the sum over the box is
    carried along the row, then down the column, adding the sample entering it and subtracting the one
    leaving.

    \p src holds the samples for absolute coordinates starting at \p src_origin, so passes can be chained
    over arrays that each cover a different rectangle. Reads outside \p src clamp to its edge.
*/
Array2Df box_pass(const Array2Df &src, int2 src_origin, const Box2i &region, int rx, int ry)
{
    const int2 extent = region.size();
    const int  rows   = extent.y + 2 * ry;

    auto at = [&src, src_origin](int x, int y) { return src.clamped(x - src_origin.x, y - src_origin.y); };

    Array2Df    horizontal{int2{extent.x, rows}};
    const float inv_x = 1.f / float(2 * rx + 1);

    stp::parallel_for(stp::blocked_range<int>(0, rows, std::max(1, 1024 * 1024 / std::max(1, extent.x))),
                      [&](int j0, int j1, int, int)
                      {
                          for (int j = j0; j < j1; ++j)
                          {
                              const int y = region.min.y - ry + j;

                              float acc = 0.f;
                              for (int k = -rx; k <= rx; ++k) acc += at(region.min.x + k, y);
                              horizontal(0, j) = acc * inv_x;

                              for (int i = 1; i < extent.x; ++i)
                              {
                                  const int x = region.min.x + i;
                                  acc += at(x + rx, y) - at(x - 1 - rx, y);
                                  horizontal(i, j) = acc * inv_x;
                              }
                          }
                      });

    Array2Df    out{extent};
    const float inv_y = 1.f / float(2 * ry + 1);

    // the intermediate was sized to what this reads, so index it directly: the region's row y sits at
    // index y + ry, and the box around it spans [y, y + 2*ry]
    stp::parallel_for(stp::blocked_range<int>(0, extent.x, std::max(1, 1024 * 1024 / std::max(1, extent.y))),
                      [&](int x0, int x1, int, int)
                      {
                          for (int x = x0; x < x1; ++x)
                          {
                              float acc = 0.f;
                              for (int k = 0; k <= 2 * ry; ++k) acc += horizontal(x, k);
                              out(x, 0) = acc * inv_y;

                              for (int y = 1; y < extent.y; ++y)
                              {
                                  acc += horizontal(x, y + 2 * ry) - horizontal(x, y - 1);
                                  out(x, y) = acc * inv_y;
                              }
                          }
                      });

    return out;
}

/// \p b grown by \p by on every side, then clipped to \p bounds.
/**
    The clip keeps a chain of passes agreeing with the same chain over the whole image, which clamps against
    the image's own edge.
*/
Box2i dilated(const Box2i &b, int2 by, const Box2i &bounds)
{
    Box2i out{b.min - by, b.max + by};
    out.intersect(bounds);
    return out;
}

/**
    Widths for \p n boxes whose combined variance lands as near \p sigma as odd integers allow.

    Compute box blur size for desired sigma and number of iterations:
    The kernel resulting from repeated box blurs of the same width is the
    Irwin-Hall distribution
    (https://en.wikipedia.org/wiki/Irwin-Hall_distribution)

    The variance of the Irwin-Hall distribution with n unit-sized boxes:

         V(1, n) = n/12.

    Since V[w * X] = w^2 V[X] where w is a constant, we know that the
    variance will scale as follows using width-w boxes:

         V(w, n) = w^2*n/12.

    To achieve a certain standard deviation sigma, we want to solve:

         sqrt(V(w, n)) = w*sqrt(n/12) = sigma

    for w, given n and sigma; which is:

         w = sqrt(12/n)*sigma

    Rounding that single width to an odd integer is not good enough: the error does not shrink as the count
    rises (at sigma 6 it is 5% at six passes and 15% at twelve), so raising \p n would change how much blur
    there is. Splitting the passes between the two adjacent odd widths and solving for how many take the
    smaller keeps the total within a few percent everywhere.
*/
std::vector<int> box_widths_for_sigma(float sigma, int n)
{
    const double s2 = double(sigma) * double(sigma);

    // width a single box would need if widths could be continuous. An odd width can be a centered box; an
    // even one would need a symmetric pair of off-centered boxes, so round down and let the split below
    // make up the difference.
    int lower = int(std::floor(std::sqrt(12.0 * s2 / n + 1.0)));
    if (lower % 2 == 0)
        --lower;
    lower = std::max(1, lower);

    // how many passes take `lower`; the rest take the next odd width up
    const double ideal = (12.0 * s2 - double(n) * lower * lower - 4.0 * n * lower - 3.0 * n) / (-4.0 * lower - 4.0);
    const int    count = std::clamp(int(std::lround(ideal)), 0, n);

    std::vector<int> widths(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) widths[size_t(i)] = i < count ? lower : lower + 2;
    return widths;
}

} // namespace

const char *border_mode_name(int mode)
{
    switch (mode)
    {
    case BorderMode_Black: return "Black";
    case BorderMode_Edge: return "Edge";
    case BorderMode_Repeat: return "Repeat";
    case BorderMode_Mirror: return "Mirror";
    default: return "";
    }
}

const char *sampler_name(int sampler)
{
    switch (sampler)
    {
    case Sampler_Nearest: return "Nearest neighbor";
    case Sampler_Bilinear: return "Bilinear";
    case Sampler_Bicubic: return "Bicubic";
    default: return "";
    }
}

Array2Df shifted(const Array2Df &src, const Box2i &region, float dx, float dy, int sampler, int border_x, int border_y)
{
    const int2                   size = region.size();
    const shader::ResampleSource view{src.size(), &src};
    Array2Df                     out{size};

    const int block_size = std::max(1, 1024 * 1024 / std::max(1, size.x));
    stp::parallel_for(stp::blocked_range<int>(0, size.y, block_size),
                      [&](int y0, int y1, int, int)
                      {
                          for (int y = y0; y < y1; ++y)
                              for (int x = 0; x < size.x; ++x)
                                  out(x, y) = shader::resample_shifted(view, region.min + int2{x, y}, float2{dx, dy},
                                                                       sampler, border_x, border_y);
                      });

    return out;
}

Array2Df gaussian_blurred(const Array2Df &src, const Box2i &region, float sigma_x, float sigma_y,
                          AtomicProgress progress)
{
    auto taps = [](float sigma)
    { return sigma > 0.f ? gaussian_taps(sigma, gaussian_radius(sigma)) : std::vector<float>{}; };
    return convolve_separable(src, region, taps(sigma_x), taps(sigma_y), progress);
}

namespace
{

/// Run \p half_widths box passes in order, producing \p region.
/**
    Each pass reads its own half-width beyond what it produces, so the regions are worked out backwards from
    the one wanted and clipped at each step.
*/
Array2Df box_chain(const Array2Df &src, const Box2i &region, const std::vector<int2> &half_widths,
                   AtomicProgress progress)
{
    const Box2i bounds{int2{0}, src.size()};
    const int   n = int(half_widths.size());

    std::vector<Box2i> regions(size_t(n), Box2i{});
    Box2i              cur = region;
    for (int i = n - 1; i >= 0; --i)
    {
        regions[size_t(i)] = cur;
        cur                = dilated(cur, half_widths[size_t(i)], bounds);
    }

    // every pass costs the same, so they divide the share evenly
    const float    share = 1.f / float(n);
    AtomicProgress pass_progress{progress, share};
    pass_progress.set_num_steps(1);

    Array2Df buffer = box_pass(src, int2{0}, regions[0], half_widths[0].x, half_widths[0].y);
    int2     origin = regions[0].min;
    ++pass_progress;

    for (int i = 1; i < n && !progress.canceled(); ++i)
    {
        buffer = box_pass(buffer, origin, regions[size_t(i)], half_widths[size_t(i)].x, half_widths[size_t(i)].y);
        origin = regions[size_t(i)].min;
        ++pass_progress;
    }

    return buffer;
}

} // namespace

Array2Df box_blurred(const Array2Df &src, const Box2i &region, int half_width_x, int half_width_y, int iterations,
                     AtomicProgress progress)
{
    const int2 h = int2{std::max(0, half_width_x), std::max(0, half_width_y)};
    return box_chain(src, region, std::vector<int2>(size_t(std::max(1, iterations)), h), progress);
}

Array2Df fast_gaussian_blurred(const Array2Df &src, const Box2i &region, float sigma_x, float sigma_y, int iterations,
                               AtomicProgress progress)
{
    const int n = std::max(1, iterations);

    // widths chosen so the combined variance lands on sigma; see box_widths_for_sigma()
    const std::vector<int> wx =
        sigma_x > 0.f ? box_widths_for_sigma(sigma_x, n) : std::vector<int>(static_cast<size_t>(n), 1);
    const std::vector<int> wy =
        sigma_y > 0.f ? box_widths_for_sigma(sigma_y, n) : std::vector<int>(static_cast<size_t>(n), 1);

    std::vector<int2> half_widths(static_cast<size_t>(n), int2{0});
    for (int i = 0; i < n; ++i) half_widths[size_t(i)] = int2{(wx[size_t(i)] - 1) / 2, (wy[size_t(i)] - 1) / 2};

    return box_chain(src, region, half_widths, progress);
}

Array2Df unsharp_masked(const Array2Df &src, const Box2i &region, float sigma, float amount, AtomicProgress progress)
{
    // the blur is all of the cost; adding the difference back is one pass over the region
    const Array2Df blurred = gaussian_blurred(src, region, sigma, sigma, progress);
    const int2     extent  = region.size();

    Array2Df  out{extent};
    const int block_size = std::max(1, 1024 * 1024 / std::max(1, extent.x));
    stp::parallel_for(stp::blocked_range<int>(0, extent.y, block_size),
                      [&](int y0, int y1, int, int)
                      {
                          for (int y = y0; y < y1; ++y)
                              for (int x = 0; x < extent.x; ++x)
                              {
                                  const float v = src.clamped(region.min.x + x, region.min.y + y);
                                  out(x, y)     = v + amount * (v - blurred(x, y));
                              }
                      });

    return out;
}

Array2Df median_filtered(const Array2Df &src, const Box2i &region, float radius, bool disc, AtomicProgress progress)
{
    const int2  extent = region.size();
    const int   r      = std::max(0, int(std::ceil(radius)));
    const float r2     = radius * radius;

    Array2Df out{extent};
    if (r == 0)
    {
        for (int y = 0; y < extent.y; ++y)
            for (int x = 0; x < extent.x; ++x) out(x, y) = src.clamped(region.min.x + x, region.min.y + y);
        return out;
    }

    progress.set_num_steps(extent.y);

    stp::parallel_for(stp::blocked_range<int>(0, extent.y, 1),
                      [&](int y0, int y1, int, int)
                      {
                          // reused across the whole block rather than reallocated per sample
                          std::vector<float> window;
                          window.reserve(size_t((2 * r + 1) * (2 * r + 1)));

                          for (int y = y0; y < y1; ++y)
                          {
                              if (progress.canceled())
                                  return;

                              for (int x = 0; x < extent.x; ++x)
                              {
                                  window.clear();
                                  for (int dy = -r; dy <= r; ++dy)
                                      for (int dx = -r; dx <= r; ++dx)
                                          if (!disc || float(dx * dx + dy * dy) <= r2)
                                              window.push_back(
                                                  src.clamped(region.min.x + x + dx, region.min.y + y + dy));

                                  // nth_element is linear, and only the middle value is wanted
                                  const size_t mid = window.size() / 2;
                                  std::nth_element(window.begin(), window.begin() + long(mid), window.end());
                                  out(x, y) = window[mid];
                              }

                              ++progress;
                          }
                      });

    return out;
}

Array2Df zapped_gremlins(const Array2Df &src, const Box2i &region, float replacement)
{
    const int2 extent = region.size();
    Array2Df   out{extent};

    const int block_size = std::max(1, 1024 * 1024 / std::max(1, extent.x));
    stp::parallel_for(stp::blocked_range<int>(0, extent.y, block_size),
                      [&](int y0, int y1, int, int)
                      {
                          for (int y = y0; y < y1; ++y)
                              for (int x = 0; x < extent.x; ++x)
                              {
                                  const int   sx = region.min.x + x, sy = region.min.y + y;
                                  const float v = src.clamped(sx, sy);
                                  if (std::isfinite(v))
                                  {
                                      out(x, y) = v;
                                      continue;
                                  }

                                  // the eight around it, skipping any that are gremlins themselves
                                  std::array<float, 8> ring;
                                  int                  n = 0;
                                  for (int dy = -1; dy <= 1; ++dy)
                                      for (int dx = -1; dx <= 1; ++dx)
                                      {
                                          if (dx == 0 && dy == 0)
                                              continue;
                                          const float nv = src.clamped(sx + dx, sy + dy);
                                          if (std::isfinite(nv))
                                              ring[size_t(n++)] = nv;
                                      }

                                  if (n == 0)
                                  {
                                      // in the middle of a run of them there is nothing to agree with
                                      out(x, y) = replacement;
                                      continue;
                                  }

                                  const size_t mid = size_t(n) / 2;
                                  std::nth_element(ring.begin(), ring.begin() + long(mid), ring.begin() + n);
                                  out(x, y) = ring[mid];
                              }
                      });

    return out;
}

const char *mip_filter_name(int filter)
{
    static const char *names[MipFilter_COUNT] = {"Box", "Mitchell", "Gaussian"};
    return filter >= 0 && filter < MipFilter_COUNT ? names[filter] : "";
}

std::vector<int2> mip_level_sizes(int2 size, int per_octave)
{
    std::vector<int2> sizes;
    int2              last = size;
    for (int l = 1; la::maxelem(last) > 1; ++l)
    {
        const double s    = std::exp2(-double(l) / double(std::max(1, per_octave)));
        const int2   next = la::max(int2{int(std::floor(size.x * s)), int(std::floor(size.y * s))}, int2{1});
        if (next != last)
            sizes.push_back(last = next);
    }
    return sizes;
}

Array2Df mip_level(const Array2Df &previous, int2 size, int filter, float sigma, float blurred)
{
    const int2 n = previous.size();
    Array2Df   out{size};
    if (filter != MipFilter_Gaussian)
    {
        if (!stbir_resize(previous.data(), n.x, n.y, 0, out.data(), size.x, size.y, 0, STBIR_1CHANNEL, STBIR_TYPE_FLOAT,
                          STBIR_EDGE_CLAMP, filter == MipFilter_Box ? STBIR_FILTER_BOX : STBIR_FILTER_MITCHELL))
            throw std::runtime_error{"Failed to resample image."};
        return out;
    }

    // where each of the level's samples falls among the previous level's, held inside them
    const float2 ratio{float(n.x) / float(size.x), float(n.y) / float(size.y)};
    auto at = [&](int i, int a) { return std::clamp((float(i) + 0.5f) * ratio[a] - 0.5f, 0.f, float(n[a] - 1)); };

    // A bilinear read a fraction t past a sample blurs by t (1 - t) of a squared sample, so the reads blur by the mean
    // of that over the positions they take, a sixth for positions spread evenly and a quarter for a halving's, which
    // all fall halfway; the blur makes up what the level lacks after the previous level's and the reads'.
    auto lacking = [&](int a)
    {
        double reads = 0.0;
        for (int i = 0; i < size[a]; ++i)
        {
            const float t = at(i, a) - std::floor(at(i, a));
            reads += double(t) * double(1.f - t);
        }
        reads /= double(size[a]);
        return std::sqrt(std::max(0.f, sigma * sigma * ratio[a] * ratio[a] - blurred * blurred - float(reads)));
    };
    const Array2Df smooth = convolve_separable(previous, Box2i{int2{0}, n}, variance_matched_gaussian_taps(lacking(0)),
                                               variance_matched_gaussian_taps(lacking(1)), {});

    for (int y = 0; y < size.y; ++y)
        for (int x = 0; x < size.x; ++x)
        {
            const float2 p{at(x, 0), at(y, 1)};
            const int2   p0 = int2(la::floor(p));
            const int2   p1 = la::min(p0 + 1, n - 1);
            const float2 t  = p - float2(p0);
            out(x, y)       = (1.f - t.y) * ((1.f - t.x) * smooth(p0.x, p0.y) + t.x * smooth(p1.x, p0.y)) +
                              t.y * ((1.f - t.x) * smooth(p0.x, p1.y) + t.x * smooth(p1.x, p1.y));
        }
    return out;
}
