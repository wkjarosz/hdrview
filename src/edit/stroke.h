//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "box.h"
#include "edit/brush.h"
#include "edit/command.h"
#include "fwd.h"

#include <memory>
#include <string>
#include <vector>

/// How a stroke changes the pixels the brush covers.
using PaintMode = int;
enum PaintMode_ : PaintMode
{
    PaintMode_Paint = 0,  ///< Composite StrokeSettings::color over the pixels
    PaintMode_Erase,      ///< Make pixels transparent
    PaintMode_EraseAlpha, ///< Reduce the alpha and keep the color
    PaintMode_Clone,      ///< Paint with pixels from another part of the image
    PaintMode_COUNT
};

/// The settings of one stroke, fixed from its first stamp to its last.
struct StrokeSettings
{
    PaintMode mode = PaintMode_Paint;
    /// The color for PaintMode_Paint, in the image's own values, with straight alpha.
    float4 color{0.f, 0.f, 0.f, 1.f};
    float  opacity = 1.f; ///< between 0 and 1: the most a stroke covers, however often it crosses itself
    /// The offset PaintMode_Clone reads from, relative to the pixel it writes.
    int2 clone_offset{0};
    bool smoothing = true; ///< Whether to connect the mouse positions with a smooth curve, not line segments
};

/// One stroke of a brush tool, from mouse press to release, recorded as one undo entry.
/**
    The stroke stores a coverage value for each pixel. The image shows each pixel as it was when the stroke began,
    with the paint composited over it by that coverage. Each stamp adds to the coverage, so that one pass of the
    brush over a pixel adds up to the brush's flow, and the opacity caps the coverage of the whole stroke. We store
    the original pixels and the coverage in 64 by 64 tiles, created when a stamp first reaches them. Undo restores
    the original pixels from these tiles.

    add_point() only records where the brush stamps. flush() rasterizes those stamps on worker threads, one tile
    per task, and then uploads the tiles from the calling thread. The upload calls the graphics API, so flush() must
    run on the main thread. Between the first stamp and end(), only the stroke may write to the image. We pause the
    image's statistics for that time (Image::stats_paused) and compute them when the stroke ends.
*/
class PaintStroke
{
public:
    /// Begin a stroke over the visible channel group of \p ctx's image, bounded by its selection, at \p pixel.
    /**
        \p name is the name of the undo entry in the Edit menu. We copy the brush and settings, so changes to the
        tool's settings mid-stroke do not affect the stroke.
    */
    PaintStroke(const EditContext &ctx, const Brush &brush, const StrokeSettings &settings, std::string name,
                int2 pixel);
    ~PaintStroke();

    PaintStroke(const PaintStroke &)            = delete;
    PaintStroke &operator=(const PaintStroke &) = delete;

    const ImagePtr &image() const { return m_ctx.image; }

    /// Continue the stroke to \p pixel, in image coordinates.
    void add_point(int2 pixel);
    /// Draw a straight line from \p from to \p to, regardless of smoothing.
    void add_line(int2 from, int2 to);

    /// Rasterize the stamps collected since the last flush and upload what they changed; main thread only.
    void flush();

    /// Draw the last part of the stroke, record it as one undo entry, and return whether it painted anything.
    bool end();
    /// Restore the image to its state before the stroke.
    void cancel();

    /// The width and height of a tile, in pixels.
    static constexpr int k_tile_size = 64;

private:
    struct Tile;
    struct Stamp
    {
        int2  center;
        float flow; ///< The fraction of the remaining uncovered area this stamp covers where its mask is 1
    };

    void  stamp(int x, int y);
    /// Stamp along the line, or along the Catmull-Rom curve, from \p from to \p to.
    void  draw_line(float2 from, float2 to);
    void  draw_curve(int2 before, int2 from, int2 to, int2 after);
    Tile *tile_at(int2 t) const { return m_tiles[size_t(t.y * m_grid.x + t.x)].get(); }
    /// The stroke's channels at \p p, in channel-local coordinates, as they were when the stroke began.
    float4 original(int2 p) const;
    void   composite(Tile &tile, const std::vector<Stamp> &stamps) const;

    EditContext      m_ctx;
    Brush            m_brush;
    StrokeSettings   m_settings;
    std::string      m_name;
    bool             m_valid    = false;
    bool             m_finished = false;
    std::vector<int> m_channels;        ///< Indices into Image::channels of the visible group's channels
    int              m_alpha_slot = -1; ///< Index into m_channels of an alpha that premultiplies the others, or -1
    Box2i            m_bounds;          ///< The region the stroke may paint, in channel-local coordinates
    int2             m_size{0};         ///< The channels' size
    int2             m_grid{0};         ///< The number of tiles along each axis

    std::vector<std::unique_ptr<Tile>> m_tiles;   ///< Row-major over m_grid; null until a stamp reaches one
    std::vector<Stamp>                 m_pending; ///< Stamps collected since the last flush()

    int2 m_p0, m_p1, m_p2, m_p3; ///< mouse position history. m_p0: oldest; m_p3: most recent
    bool m_first_stamp = true;   ///< Whether the next stamp is the first, which ignores the spacing
    int2 m_last{0};              ///< where the last stamp landed
};
