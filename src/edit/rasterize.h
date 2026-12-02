//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "box.h"
#include "edit/command.h"
#include "fwd.h"
#include "vector_overlay.h"

#include <functional>
#include <string>
#include <vector>

/// The bytes of one font file of a face.
struct FontFile
{
    const unsigned char *data  = nullptr; ///< A TrueType or OpenType file, which must outlive the call it is passed to
    int                  index = 0;       ///< Which font of a collection
};

/// The font files for a face name, in order; each glyph comes from the first file that contains it.
using FontLookup = std::function<std::vector<FontFile>(const std::string &face)>;

/// A coverage mask: one color, and how much of each pixel in a rectangle it covers.
struct CoverageMask
{
    Box2i    box;      ///< In image coordinates
    Array2Df coverage; ///< Between 0 and 1, sized to box
    /// The color with straight alpha; rasterize_vg() returns it sRGB encoded, as in the drawing.
    float4 color;
};

/// Rasterize \p commands into coverage masks, in drawing order, at one image pixel per unit and within \p clip.
/**
    Each fill, stroke and text gives one mask. \p commands are the drawing commands that the viewport overlay
    draws (draw_vector_overlay()). We stroke and fill paths with a one-pixel antialiased edge, and set text in
    \p fonts. \p scale is the number of screen pixels per image pixel, so a stroke width or font size given in
    screen pixels comes out the size it appears at that zoom. We skip the malformed commands that the overlay
    skips, and also Arc and ArcTo.
*/
std::vector<CoverageMask> rasterize_vg(const std::vector<VgCommand> &commands, float scale, const Box2i &clip,
                                       const FontLookup &fonts);

/// Paint the annotations \p which into the shown group of \p ctx's image, remove them, and return their count.
/**
    We record one undo entry, which restores both the pixels and the annotations. We paint only within the
    selection, in the image's own primaries, or as luminance in a gray group. A hidden annotation, or one that
    covers no pixel within the selection, stays in the list.
*/
int rasterize_annotations(const EditContext &ctx, const std::vector<int> &which, float scale,
                          const FontLookup &fonts);
