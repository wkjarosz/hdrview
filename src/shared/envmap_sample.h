/** \file envmap_sample.h
    This file reads an environment map by direction, for the remap edits on the CPU and the image shader's preview of
    them on the GPU, from one source. See shim.h for the dialect.

    The two versions differ only in where the texels come from, which the includer defines before including this file:
    - `EnvValue`, the result of one texel read: one channel's float on the CPU, the four shown channels' vec4 on the
      GPU;
    - `struct EnvSource`, with at least the fields `int mapping` (an ENVMAP_ constant), `int levels` (the number of mip
      levels), `float ratio` (the ratio of texel sizes between consecutive levels), `float spread` (the variance each
      step down blurs by, in squared texels of the larger level) and `ivec2 size` (the image's size at level 0);
    - `EnvValue envmap_fetch(EnvSource src, int level, int chart, ivec2 size, ivec2 p)`, texel \p p of \p chart at
      \p level, whose charts are \p size, where \p p is always inside the chart.

    A chart is a piece of the sphere laid out flat in its own coordinates: the whole image for every mapping but the
    two cube layouts, and for those, one face in cube_face_st()'s coordinates. The functions here read charts in
    [0,1]^2 and wrap a read past a chart's edge onto the adjacent part of the sphere.
*/

#ifndef HDRVIEW_SHARED_ENVMAP_SAMPLE_H
#define HDRVIEW_SHARED_ENVMAP_SAMPLE_H

#ifdef __cplusplus
#include "envmap.h"
#endif

SHARED_BEGIN

/// The size of each chart of \p src at \p level, shrinking by `ratio` per level and rounding down.
SHARED_FN ivec2 envmap_chart_size(EnvSource src, int level)
{
    ivec2 s = src.size;
    if (envmap_is_cube(src.mapping))
    {
        int n = envmap_face_size(src.mapping, src.size);
        s     = ivec2(n, n);
    }
    // the nudge prevents an exact quotient from rounding down to the integer below
    float f = pow(src.ratio, float(level));
    return ivec2(max(1, int(floor(float(s.x) / f + 1e-4f))), max(1, int(floor(float(s.y) / f + 1e-4f))));
}

/// Texel \p p of an image of \p size in \p mapping, wrapped as the sphere continues past the image's edges.
/**
    Lat-long and cylindrical wrap in u; past a pole, the row reflects and u shifts by half a turn. The equal-area
    square joins each edge to itself folded about its midpoint, so past an edge we mirror back across that edge and
    flip along it, as in PBRT's WrapEqualAreaSquare() but with texel -1 the mirror of texel 0 on both sides. Every
    other mapping clamps, as does any texel more than one image away.
*/
SHARED_FN ivec2 envmap_wrap_texel(int mapping, ivec2 p, ivec2 size)
{
    int x = p.x, y = p.y, w = size.x, h = size.y;
    if (x >= 0 && y >= 0 && x < w && y < h)
        return p;
    if (mapping == ENVMAP_EQUAL_AREA)
    {
        if (x < 0 || x >= w)
        {
            x = x < 0 ? -1 - x : 2 * w - 1 - x;
            y = h - 1 - y;
        }
        if (y < 0 || y >= h)
        {
            y = y < 0 ? -1 - y : 2 * h - 1 - y;
            x = w - 1 - x;
        }
    }
    else if (mapping == ENVMAP_LAT_LONG || mapping == ENVMAP_CYLINDRICAL)
    {
        if (y < 0 || y >= h)
        {
            y = y < 0 ? -1 - y : 2 * h - 1 - y;
            x += w / 2;
        }
        x = floor_mod(x, w);
    }
    return ivec2(clamp(x, 0, w - 1), clamp(y, 0, h - 1));
}

/// The face and texel that texel \p p of \p face, with \p n texels a side, corresponds to, as (face, x, y).
/**
    Inside the face, this is the texel itself; past an edge, it is the texel of the face that the direction through
    its center hits.
*/
SHARED_FN ivec3 envmap_wrap_face_texel(int face, ivec2 p, int n)
{
    if (p.x >= 0 && p.y >= 0 && p.x < n && p.y < n)
        return ivec3(face, p.x, p.y);

    vec3 d  = cube_face_vector(face, vec2((float(p.x) + 0.5f) / float(n), (float(p.y) + 0.5f) / float(n)));
    int  g  = cube_face_of(d);
    vec2 st = cube_face_st(g, d);
    return ivec3(g, clamp(int(floor(st.x * float(n))), 0, n - 1), clamp(int(floor(st.y * float(n))), 0, n - 1));
}

/// Texel \p p of \p chart at \p level, whose charts are \p size, wrapped onto the sphere wherever it lies.
SHARED_FN EnvValue envmap_texel(EnvSource src, int level, int chart, ivec2 size, ivec2 p)
{
    // We fetch in each branch so that the CPU compiler can specialize each one for its layout. A single fetch after
    // the branch links the image shader 10% faster on NVIDIA but makes the remap 5% slower.
    if (envmap_is_cube(src.mapping))
    {
        ivec3 q = envmap_wrap_face_texel(chart, p, size.x);
        return envmap_fetch(src, level, q.x, size, ivec2(q.y, q.z));
    }
    return envmap_fetch(src, level, chart, size, envmap_wrap_texel(src.mapping, p, size));
}

/// Where direction \p d falls in \p chart's coordinates, which for a cube face may be past its edges.
SHARED_FN vec2 envmap_chart_point(int mapping, int chart, vec3 d)
{ return envmap_is_cube(mapping) ? cube_face_st(chart, d) : envmap_xyz_to_uv(mapping, d); }

/// Where direction \p d falls in \p mapping, as the point on its chart followed by the chart.
SHARED_FN vec3 envmap_locate(int mapping, vec3 d)
{
    int  chart = envmap_is_cube(mapping) ? cube_face_of(d) : 0;
    vec2 st    = envmap_chart_point(mapping, chart, d);
    return vec3(st.x, st.y, float(chart));
}

/// A bilinear read at \p level, whose charts are \p size, of point \p st of \p chart, anywhere on the chart's plane.
/**
    A cube face's plane extends past its edges, where the direction belongs to another face, so we read that face.
    Any other chart wraps texel by texel.
*/
SHARED_FN EnvValue envmap_bilinear(EnvSource src, int level, int chart, ivec2 size, vec2 st)
{
    vec3 at = vec3(st.x, st.y, float(chart));
    if (envmap_is_cube(src.mapping) && (st.x < 0.0f || st.x > 1.0f || st.y < 0.0f || st.y > 1.0f))
        at = envmap_locate(src.mapping, cube_face_vector(chart, st));

    int   c = int(at.z);
    float x = at.x * float(size.x) - 0.5f, y = at.y * float(size.y) - 0.5f;
    float fx = floor(x), fy = floor(y);
    float tx = x - fx, ty = y - fy;
    int   x0 = int(fx), y0 = int(fy);

    // the four texels in one loop, so that the texel read is written once (see envmap_probe_line())
    EnvValue sum = EnvValue(0.0f);
    for (int k = 0; k < 4; ++k)
    {
        int dx = k % 2, dy = k / 2;
        sum += ((dx == 0 ? 1.0f - tx : tx) * (dy == 0 ? 1.0f - ty : ty)) *
               envmap_texel(src, level, c, size, ivec2(x0 + dx, y0 + dy));
    }
    return sum;
}

/// The source's direction for \p uv in mapping \p dst, rotated by \p rotation.
SHARED_FN vec3 envmap_remap_dir(int dst, mat3 rotation, vec2 uv) { return mul(rotation, envmap_uv_to_xyz(dst, uv)); }

/// Output pixel \p pixel of a remap to \p dst at \p size, filtered by a Gaussian from \p ss^2 reads.
/**
    We take equally weighted samples at envmap_gaussian_point()'s set around the pixel's center, spread by \p scale,
    and map each through the remap to a bilinear read of the finest level. \p scale is envmap_gaussian_scale(ss,
    sigma) for a Gaussian of sigma pixels; it is the same for every pixel, so the caller computes it once. At a sigma
    of half a pixel this matches envmap_ewa()'s filter, except that the reads' own blur adds to the Gaussian, so the
    result is slightly softer where the remap shrinks the source only a little. With one sample, this is the bilinear
    read at the pixel's center for any sigma.
*/
SHARED_FN EnvValue envmap_supersample(EnvSource src, int dst, mat3 rotation, ivec2 pixel, ivec2 size, int ss,
                                      float scale)
{
    ivec2 base = envmap_chart_size(src, 0);
    vec2  uv   = nearest_valid_envmap_uv(
        dst, vec2((float(pixel.x) + 0.5f) / float(size.x), (float(pixel.y) + 0.5f) / float(size.y)));
    EnvValue sum = EnvValue(0.0f);
    for (int sy = 0; sy < ss; ++sy)
        for (int sx = 0; sx < ss; ++sx)
        {
            vec3 d = envmap_moved_dir(dst, size, uv, scale * envmap_gaussian_point(sx, sy, ss));
            vec3 p = envmap_locate(src.mapping, mul(rotation, d));
            sum += envmap_bilinear(src, 0, int(p.z), base, vec2(p.x, p.y));
        }
    return sum / float(ss * ss);
}

/// The variance a bilinear read at \p level blurs by, in squared texels of level 0: the levels' own and bilinear's.
/**
    Each step down blurs by `spread` squared texels of the larger level, which are ratio^2l squared texels of level
    0, so the levels' blur is a geometric series. A bilinear read adds a tent of one texel, with variance 1/6.
*/
SHARED_FN float envmap_read_variance(EnvSource src, int level)
{
    float r2 = src.ratio * src.ratio, t2 = pow(r2, float(level));
    return src.spread * (t2 - 1.0f) / (r2 - 1.0f) + t2 / 6.0f;
}

/// A Gaussian of standard deviation \p sigma along \p dir through \p st, made of bilinear reads at \p level.
/**
    \p sigma is in texels of level 0, and \p dir is one such texel along the axis, in the chart's coordinates. A sigma
    of zero is the single read at \p st. A sigma no wider than a read's own blur uses three reads, at the center and
    one blur to either side, weighted to add exactly sigma^2. A wider sigma uses Gaussian-weighted reads out to three
    sigma, spaced at most twice the blur or sigma apart; beyond \p max_half reads to a side, we space them further
    apart instead.

    All three cases share one loop so that the read appears once in the code: the image shader's compiler inlines
    every call of envmap_bilinear(), and one call site per case made the shader take seconds to link.
*/
SHARED_FN EnvValue envmap_probe_line(EnvSource src, int level, int chart, vec2 st, vec2 dir, float sigma, int max_half)
{
    ivec2 size = envmap_chart_size(src, level);
    float own  = sqrt(envmap_read_variance(src, level));

    // the number of reads on each side of the center, their spacing, and the outer reads' weight in the three-read case
    int   half_n  = 0;
    float spacing = 0.0f, a = 0.0f;
    bool  three = sigma > 0.0f && sigma <= own;
    if (three)
    {
        half_n  = 1;
        spacing = own;
        a       = 0.5f * sigma * sigma / (own * own);
    }
    else if (sigma > 0.0f)
    {
        spacing = min(2.0f * own, sigma);
        half_n  = int(ceil(3.0f * sigma / spacing));
        if (half_n > max_half)
        {
            half_n  = max_half;
            spacing = 3.0f * sigma / float(half_n);
        }
    }

    EnvValue sum   = EnvValue(0.0f);
    float    total = 0.0f;
    for (int i = -half_n; i <= half_n; ++i)
    {
        float t = float(i) * spacing;
        float w = three ? (i == 0 ? 1.0f - 2.0f * a : a) : half_n == 0 ? 1.0f : exp(-0.5f * t * t / (sigma * sigma));
        sum += w * envmap_bilinear(src, level, chart, size, st + t * dir);
        total += w;
    }
    // the three reads' weights sum to one already
    return three ? sum : sum / total;
}

/// The output pixel's step along \p h, as a step across \p chart from \p st, measured half a pixel from \p uv.
/**
    We measure over half a pixel and double it, on whichever side is shorter, so that a seam on one side (the
    lat-long wrap, a disc's rim, the equal-area fold) does not inflate it; half a pixel cannot span seams on both
    sides.
*/
SHARED_FN vec2 envmap_pixel_step(int mapping, int chart, int dst, mat3 rotation, vec2 uv, vec2 h, vec2 st)
{
    vec2 fwd = envmap_chart_point(mapping, chart, envmap_remap_dir(dst, rotation, uv + h)) - st;
    vec2 bwd = st - envmap_chart_point(mapping, chart, envmap_remap_dir(dst, rotation, uv - h));
    return 2.0f * (dot(fwd, fwd) <= dot(bwd, bwd) ? fwd : bwd);
}

/// Output pixel \p pixel of a remap to \p dst at \p size, filtered over the part of the source it covers.
/**
    The filter is a Gaussian of half a pixel mapped into the source by the remap's local Jacobian: an ellipse whose
    covariance is a quarter of the sum of the outer products of the pixel's two steps. We widen its minor axis to at
    least 1/max_aniso of the major axis, which bounds the number of reads.

    A read at a mip level is already blurred by that level's variance (envmap_read_variance()). We blend the two
    levels on either side of the minor axis's variance with the weight that matches it exactly. At each level, a line
    of reads along the major axis adds the remaining variance, so the blend also matches the major axis's variance.
*/
SHARED_FN EnvValue envmap_ewa(EnvSource src, int dst, mat3 rotation, ivec2 pixel, ivec2 size, int max_aniso)
{
    vec2  uv    = nearest_valid_envmap_uv(dst, vec2((float(pixel.x) + 0.5f) / float(size.x),
                                                    (float(pixel.y) + 0.5f) / float(size.y)));
    vec3  c     = envmap_locate(src.mapping, envmap_remap_dir(dst, rotation, uv));
    int   chart = int(c.z);
    vec2  st    = vec2(c.x, c.y);
    ivec2 base  = envmap_chart_size(src, 0);
    vec2  res   = vec2(float(base.x), float(base.y));

    vec2 a = envmap_pixel_step(src.mapping, chart, dst, rotation, uv, vec2(0.5f / float(size.x), 0.0f), st) * res;
    vec2 b = envmap_pixel_step(src.mapping, chart, dst, rotation, uv, vec2(0.0f, 0.5f / float(size.y)), st) * res;

    // the covariance, and its eigenvalues and major axis
    float sxx = 0.25f * (a.x * a.x + b.x * b.x), syy = 0.25f * (a.y * a.y + b.y * b.y);
    float sxy = 0.25f * (a.x * a.y + b.x * b.y);
    float m = 0.5f * (sxx + syy), d = sqrt(max(0.0f, 0.25f * (sxx - syy) * (sxx - syy) + sxy * sxy));
    float major = m + d, minor = max(0.0f, m - d);

    vec2 axis = abs(sxy) > 1e-12f * major ? normalize(vec2(major - syy, sxy))
                : sxx >= syy             ? vec2(1.0f, 0.0f)
                                         : vec2(0.0f, 1.0f);
    int  aniso = max(1, max_aniso);

    // A pixel that maps to a single point keeps these initial values, so the loop below makes one read at the finest
    // level; the level's logarithm would be infinite.
    int   lo = 0, hi = 0;
    float w = 0.0f, g_lo = 0.0f, g_hi = 0.0f;
    if (major > 0.0f)
    {
        minor = max(minor, major / float(aniso * aniso));

        // the coarsest level whose reads blur no more than the minor axis's variance, blended with the next level for
        // the rest; envmap_read_variance() is (k + 1/6) t2 - k with t2 = ratio^2l, which we solve for l
        float r2 = src.ratio * src.ratio, k = src.spread / (r2 - 1.0f);
        lo         = clamp(int(floor(log((minor + k) / (k + 1.0f / 6.0f)) / log(r2) + 1e-4f)), 0, src.levels - 1);
        hi         = min(lo + 1, src.levels - 1);
        float b_lo = envmap_read_variance(src, lo), b_hi = envmap_read_variance(src, hi);
        w = hi > lo ? clamp((minor - b_lo) / (b_hi - b_lo), 0.0f, 1.0f) : 0.0f;

        // the variance a line of reads along the major axis adds at each level, with the finer level compensating
        // for any overshoot at the coarser one
        g_hi = max(0.0f, major - b_hi);
        g_lo = w < 1.0f ? max(0.0f, (major - w * (b_hi + g_hi)) / (1.0f - w) - b_lo) : 0.0f;
    }

    // both levels in one loop, which reads the finer one only where w < 1 and the coarser only where w > 0, so that
    // envmap_probe_line(), and every read within it, appears once in the code (see there)
    vec2     dir    = axis / res;
    EnvValue result = EnvValue(0.0f);
    for (int i = w < 1.0f ? 0 : 1; i < (w > 0.0f ? 2 : 1); ++i)
    {
        bool fine = i == 0;
        result += (fine ? 1.0f - w : w) *
                  envmap_probe_line(src, fine ? lo : hi, chart, st, dir, sqrt(fine ? g_lo : g_hi), 3 * aniso);
    }
    return result;
}

SHARED_END

#endif // HDRVIEW_SHARED_ENVMAP_SAMPLE_H
