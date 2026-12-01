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

/// What a stroke lays down where the brush has covered.
using PaintMode = int;
enum PaintMode_ : PaintMode
{
    PaintMode_Paint = 0,  ///< Lay StrokeSettings::color over what is there
    PaintMode_Erase,      ///< Make pixels transparent
    PaintMode_EraseAlpha, ///< Take away the alpha and keep the color
    PaintMode_Clone,      ///< Paint with pixels from another part of the image
    PaintMode_COUNT
};

/// What a stroke paints with, fixed from its first stamp to its last.
struct StrokeSettings
{
    PaintMode mode = PaintMode_Paint;
    /// The color PaintMode_Paint lays down, in the image's own values, its alpha straight.
    float4 color{0.f, 0.f, 0.f, 1.f};
    float  opacity = 1.f; ///< between 0 and 1: the most a stroke covers, however often it crosses itself
    /// Where PaintMode_Clone reads, relative to the pixel it writes.
    int2 clone_offset{0};
    bool smoothing = true; ///< Whether to connect the mouse positions with a smooth curve, not line segments
};

/// \p dst with \p color laid over it by \p a, as EDIT_FILL_BLEND does it, in the first \p n slots.
/**
    \p alpha_slot is premultiplying_alpha_slot()'s; without one, the slots are data that take the color's by its
    alpha times \p a.
*/
float4 paint_over(const float4 &dst, const float4 &color, float a, int n, int alpha_slot);

/// One stroke of a brush tool, from the mouse going down to it coming back up: one undoable edit.
/**
    The stroke keeps how much the brush has covered each pixel, and the image shows the pixels as they were when
    the stroke began with the paint laid over them by that much. Each stamp builds the coverage up, one pass of
    the brush over a pixel adding up to the brush's flow, and the opacity caps what a stroke reaches. Both live in
    64 by 64 tiles saved the first time a stamp reaches them, which are also what undo puts back.

    add_point() only collects where the brush stamps. flush() rasterizes those stamps across the worker threads,
    one tile to a task, and then uploads the tiles from the calling thread, which has to be the main one: the
    upload touches the graphics API. Nothing else may write the image between the first stamp and end(), and its
    statistics are paused for as long (Image::stats_paused), to be computed once the stroke is over.
*/
class PaintStroke
{
public:
    /// Begin a stroke over the visible channel group of \p ctx's image, bounded by its selection, at \p pixel.
    /**
        \p name is what the Edit menu shows beside "Undo"/"Redo". The brush and settings are copied, so changing the
        tool's mid-stroke leaves the stroke alone.
    */
    PaintStroke(const EditContext &ctx, const Brush &brush, const StrokeSettings &settings, std::string name,
                int2 pixel);
    ~PaintStroke();

    PaintStroke(const PaintStroke &)            = delete;
    PaintStroke &operator=(const PaintStroke &) = delete;

    /// Whether there is anything to paint on: false for an image that refuses edits, or one with no visible group.
    bool valid() const { return m_valid; }

    const ImagePtr &image() const { return m_ctx.image; }

    /// Continue the stroke to \p pixel, in image coordinates.
    void add_point(int2 pixel);
    /// Draw a straight line from \p from to \p to, whatever the smoothing.
    void add_line(int2 from, int2 to);

    /// Rasterize the stamps collected since the last flush and upload what they changed; main thread only.
    void flush();

    /// Draw the last part of the stroke and record it as one undo entry; whether it painted anything.
    bool end();
    /// Put the image back as it was before the stroke.
    void cancel();

    /// The saved tiles' size, along each axis.
    static constexpr int k_tile_size = 64;

private:
    struct Tile;
    struct Stamp
    {
        int2  center;
        float flow; ///< How much of what is left uncovered this stamp covers, where its mask is 1
    };

    void  stamp(int x, int y);
    void  draw_line(int2 from, int2 to);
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
    std::vector<int> m_channels;        ///< Indices into Image::channels: the visible group's
    int              m_alpha_slot = -1; ///< Which of m_channels is an alpha premultiplying the others, or -1
    Box2i            m_bounds;          ///< What the stroke may paint, in channel-local coordinates
    int2             m_size{0};         ///< The channels' size
    int2             m_grid{0};         ///< How many tiles the channels divide into

    std::vector<std::unique_ptr<Tile>> m_tiles;   ///< Row-major over m_grid; null until a stamp reaches one
    std::vector<Stamp>                 m_pending; ///< Stamps collected since the last flush()

    int2 m_p0, m_p1, m_p2, m_p3; ///< mouse position history. m_p0: oldest; m_p3: most recent
    bool m_first_stamp = true;   ///< Whether the stroke has yet to stamp: its first is held back by no spacing
    int2 m_last{0};              ///< where the last stamp landed
};
