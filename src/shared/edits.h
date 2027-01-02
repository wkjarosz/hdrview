/** \file edits.h
    The point-wise edits, which map a pixel's samples to new values independently of its neighbors. The edit commands
    apply them and the image shader previews them. See shim.h for the dialect.

    An edit is an op, one of the EDIT_ constants below, with parameters in two vectors and two matrices. A
    per-sample op maps each of the subject's samples independently, given the sample's channel index; a color op
    maps a color group's four samples together. Both receive the samples as stored: premultiplied where alpha means
    transparency, and in the image's own primaries.

    The ops after the color ops read more than one pixel, so only the image shader's preview dispatches on them,
    with four extra integers. The edits themselves are shifted(), remapped_envmap(), the bump map's filter and
    irradiance_envmap(), whose parameters shader_edit() packs into these slots.

    tests/test_colorspace.cpp and tests/test_colour_reference.cpp check the color math against its inverses and
    colour-science's values.
*/

#ifndef HDRVIEW_SHARED_EDITS_H
#define HDRVIEW_SHARED_EDITS_H

#ifdef __cplusplus
#include "colorspace.h"
#include "constants.h"
#include "shim.h"
#endif

SHARED_BEGIN

// clang-format off
SHARED_CONST int EDIT_NONE                 = 0;

// per-sample ops
SHARED_CONST int EDIT_INVERT               = 1; ///< 1 - v
SHARED_CONST int EDIT_CLAMP                = 2; ///< v clamped to [0, 1]
SHARED_CONST int EDIT_EXPOSURE_GAMMA       = 3; ///< p0: scale, offset, 1/gamma
SHARED_CONST int EDIT_FILL_REPLACE         = 4; ///< p0: the color for each slot, indexed by slot % 4
SHARED_CONST int EDIT_FILL_BLEND           = 5; ///< p0: the color; p1.x: the alpha slot, or -1

// color ops
SHARED_CONST int EDIT_BRIGHTNESS_CONTRAST  = 6; ///< p0: slope, midpoint, bias, shape; p1.x: the CURVE_ mode
SHARED_CONST int EDIT_HUE_SATURATION       = 7; ///< p0.xz: hue turns, lightness; m0: saturation; p1.x: premultiplied
SHARED_CONST int EDIT_MATRIX               = 8; ///< m0: the matrix applied to the color
SHARED_CONST int EDIT_FLATTEN              = 9; ///< p0: the straight background composited under the color

/// The first color op: the ops before it map samples one at a time.
SHARED_CONST int EDIT_FIRST_COLOR          = EDIT_BRIGHTNESS_CONTRAST;

// ops that read more than one pixel, used only by the preview
SHARED_CONST int EDIT_SHIFT                = 10; ///< p0.xy: offset in samples; i0.x: sampler; i0.yz: border modes
SHARED_CONST int EDIT_REMAP                = 11; ///< p0: size, spread; m0: rotation; i0: src, dst, sampling, quality
SHARED_CONST int EDIT_BUMP_NORMAL          = 12; ///< p0.xy: bump_normal()'s scale; i0.xy: border modes
SHARED_CONST int EDIT_IRRADIANCE           = 13; ///< m0, m1, p0: coefficients; p1.xy: size; i0: mapping, slots shown
SHARED_CONST int EDIT_GRADIENT             = 14; ///< p0: start, end; m0: the two colors; m1: LMS to RGB; p1.xy: alpha slot, opacity; i0: type, ends, blend space
SHARED_CONST int EDIT_BRUSH                = 15; ///< p0: center, size, hardness; p1: see brush_sample(); m0[0]: color; i0: mode, clone offset
SHARED_CONST int EDIT_LINE                 = 16; ///< p0: start, end; p1: alpha slot, stroke, width, cap roundness; m0: fill, stroke

// How a brush changes the pixels it covers.
SHARED_CONST int BRUSH_PAINT               = 0; ///< Composite a color over them
SHARED_CONST int BRUSH_ERASE               = 1; ///< Make them transparent
SHARED_CONST int BRUSH_ERASE_ALPHA         = 2; ///< Reduce their alpha and keep the color
SHARED_CONST int BRUSH_CLONE               = 3; ///< Composite the pixels at an offset over them

// Gradient types, which differ in how they measure a position's progress from the start to the end.
SHARED_CONST int GRADIENT_LINEAR           = 0; ///< Along the line from start to end
SHARED_CONST int GRADIENT_RADIAL           = 1; ///< Outward from the start, reaching 1 at the end's distance
SHARED_CONST int GRADIENT_ANGLE            = 2; ///< Around the start, a full turn from the direction of the end

// How a gradient's factor changes between its ends, and continues past them.
SHARED_CONST int GRADIENT_CLAMP            = 0; ///< Linear between the ends, and constant past them
SHARED_CONST int GRADIENT_EXTEND           = 1; ///< Linear everywhere
SHARED_CONST int GRADIENT_EASE             = 2; ///< Perlin's smootherstep between the ends, and constant past them

// The CURVE_ mode of brightness/contrast, in p1.x; the L*a*b* modes take m0 to XYZ, m1 back, and the white in p1.yzw.
SHARED_CONST int CURVE_RGB                 = 0;
SHARED_CONST int CURVE_LIGHTNESS           = 1;
SHARED_CONST int CURVE_CHROMATICITY        = 2;

// The shape of the brightness/contrast curve in p0.w, plus SHAPE_CLIP to clip the result to [0, 1].
SHARED_CONST int SHAPE_RATIONAL            = 0;
SHARED_CONST int SHAPE_LINE                = 1;
SHARED_CONST int SHAPE_CLIP                = 2;
// clang-format on

//
// Brightness and contrast
//

/// A straight line through (\p midpoint, 0.5) with slope \p slope, extending past black and white.
/**
    Brightness moves the midpoint by b/2, and contrast sets the slope there, from horizontal at -1 (all gray)
    through the diagonal at 0 to vertical at 1 (black and white). The line may leave [0, 1], so an HDR sample keeps
    its relation to its neighbors instead of being clamped.
*/
SHARED_FN float brightness_contrast_linear(float v, float slope, float midpoint)
{ return (v - midpoint) * slope + 0.5f; }

/// Schlick's rational bias, which maps 0.5 to \p a and fixes 0 and 1, from Graphics Gems IV (1994).
SHARED_FN float bias_Schlick(float t, float a) { return t / (((1.0f / a) - 2.0f) * (1.0f - t) + 1.0f); }

/// Schlick's rational gain, an s-curve over [0, 1] of slope (1 - a) / a at its midpoint and a / (1 - a) at its ends.
/**
    Schlick gives it in "Fast Alternatives to Perlin's Bias and Gain Functions" (Graphics Gems IV, 1994); each half
    is bias_Schlick() of a doubled input. Unlike Perlin's power gain, its slope at the ends is finite and nonzero, so
    we can extend it linearly past them.
*/
SHARED_FN float gain_Schlick(float t, float a)
{ return t < 0.5f ? 0.5f * bias_Schlick(2.0f * t, a) : 1.0f - 0.5f * bias_Schlick(2.0f - 2.0f * t, a); }

/// Schlick's rational bias then gain, with slope \p slope where it crosses 0.5, extended past black and white.
/**
    The bias maps (1 - B) / 2, the line's midpoint for a brightness B = 2 bias - 1, to 0.5, with slope
    1 / (4 bias (1 - bias)) there. We divide \p slope by that for the gain, so the composite has slope \p slope at
    the midpoint. A gain's slope at its ends is the reciprocal of its slope at the middle, so raising the contrast
    flattens the ends as it steepens the middle. Each half of the curve is a hyperbola that levels off or reaches a
    pole past black and white, so there we continue with straight lines along the end slopes. The slope is then
    continuous everywhere, and an HDR sample keeps a share of its difference from its neighbors.
*/
SHARED_FN float brightness_contrast_rational(float v, float slope, float bias)
{
    float b = clamp(bias, 1e-6f, 1.0f - 1e-6f);
    float a = clamp(1.0f / (1.0f + slope * 4.0f * b * (1.0f - b)), 1e-6f, 1.0f - 1e-6f);
    // the slopes at the ends: the gain's, times the bias's there
    float g = a / (1.0f - a);
    if (v < 0.0f)
        return g * b / (1.0f - b) * v;
    if (v > 1.0f)
        return 1.0f + g * (1.0f - b) / b * (v - 1.0f);
    return gain_Schlick(bias_Schlick(v, b), a);
}

//
// CIE 1976 L*a*b*, designed so that equal steps look equally different. L* is lightness, 100 at the reference
// white, and a* and b* are the green-red and blue-yellow opponent axes. We give the white as XYZ with Y = 1, since
// L* is defined relative to it.
//

// The CIE's own values for the linear segment near black, not the rounded 0.008856 and 903.3.
SHARED_CONST float k_Lab_eps   = 216.0f / 24389.0f;
SHARED_CONST float k_Lab_kappa = 24389.0f / 27.0f;

// The range normalize_Lab() maps onto [0, 1]: for the opponent axes, the widest range of an eight-bit encoding
// instead of the tighter bounds of the sRGB gamut, so that real colors are not clipped.
SHARED_CONST vec3 k_Lab_min = vec3(0.0f, -128.0f, -128.0f);
SHARED_CONST vec3 k_Lab_max = vec3(100.0f, 128.0f, 128.0f);

/// The cube root with the CIE's linear segment near zero, which keeps the slope finite at black.
SHARED_FN float Lab_f(float t) { return t > k_Lab_eps ? pow(t, 1.0f / 3.0f) : (k_Lab_kappa * t + 16.0f) / 116.0f; }

/// Inverse of Lab_f().
SHARED_FN float Lab_f_inv(float t)
{
    float t3 = t * t * t;
    return t3 > k_Lab_eps ? t3 : (116.0f * t - 16.0f) / k_Lab_kappa;
}

/// L*a*b* of \p XYZ, relative to \p white.
SHARED_FN vec3 XYZ_to_Lab(vec3 XYZ, vec3 white)
{
    float fx = Lab_f(XYZ.x / white.x);
    float fy = Lab_f(XYZ.y / white.y);
    float fz = Lab_f(XYZ.z / white.z);
    return vec3(116.0f * fy - 16.0f, 500.0f * (fx - fy), 200.0f * (fy - fz));
}

/// Inverse of XYZ_to_Lab().
SHARED_FN vec3 Lab_to_XYZ(vec3 Lab, vec3 white)
{
    float fy = (Lab.x + 16.0f) / 116.0f;
    float fx = Lab.y / 500.0f + fy;
    float fz = fy - Lab.z / 200.0f;
    // Y has a closed form of its own: Lab_f_inv() tests the cube, while for Y the threshold is in L
    float yr = Lab.x > k_Lab_kappa * k_Lab_eps ? fy * fy * fy : Lab.x / k_Lab_kappa;
    return vec3(Lab_f_inv(fx) * white.x, yr * white.y, Lab_f_inv(fz) * white.z);
}

/// L*a*b* shifted and scaled into [0, 1]^3, the range brightness_contrast() works on.
SHARED_FN vec3 normalize_Lab(vec3 Lab) { return (Lab - k_Lab_min) / (k_Lab_max - k_Lab_min); }

/// Inverse of normalize_Lab().
SHARED_FN vec3 unnormalize_Lab(vec3 Lab) { return Lab * (k_Lab_max - k_Lab_min) + k_Lab_min; }

//
// Hue, saturation and lightness, with hue a turn in [0, 1)
//

/// The hue of \p rgb, whose largest component is \p mx and range \p C > 0, in turns around the hexcone, unwrapped.
SHARED_FN float hexcone_hue(vec3 rgb, float mx, float C)
{
    // the sextant of the largest component, plus the offset within it from the other two
    float h = rgb.x == mx ? (rgb.y - rgb.z) / C : rgb.y == mx ? (rgb.z - rgb.x) / C + 2.0f : (rgb.x - rgb.y) / C + 4.0f;
    return h / 6.0f;
}

/// The double hexcone's hue, saturation and lightness of \p rgb, extended to values outside [0, 1].
/**
    We adapt the sample code in Foley et al., Computer Graphics: Principles and Practice, second edition in C,
    592-596, to values outside [0, 1]. Lightness is the midpoint of the smallest and largest component, unclamped.
    We measure saturation from whichever end has left the unit range, directly instead of as a fraction, so that
    HSL_to_RGB() inverts this for colors brighter than white or darker than black.
*/
SHARED_FN vec3 RGB_to_HSL(vec3 rgb)
{
    float mn   = min(rgb.x, min(rgb.y, rgb.z));
    float mx   = max(rgb.x, max(rgb.y, rgb.z));
    float sum  = mn + mx;
    float diff = mx - mn;
    float L    = 0.5f * sum;

    // achromatic, so hue and saturation are undefined
    if (diff < 1e-6f)
        return vec3(0.0f, 0.0f, L);

    // the end of the range we measure saturation against switches at mid lightness
    float S;
    if (L <= 0.5f)
        S = mn < 0.0f ? 1.0f - mn : diff / sum;
    else
        S = mx > 1.0f ? mx : diff / (2.0f - sum);

    float H = hexcone_hue(rgb, mx, diff);
    if (H < 0.0f || H > 1.0f)
        H -= floor(H);

    return vec3(H, S, L);
}

/// One RGB component from the hexcone, given the two extremes \p x and \p y it lies between.
SHARED_FN float hue_to_RGB(float x, float y, float hue)
{
    float h = hue < 0.0f || hue > 1.0f ? hue - floor(hue) : hue;
    if (6.0f * h < 1.0f)
        return x + 6.0f * (y - x) * h;
    if (2.0f * h < 1.0f)
        return y;
    if (3.0f * h < 2.0f)
        return x + 6.0f * (y - x) * (2.0f / 3.0f - h);
    return x;
}

/// Inverse of RGB_to_HSL().
SHARED_FN vec3 HSL_to_RGB(vec3 hsl)
{
    float H = hsl.x, S = hsl.y, L = hsl.z;

    // achromatic, so we ignore the hue
    if (S <= 0.0f)
        return vec3(L, L, L);

    // the extremes of the three components, inverting RGB_to_HSL()'s choice of which end it measured saturation
    // against
    float y = L < 0.5f ? (S > 1.0f ? 2.0f * L + S - 1.0f : L + L * S) : (S > 1.0f ? S : L + S - L * S);
    float x = 2.0f * L - y;

    return vec3(hue_to_RGB(x, y, H + 1.0f / 3.0f), hue_to_RGB(x, y, H), hue_to_RGB(x, y, H - 1.0f / 3.0f));
}

/// \p rgb with its hue rotated by \p turns around the hexcone, keeping its smallest and largest components.
/**
    Only the middle component's position between those two changes, so the hue wheel shifts by the rotation, and a
    color of any brightness, above white or below black, keeps its range. Scaling a color by a positive factor
    scales the result by the same factor, so the rotation commutes with premultiplied alpha. A rotation of 0 returns
    the color exactly.
*/
SHARED_FN vec3 rotate_hue(vec3 rgb, float turns)
{
    float mn = min(rgb.x, min(rgb.y, rgb.z));
    float mx = max(rgb.x, max(rgb.y, rgb.z));
    float C  = mx - mn;
    // a gray has no hue to rotate
    if (turns == 0.0f || C <= 0.0f)
        return rgb;

    float H = hexcone_hue(rgb, mx, C) + turns;

    // the hexcone's pure hue at H, in [0, 1], rescaled to the color's own range
    vec3 hue = vec3(hue_to_RGB(0.0f, 1.0f, H + 1.0f / 3.0f), hue_to_RGB(0.0f, 1.0f, H),
                    hue_to_RGB(0.0f, 1.0f, H - 1.0f / 3.0f));
    return vec3(mn, mn, mn) + hue * C;
}

//
// The edits
//

/// The brightness/contrast curve that \p p0 describes, applied to \p v.
SHARED_FN float brightness_contrast(float v, vec4 p0)
{
    int   shape = int(p0.w);
    bool  clip  = shape >= SHAPE_CLIP;
    float y     = (clip ? shape - SHAPE_CLIP : shape) == SHAPE_LINE ? brightness_contrast_linear(v, p0.x, p0.y)
                                                                    : brightness_contrast_rational(v, p0.x, p0.z);
    return clip ? clamp(y, 0.0f, 1.0f) : y;
}

/// Sample \p v of the subject's channel \p slot, as the per-sample op \p op maps it.
SHARED_FN float edit_sample(int op, float v, int slot, vec4 p0, vec4 p1)
{
    if (op == EDIT_INVERT)
        return 1.0f - v;
    // max() first, which maps NaN to 0 in C++
    if (op == EDIT_CLAMP)
        return min(1.0f, max(0.0f, v));
    // signed: a negative sample is meaningful in an HDR image, and the power is mirrored through the origin
    if (op == EDIT_EXPOSURE_GAMMA)
        return spow(p0.x * v + p0.y, p0.z);
    if (op == EDIT_FILL_REPLACE)
        return p0[slot % 4];
    // source-over, the same expression for color and alpha in premultiplied storage
    if (op == EDIT_FILL_BLEND)
        return p0.w * (slot == int(p1.x) ? 1.0f : p0[slot % 4]) + (1.0f - p0.w) * v;
    return v;
}

/// A color group's samples \p c, as the color op \p op maps them; only Flatten changes alpha.
SHARED_FN vec4 edit_color(int op, vec4 c, vec4 p0, vec4 p1, mat3 m0, mat3 m1)
{
    vec3 rgb = vec3(c.x, c.y, c.z);
    if (op == EDIT_BRIGHTNESS_CONTRAST)
    {
        int curve = int(p1.x);
        if (curve == CURVE_RGB)
            return vec4(brightness_contrast(c.x, p0), brightness_contrast(c.y, p0), brightness_contrast(c.z, p0), c.w);

        // through the image's own primaries, since L*a*b* is defined from XYZ
        vec3 white = vec3(p1.y, p1.z, p1.w);
        vec3 lab   = normalize_Lab(XYZ_to_Lab(mul(m0, rgb), white));
        if (curve == CURVE_LIGHTNESS)
            lab = vec3(brightness_contrast(lab.x, p0), lab.y, lab.z);
        else
            lab = vec3(lab.x, brightness_contrast(lab.y, p0), brightness_contrast(lab.z, p0));
        vec3 back = mul(m1, Lab_to_XYZ(unnormalize_Lab(lab), white));
        return vec4(back.x, back.y, back.z, c.w);
    }
    // We rotate the hue around the hexcone, apply the saturation matrix m0, then mix toward black or toward the
    // brighter of white and the color's own peak, measured on the straight color when premultiplied.
    if (op == EDIT_HUE_SATURATION)
    {
        vec3  mapped = mul(m0, rotate_hue(rgb, p0.x));
        float l      = p0.z;
        if (l < 0.0f)
            mapped = mapped * (1.0f + l);
        else if (l > 0.0f)
        {
            float a     = p1.x != 0.0f ? c.w : 1.0f;
            float peak  = max(mapped.x, max(mapped.y, mapped.z));
            float level = a * max(1.0f, a > k_small_alpha ? peak / a : 0.0f);
            mapped      = mapped + (vec3(level, level, level) - mapped) * l;
        }
        return vec4(mapped.x, mapped.y, mapped.z, c.w);
    }
    // this works on premultiplied colors, since scaling by alpha commutes with a matrix
    if (op == EDIT_MATRIX)
    {
        vec3 mapped = mul(m0, rgb);
        return vec4(mapped.x, mapped.y, mapped.z, c.w);
    }
    // the samples are premultiplied, so "over" is an addition rather than a lerp
    if (op == EDIT_FLATTEN)
    {
        float under = p0.w * (1.0f - c.w);
        return vec4(c.x + p0.x * under, c.y + p0.y * under, c.z + p0.z * under, c.w + under);
    }
    return c;
}

//
// Gradients
//

/// The position of \p pixel along the gradient from \p start to \p end.
/**
    The factor is 0 at the start and 1 at the end. \p ends is one of GRADIENT_CLAMP, GRADIENT_EXTEND and GRADIENT_EASE.
*/
SHARED_FN float gradient_factor(int type, int ends, vec2 start, vec2 end, vec2 pixel)
{
    vec2  start_to_end   = end - start;
    vec2  start_to_pixel = pixel - start;
    float inv_d2         = 1.0f / dot(start_to_end, start_to_end);

    float factor;
    if (type == GRADIENT_LINEAR)
        factor = dot(start_to_pixel, start_to_end) * inv_d2;
    else if (type == GRADIENT_RADIAL)
        factor = sqrt(dot(start_to_pixel, start_to_pixel) * inv_d2);
    else
    {
        float turns =
            (atan2(start_to_end.y, start_to_end.x) - atan2(start_to_pixel.y, start_to_pixel.x)) / 6.283185307f;
        factor = turns - floor(turns);

        // The factor jumps from 1 to 0 across the ray through the end. To antialias this edge, we ramp linearly
        // within half a pixel of the ray, between the factors at that distance on either side.
        float inv_d  = sqrt(inv_d2);
        float along  = dot(start_to_pixel, start_to_end) * inv_d;
        float across = (start_to_end.x * start_to_pixel.y - start_to_end.y * start_to_pixel.x) * inv_d;
        if (along > 0.0f && abs(across) < 0.5f)
        {
            float edge = atan2(0.5f, along) / 6.283185307f;
            factor     = edge + (1.0f - 2.0f * edge) * (across + 0.5f);
        }
    }

    if (ends != GRADIENT_EXTEND)
        factor = clamp(factor, 0.0f, 1.0f);
    return ends == GRADIENT_EASE ? factor * factor * factor * (factor * (factor * 6.0f - 15.0f) + 10.0f) : factor;
}

/// The color at \p factor along a gradient, for EDIT_FILL_BLEND to composite over the samples.
/**
    We interpolate from \p from to \p to, both straight and in the BLEND_ space \p space, and convert the result to
    linear with from_blend_space(). \p opacity scales its alpha.
*/
SHARED_FN vec4 gradient_color(float factor, vec4 from, vec4 to, int space, mat3 LMS_to_RGB, float opacity)
{
    vec4 c = from_blend_space(from + (to - from) * factor, space, LMS_to_RGB);
    return vec4(c.x, c.y, c.z, c.w * opacity);
}

//
// Brushes
//

/// The opacity of a brush at \p offset, in pixels, from its center.
/**
    The brush is an ellipse with semi-axes \p size and \p roundness times \p size, rotated by \p angle radians. It
    is opaque out to \p hardness times its radius, then fades to zero one pixel past its edge.
*/
SHARED_FN float brush_opacity(vec2 offset, float size, float hardness, float roundness, float angle)
{
    float c     = cos(angle);
    float s     = sin(angle);
    vec2  uv    = vec2(offset.x * c + offset.y * s, (offset.y * c - offset.x * s) / roundness);
    float start = hardness * size;
    float fade  = cos(1.5707963f * clamp((length(uv) - start) / (size + 1.0f - start), 0.0f, 1.0f));
    return fade * fade;
}

/// Sample \p v of the subject's channel \p slot, with a brush of mode \p mode covering it by \p a.
/**
    BRUSH_PAINT composites \p color, with straight alpha, as EDIT_FILL_BLEND does; \p alpha_slot is that op's p1.x.
    EDIT_BRUSH packs p1 as the alpha slot, the brush's opacity, its roundness and its angle. BRUSH_CLONE reads other
    pixels, so the caller blends them in.
*/
SHARED_FN float brush_sample(int mode, float v, int slot, float a, vec4 color, float alpha_slot)
{
    if (mode == BRUSH_ERASE)
        return v * (1.0f - a);
    if (mode == BRUSH_ERASE_ALPHA)
        return slot == int(alpha_slot) ? v * (1.0f - a) : v;
    return edit_sample(EDIT_FILL_BLEND, v, slot, vec4(color.x, color.y, color.z, color.w * a),
                       vec4(alpha_slot, 0.0f, 0.0f, 0.0f));
}

//
// Lines
//

/// The coverage, between 0 and 1, of the pixel centered at \p p by a line \p width pixels wide from \p a to \p b.
/**
    The line is a rounded rectangle with a one-pixel antialiased edge. \p roundness varies the ends from square at
    0, where the line stops at \p a and \p b, to round at 1, where the line covers the pixels within half its width
    of the segment. As the corners round, the ends extend further. \p grow widens the line by that amount on all
    sides, as for a stroke around it. A line with \p a equal to \p b is a dot.
*/
SHARED_FN float line_coverage(vec2 a, vec2 b, float width, float grow, float roundness, vec2 p)
{
    vec2  d      = b - a;
    float len    = length(d);
    float half_w = 0.5f * width + grow;
    vec2  a_to_p = p - a;
    if (len == 0.0f)
        return clamp(half_w - length(a_to_p) + 0.5f, 0.0f, 1.0f);

    vec2  u      = d / len;
    float along  = abs(dot(a_to_p, u) - 0.5f * len);
    float across = abs(a_to_p.x * u.y - a_to_p.y * u.x);
    // A square end extends half a pixel past the endpoint, so the endpoint's pixel is fully covered. A round end
    // extends half the width.
    float past   = 0.5f + grow + (half_w - 0.5f - grow) * roundness;
    float radius = half_w * roundness;
    // the distance outside a rectangle whose corners are rounded by that radius
    float qx      = along - (0.5f * len + past - radius);
    float qy      = across - (half_w - radius);
    float mx      = max(qx, 0.0f);
    float my      = max(qy, 0.0f);
    float outside = sqrt(mx * mx + my * my) + min(max(qx, qy), 0.0f) - radius;
    return clamp(0.5f - outside, 0.0f, 1.0f);
}

/// The coverage of the pixel centered at \p p by a line's stroke and by its fill, in that order.
/**
    The stroke is the line grown by \p stroke on all sides. Returns a stroke coverage of 0 when \p stroke is 0, because
    line_coverage() of the line grown by 0 equals the fill's coverage.
*/
SHARED_FN vec2 line_coverages(vec2 a, vec2 b, float width, float stroke, float roundness, vec2 p)
{
    return vec2(stroke > 0.0f ? line_coverage(a, b, width, stroke, roundness, p) : 0.0f,
                line_coverage(a, b, width, 0.0f, roundness, p));
}

/// Sample \p v of the subject's channel \p slot, with a line's stroke and then its fill composited over it.
/**
    \p stroke_cover and \p fill_cover are the coverages from line_coverages(). The colors have straight alpha, and we
    composite them as EDIT_FILL_BLEND does; \p alpha_slot is that op's p1.x.
*/
SHARED_FN float line_sample(float v, int slot, float stroke_cover, float fill_cover, vec4 stroke, vec4 fill,
                            float alpha_slot)
{
    return brush_sample(BRUSH_PAINT, brush_sample(BRUSH_PAINT, v, slot, stroke_cover, stroke, alpha_slot), slot,
                        fill_cover, fill, alpha_slot);
}

//
// Bump to normal map
//

/// The normal of a height field at a sample, from its height \p h there and at the next sample across and down.
/**
    The surface z = h(x, y) has normal (-dh/dx, -dh/dy, 1) with y up, and the image's y runs down, so with green
    pointing up the slope down the image keeps its sign. \p scale scales the slopes across and down, its second negated
    for green pointing down. Returns the normal encoded in [0, 1], where flat is (0.5, 0.5, 1).
*/
SHARED_FN vec3 bump_normal(float h, float h_across, float h_down, vec2 scale)
{ return normalize(vec3(-scale.x * (h_across - h), scale.y * (h_down - h), 1.0f)) * 0.5f + 0.5f; }

SHARED_END

#endif // HDRVIEW_SHARED_EDITS_H
