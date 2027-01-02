/** \file pipeline.h
    The steps the image shader applies to every pixel, compiled into the shader and into C++ from one source; see shim.h
    for the dialect.

    Colors here are premultiplied by alpha, as Image::finalize() stores them. Only the colormap lookup differs: the
    shader reads a texture and C++ calls Colormap::sample(), so tonemap() takes the color the caller looked up at
    colormap_coordinate().
*/

#ifndef HDRVIEW_SHARED_PIPELINE_H
#define HDRVIEW_SHARED_PIPELINE_H

#ifdef __cplusplus
#include "colorspace.h"
#include "constants.h"
#endif

SHARED_BEGIN

/// The color channels of an RGBA color.
SHARED_FN vec3 rgb_of(vec4 c) { return vec3(c.x, c.y, c.z); }

/// A color made opaque, undoing the premultiply if the file stored straight alpha.
/**
    In a premultiplied file, pixels with alpha 0 can carry real color, so we divide out only straight alpha.
*/
SHARED_FN vec4 isolate(vec4 rgba, bool straight_alpha)
{
    vec3 rgb = rgb_of(rgba);
    return vec4(straight_alpha ? rgb / max(k_small_alpha, rgba.w) : rgb, 1.0f);
}

/// The channels the viewer shows of one image, in sRGB/BT.709 primaries.
/**
    We apply this to each image before blending, so an isolated channel is unpremultiplied with its own file's alpha
    and the comparison blend modes receive unpremultiplied values. Channels_Y uses sRGB's luminance weights, since
    the colors are already in its primaries.
*/
SHARED_FN vec4 choose_channel(vec4 rgba, Channels_ channel, bool straight_alpha)
{
    switch (channel)
    {
    default:
    case Channels_RGBA: return rgba;
    case Channels_RGB: return isolate(rgba, straight_alpha);
    case Channels_Red: return isolate(vec4(rgba.x, rgba.x, rgba.x, rgba.w), straight_alpha);
    case Channels_Green: return isolate(vec4(rgba.y, rgba.y, rgba.y, rgba.w), straight_alpha);
    case Channels_Blue: return isolate(vec4(rgba.z, rgba.z, rgba.z, rgba.w), straight_alpha);
    case Channels_Alpha: return vec4(rgba.w, rgba.w, rgba.w, 1.0f);
    case Channels_Y: return vec4(vec3(RGB_to_Y(rgb_of(rgba), sRGB_Yw)), rgba.w);
    }
}

/// The current image composited with the reference under one of the comparison modes.
SHARED_FN vec4 blend(vec4 top, vec4 bottom, BlendMode mode)
{
    vec3  t     = rgb_of(top);
    vec3  b     = rgb_of(bottom);
    vec3  diff  = t - b;
    float alpha = top.w + bottom.w * (1.0f - top.w);
    switch (mode)
    {
    default:
    case BlendMode_Normal: return vec4(t + b * (1.0f - top.w), alpha);
    case BlendMode_Multiply: return vec4(t * b, alpha);
    case BlendMode_Divide: return vec4(t / b, alpha);
    case BlendMode_Add: return vec4(t + b, alpha);
    case BlendMode_Average: return 0.5f * (top + bottom);
    case BlendMode_Subtract: return vec4(diff, alpha);
    case BlendMode_Relative_Subtract: return vec4(diff / (b + vec3(0.01f)), alpha);
    case BlendMode_Difference: return vec4(abs(diff), alpha);
    case BlendMode_Relative_Difference: return vec4(abs(diff) / (b + vec3(0.01f)), alpha);
    }
}

/// The exposure step: \p gain is 2^exposure, and we scale the offset, a straight-color quantity, by alpha.
SHARED_FN vec4 expose(vec4 value, float gain, float offset)
{ return vec4(rgb_of(value) * gain + vec3(offset * value.w), value.w); }

/// The linear background color behind a transparent pixel, where \p pixel is its position in screen pixels.
/** \p mode is a BackgroundMode_, and \p custom is the color of BackgroundMode_Custom_Color. */
SHARED_FN vec3 background_at(int mode, vec3 custom, vec2 pixel)
{
    if (mode == BackgroundMode_Black)
        return vec3(0.0f);
    if (mode == BackgroundMode_White)
        return vec3(1.0f);
    if (mode == BackgroundMode_Custom_Color)
        return custom;
    bool first = floor_mod(int(floor(pixel.x / 8.0f)) + int(floor(pixel.y / 8.0f)), 2) == 0;
    if (mode == BackgroundMode_Dark_Checker)
        return vec3(sRGB_to_linear(first ? 0.1f : 0.2f));
    return vec3(sRGB_to_linear(first ? 0.5f : 0.55f));
}

/// The position of a color along the colormap of a colormap tonemap: 0 at its first color, 1 at its last.
SHARED_FN float colormap_coordinate(vec3 rgb, Tonemap_ mode, bool reverse)
{
    float avg = dot(rgb, vec3(1.0f / 3.0f));
    float t   = mode == Tonemap_PositiveNegative ? 0.5f * avg + 0.5f : avg;
    return reverse ? 1.0f - t : t;
}

/// The tonemap step, given the colormap's stored (sRGB-encoded) color at colormap_coordinate().
/**
    A colormap returns a straight color while the rest of the pipeline is premultiplied, so the two colormap modes
    premultiply it. The gamma mode works on values that are already premultiplied and ignores \p colormap_sRGB.
*/
SHARED_FN vec4 tonemap(vec4 color, Tonemap_ mode, float gamma, vec3 colormap_sRGB)
{
    if (mode == Tonemap_FalseColor || mode == Tonemap_PositiveNegative)
        return vec4(sRGB_to_linear(colormap_sRGB) * color.w, color.w);
    return vec4(linear_to_gamma(rgb_of(color), 1.0f / gamma), color.w);
}

/// Where the highlight rolloff leaves the identity, in stops above SDR white; see rolloff_stops().
/**
    The knee is ceiling - (peak - ceiling) / 2. BT.2390's EETF (now in BT.2408 Annex 5) puts it there, at 1.5 times the
    target less half the source peak in PQ, and it is the highest knee from which a Hermite with slope 1 stays monotone.
    In stops of SDR white instead of PQ, it lands within a tenth of a stop of the same place for the headrooms and peaks
    of real displays, without absolute luminance. Without a peak, or with one under the ceiling, there is nothing to
    roll off, and this returns a knee above any input.
*/
SHARED_FN float rolloff_knee(float ceiling, bool has_peak, float peak)
{
    if (!has_peak || peak <= ceiling)
        return 3.0e38f;
    return ceiling - 0.5f * (peak - ceiling);
}

/// The highlight rolloff's curve, BT.2390's EETF, from and to stops of display light above SDR white.
/**
    Stops below rolloff_knee() pass unchanged. Above it, a cubic Hermite leaves the knee at slope 1, without a kink,
    and maps \p peak exactly to \p ceiling with zero slope. Every output stays at or below the ceiling, even when no
    rolloff is needed, so the curve stays continuous as the peak crosses the ceiling.
*/
SHARED_FN float rolloff_stops(float stops, float ceiling, bool has_peak, float peak)
{
    float knee = rolloff_knee(ceiling, has_peak, peak);
    if (stops <= knee)
        return min(stops, ceiling);
    if (stops >= peak)
        return ceiling;
    float span = peak - knee;
    float t    = (stops - knee) / span;
    float t2   = t * t;
    float t3   = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * knee + (t3 - 2.0f * t2 + t) * span + (3.0f * t2 - 2.0f * t3) * ceiling;
}

/// A display-linear value through rolloff_stops(), returned bit for bit where the curve is the identity.
SHARED_FN float roll_off_value(float v, float ceiling, bool has_peak, float peak)
{
    if (v <= 0.0f)
        return v;
    float stops  = log2(v);
    float rolled = rolloff_stops(stops, ceiling, has_peak, peak);
    return rolled >= stops ? v : exp2(rolled);
}

/// The highlight rolloff of a tonemapped color, preserving hue by the fraction \p preserve_hue.
/**
    At \p preserve_hue 1 we pass the brightest channel through the curve and scale the others by the same ratio,
    which keeps hue and saturation. At 0 each channel goes through the curve independently, so bright channels are
    compressed more and saturated highlights shift toward white, as with a film shoulder. In between we mix the two
    results, as BT.2408 Annex 5 suggests for controlling desaturation; both keep every channel under the ceiling, so
    any mix does too. \p color is display-linear and premultiplied, so we apply the curve to the straight color. We
    roll off only the gamma tonemap, since a colormap's colors are a legend for the data.
*/
SHARED_FN vec4 roll_off(vec4 color, Tonemap_ mode, float preserve_hue, float ceiling, bool has_peak, float peak)
{
    if (mode != Tonemap_Gamma)
        return color;
    float a         = color.w > k_small_alpha ? color.w : 1.0f;
    vec3  straight  = rgb_of(color) / a;
    float brightest = max(straight.x, max(straight.y, straight.z));
    float rolled    = roll_off_value(brightest, ceiling, has_peak, peak);
    // if the brightest channel is below the knee, so is every other
    if (rolled == brightest)
        return color;
    vec3 together = straight * (rolled / brightest);
    vec3 each =
        vec3(roll_off_value(straight.x, ceiling, has_peak, peak), roll_off_value(straight.y, ceiling, has_peak, peak),
             roll_off_value(straight.z, ceiling, has_peak, peak));
    return vec4((each + (together - each) * preserve_hue) * a, color.w);
}

SHARED_END

#endif // HDRVIEW_SHARED_PIPELINE_H
