//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"
#include "json.h"

#include <cstdint>
#include <vector>

/// A grid of square texels over CIE 1931 xy, aligned to the lattice of texels from xy (0, 0).
/**
    Every grid shares that lattice, so the texels of different grids coincide. We use two grids: the chromaticity
    diagram's background, fitted to the spectral locus, and the image's chromaticity density, which extends past the
    locus to the image's primaries. Each grid covers its content plus one texel on each side, so bilinear filtering
    fades out the content's edge within the drawn texture instead of cutting it off at the texture's border.

    Texel (0, 0) holds the lowest x and y; rows run toward increasing y.
*/
struct ChromaticityGrid
{
    /// Width and height of a texel in xy.
    /**
        A finer grid shows the density in more detail, at the cost of more texels and fewer pixels counted in each.
    */
    static constexpr float texel = 1.f / 256.f;

    int2 first{0}; ///< Where texel (0, 0) lies on the lattice
    int2 size{0};  ///< Texels across and down

    /// The xy at the outer corner of texel (0, 0).
    float2 min() const { return float2(first) * texel; }
    /// The xy at the outer corner of texel (size - 1).
    float2 max() const { return float2(first + size) * texel; }

    /// The smallest grid holding every xy from \p lo to \p hi, with a texel to spare on each side.
    static ChromaticityGrid covering(float2 lo, float2 hi);

    /// The texel containing \p xy, which is outside the grid when \p xy is.
    /**
        We clamp to one texel past each edge before converting, since a pixel with a tiny luminance can have a
        chromaticity too far out for an int.
    */
    int2 texel_of(float2 xy) const
    {
        return int2(la::clamp(la::floor((xy - min()) / texel), float2{-1.f}, float2(size)));
    }

    /// The xy at the center of texel \p t.
    float2 center(int2 t) const { return min() + (float2(t) + 0.5f) * texel; }

    bool contains(int2 t) const { return t.x >= 0 && t.y >= 0 && t.x < size.x && t.y < size.y; }

    /// Whether the center of texel \p t lies inside spectral_locus().
    bool in_locus(int2 t) const;
};

/// Which overlays the chromaticity diagram shows, and how; saved with the app's settings.
struct ChromaticityOverlays
{
    /// Whether the density is shown by default: not in the web build, where each count delays a frame.
#ifdef __EMSCRIPTEN__
    static constexpr bool density_by_default = false;
#else
    static constexpr bool density_by_default = true;
#endif

    bool  density         = density_by_default; ///< The image's chromaticity density, with rare colors faded
    bool  image_gamut     = true;               ///< The image's primaries and white point, which can be dragged
    bool  display_gamut   = true;               ///< The primaries of the colors the display shows
    bool  wavelengths     = true;               ///< Wavelength ticks along the spectral locus
    bool  daylight        = true;               ///< The daylight locus, with ticks at correlated color temperatures
    bool  hovered         = true;               ///< The chromaticity of the pixel under the cursor
    float density_opacity = 0.7f;               ///< How strongly the density shows, within the locus and beyond it

    /// The overlays as the app's settings store them.
    json to_json() const;
    /// Read the settings in \p j; a missing key, or a value of the wrong type, leaves that setting unchanged.
    void from_json(const json &j);
};

/// One overlay's checkbox: its label, the key the settings store it under, and the flag it toggles.
struct ChromaticityOverlay
{
    const char *label;
    const char *key;
    bool ChromaticityOverlays::*flag;
};

/// Every overlay, in the order the checkboxes show.
inline constexpr ChromaticityOverlay k_chromaticity_overlays[] = {
    {"Pixel density", "pixel density", &ChromaticityOverlays::density},
    {"Image gamut", "image gamut", &ChromaticityOverlays::image_gamut},
    {"Display gamut", "display gamut", &ChromaticityOverlays::display_gamut},
    {"Wavelengths", "wavelengths", &ChromaticityOverlays::wavelengths},
    {"Daylight locus", "daylight locus", &ChromaticityOverlays::daylight},
    {"Hovered pixel", "hovered pixel", &ChromaticityOverlays::hovered}};

/// The chromaticity diagram's overlays, shared by every image's diagram and saved with the app's settings.
ChromaticityOverlays &chromaticity_overlays();

/// The grid over spectral_locus(), on which the chromaticity diagram's background is drawn.
const ChromaticityGrid &chromaticity_grid();

/// The grid over spectral_locus() and the gamut of \p M_RGB_to_XYZ, on which an image's chromaticities are counted.
/**
    A pixel with no negative component lies within the triangle of the primaries whenever the white point does, so
    the grid contains every such pixel of any gamut, imaginary primaries included. We limit it to xy in
    [-0.5, 1.5], so that a degenerate gamut cannot make it huge, and count the pixels beyond as outside.
*/
ChromaticityGrid chromaticity_grid(const float3x3 &M_RGB_to_XYZ);

/// The CIE 1931 spectral locus from 380 to 700 nm, as an xy polygon closed by the line of purples.
const std::vector<float2> &spectral_locus();

/// Whether \p xy lies inside spectral_locus(), the region of physically realizable chromaticities.
bool inside_spectral_locus(float2 xy);
