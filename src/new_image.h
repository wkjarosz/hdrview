/** \file new_image.h
    \author Wojciech Jarosz
*/

#pragma once

#include "box.h"
#include "colorspace.h"
#include "fwd.h"

#include <array>
#include <memory>
#include <string>

class Texture;

/// The channels of a new image.
using NewImageChannels = int;
enum NewImageChannels_ : NewImageChannels
{
    NewImageChannels_Gray = 0,
    NewImageChannels_RGB,
    NewImageChannels_RGBA
};

/// How we compute a new image's pixels.
using NewImagePattern = int;
enum NewImagePattern_ : NewImagePattern
{
    NewImagePattern_Solid = 0, ///< the same color everywhere
    NewImagePattern_Gradient,  ///< a bilinear blend of four corner colors
    NewImagePattern_Dither     ///< HDRView's dither matrix, tiled
};

/// The space in which we blend the colors of a gradient.
using BlendSpace = int;
enum BlendSpace_ : BlendSpace
{
    BlendSpace_Linear = 0, ///< linear light
    BlendSpace_sRGB,       ///< values encoded with the sRGB transfer function
    BlendSpace_Perceptual, ///< Oklab, with its lightness replaced by Oklab_L_to_Lr()
    BlendSpace_Log,        ///< the logarithm of each channel, for steps of equal exposure
    BlendSpace_COUNT
};

/// A description of an image to create.
/**
    The colors are linear and not premultiplied, in the primaries `gamut`. A gray image stores their luminance, and only
    an RGBA image stores their alpha.
*/
struct NewImage
{
    int2             size{1920, 1080};
    NewImageChannels channels = NewImageChannels_RGBA;
    Chromaticities   gamut;
    std::string      name    = "Untitled";
    NewImagePattern  pattern = NewImagePattern_Solid;

    float4 color{1.f}; ///< The color of NewImagePattern_Solid

    // for NewImagePattern_Gradient
    std::array<float4, 4> corners          = {}; ///< Top left, top right, bottom left and bottom right
    std::array<float, 4>  corner_exposures = {}; ///< In stops; we multiply each corner's color by 2^exposure
    BlendSpace            blend_space      = BlendSpace_Linear;
    int   levels = 1;   ///< Number of levels between 0 and 1 to round each channel to, or 1 for no rounding
    float dither = 1.f; ///< Amount of dither to add before rounding

    // for NewImagePattern_Dither
    bool  tent = false;    ///< Use a tent distribution instead of a uniform one
    Box1f range{0.f, 1.f}; ///< The smallest and largest value of the pattern
};

/// Create the image that \p desc describes, or throw if HDRView does not support its size.
ImagePtr make_new_image(const NewImage &desc);

/// Set the corners of \p desc to a gradient from \p start to \p end across the whole image, in its blend space.
/**
    \p degrees is the direction, counterclockwise from left to right. The two colors are at opposite corners, or at
    opposite edges if the direction is horizontal or vertical, and the other corners are blends of them.
*/
void set_linear_gradient(NewImage &desc, const float4 &start, const float4 &end, float degrees);

/// The "New image..." dialog, which adds an image beside the current one.
class NewImageDialog
{
public:
    NewImageDialog();
    ~NewImageDialog();

    void draw(bool &open);

private:
    /// A color whose values may exceed 1, as the color picker edits it.
    struct ExposedColor
    {
        float4 color{1.f};
        float  exposure = 0.f; ///< In stops

        float4 value() const;
    };

    float4 shown(const float4 &color, float exposure) const;
    bool   swatch(const char *name, float4 &color, float &exposure) const;
    void   draw_custom_color();
    void   draw_gradient();
    void   draw_preview(const float2 &largest, bool fixed_height);
    void   draw_dither_pattern();

    NewImage     m_desc;
    int          m_fill = 0;              ///< A Fill_
    float3x3     m_to_sRGB{la::identity}; ///< From the new image's primaries to linear sRGB
    float4       m_custom{1.f};
    ExposedColor m_custom_picker; ///< The color picker's version of m_custom

    bool         m_linear = true; ///< Whether the gradient is linear, instead of having four corner colors
    bool         m_has_gradient = false; ///< Whether m_start and m_end are set; we start from the paint colors
    ExposedColor m_start, m_end;
    float        m_degrees = 0.f;

    std::unique_ptr<Texture> m_preview;
    NewImage                 m_previewed; ///< What m_preview shows
};
