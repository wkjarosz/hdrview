//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "annotations.h"
#include "array2d.h"
#include "box.h"
#include "edit/command.h"
#include "fwd.h"
#include "vector_overlay.h"

#include <functional>
#include <string>
#include <vector>

/// One font file's bytes, which a face takes glyphs from.
struct FontFile
{
    const unsigned char *data  = nullptr; ///< A TrueType or OpenType file, which outlives the call it is handed to
    int                  index = 0;       ///< Which font of a collection
};

/// The files a face name stands for: a glyph comes from the first that has it.
using FontLookup = std::function<std::vector<FontFile>(const std::string &face)>;

/// One coat of a drawing: how much of each pixel in a rectangle a color covers.
struct PaintCoat
{
    Box2i    box;      ///< In image coordinates
    Array2Df coverage; ///< Between 0 and 1, sized to box
    /// Straight, and as rasterize_vg() returns it sRGB encoded, as the drawing gave it.
    float4 color;
};

/// The coats \p commands lay down, in order, at one image pixel per unit, within \p clip.
/**
    The drawing program the viewport's overlay draws (draw_vector_overlay()), run into coverage: paths stroked
    and filled, antialiased over a pixel, and text set from \p fonts. \p scale is the screen pixels a size in them
    has per image pixel, so a stroke or a font measured on screen comes out the size it looks at that zoom. The
    commands the overlay refuses are left out here too, and an arc with them.
*/
std::vector<PaintCoat> rasterize_vg(const std::vector<VgCommand> &commands, float scale, const Box2i &clip,
                                    const FontLookup &fonts);

/// Lay the annotations \p which of \p ctx's image into the group it shows, and remove them; how many it laid.
/**
    One entry in the history, which puts both the pixels and the annotations back. Within the selection, in the
    image's own primaries, a gray group taking each color's luminance. An annotation that is hidden, or covers no
    pixel it may paint, stays as it is.
*/
int rasterize_annotations(const EditContext &ctx, const std::vector<int> &which, float scale,
                          const FontLookup &fonts);
