//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/stroke.h"

#include "annotations.h"

#include "common.h"
#include "edit/edit_ops.h"
#include "edit/undo.h"
#include "image.h"
#include "shared/edits.h"

#include <cmath>
#include <limits>
#include <smallthreadpool.h>

using std::vector;

namespace
{

constexpr int k_invalid = std::numeric_limits<int>::lowest();

bool is_valid(const int2 &p) { return p.x != k_invalid; }

} // namespace

/// A square of the stroke's channels: what it held before the stroke, and how much the brush has covered it.
struct PaintStroke::Tile
{
    Box2i            box;           ///< In channel-local coordinates, clipped to the channels
    vector<Array2Df> original;      ///< One per channel of the stroke, as it was when the stroke began
    vector<Array2Df> painted;       ///< The same with the paint laid over, as flush() uploads it
    Array2Df         coverage;      ///< between 0 and 1
    bool             fresh = true;  ///< Whether original still has to be read from the image
    bool             dirty = false; ///< Whether a stamp has reached it since the last flush()
};

// composite() hands a stroke's mode to brush_sample(), which the image shader's brush preview calls too
static_assert(shader::BRUSH_PAINT == PaintMode_Paint && shader::BRUSH_ERASE == PaintMode_Erase &&
              shader::BRUSH_ERASE_ALPHA == PaintMode_EraseAlpha && shader::BRUSH_CLONE == PaintMode_Clone);

PaintStroke::PaintStroke(const EditContext &ctx, const Brush &brush, const StrokeSettings &settings, std::string name,
                         int2 pixel) :
    m_ctx(ctx), m_brush(brush), m_settings(settings), m_name(std::move(name)), m_p0(k_invalid), m_p1(k_invalid),
    m_p2(k_invalid), m_p3(k_invalid)
{
    const ImagePtr &img = m_ctx.image;
    if (!can_edit(img))
        return;

    const int g = img->active_group_index(Target_Primary);
    if (!img->is_valid_group(g))
        return;

    const ChannelGroup &group = img->groups[size_t(g)];
    for (int c = 0; c < group.num_channels; ++c) m_channels.push_back(group.channels[c]);

    m_alpha_slot = premultiplying_alpha_slot(*img);

    m_size   = img->channels[size_t(m_channels[0])].size();
    m_bounds = Box2i{int2{0}, m_size};
    // an empty selection means "no selection", not "select nothing"
    if (m_ctx.roi.has_volume())
        m_bounds.intersect(Box2i{m_ctx.roi.min - img->data_window.min, m_ctx.roi.max - img->data_window.min});
    if (!m_bounds.has_volume())
        return;

    m_grid = (m_size + k_tile_size - 1) / k_tile_size;
    m_tiles.resize(size_t(m_grid.x) * size_t(m_grid.y));

    m_valid = true;

    // a statistics task reads these pixels from a worker thread, so none may run until the stroke is over
    img->cancel_stats();
    img->stats_paused = true;

    m_p3 = pixel - img->data_window.min;
    stamp(m_p3.x, m_p3.y);
}

PaintStroke::~PaintStroke()
{
    if (m_valid && !m_finished)
        end();
}

void PaintStroke::stamp(int x, int y)
{
    // how far the brush has come since it last stamped; the first stamp stands for one step of the spacing
    float travel = std::max(1.f, m_brush.stamp_distance());
    if (!m_first_stamp)
    {
        travel = length(float2{float(x - m_last.x), float(y - m_last.y)});
        if (travel < m_brush.stamp_distance())
            return;
    }
    m_first_stamp = false;
    m_last        = int2{x, y};

    // The flow is what one pass of the brush lays down at the center of the stroke. A pixel there is stamped by
    // each part of the brush along the way, a soft brush's faint parts included, so each stamp lays the share of
    // the flow that its travel is of the brush's width by opacity, compounded: the stamps of one pass then build
    // up to the flow, however closely they are spaced and however soft the brush.
    const float share = std::min(1.f, travel / m_brush.pass_width());
    m_pending.push_back({m_last, 1.f - std::pow(1.f - m_brush.flow(), share)});
}

void PaintStroke::draw_line(float2 from, float2 to)
{
    // a step of a pixel at most, which stamp() thins to the brush's spacing
    const int n = std::max(1, int(std::ceil(length(to - from))));
    for (int k = 1; k <= n; ++k)
    {
        const float2 p = from + (to - from) * (float(k) / float(n));
        stamp(int(std::lround(p.x)), int(std::lround(p.y)));
    }
}

void PaintStroke::draw_curve(int2 before, int2 from, int2 to, int2 after)
{
    float2 b[4];
    catmull_rom_bezier(float2(before), float2(from), float2(to), float2(after), b);
    std::vector<float2> points{b[0]};
    flatten_cubic(points, b[0], b[1], b[2], b[3], 0.25f);
    for (size_t i = 1; i < points.size(); ++i) draw_line(points[i - 1], points[i]);
}

void PaintStroke::add_line(int2 from, int2 to)
{
    if (!m_valid || m_finished)
        return;

    const int2 offset = m_ctx.image->data_window.min;
    m_p0 = m_p1 = m_p2 = int2{k_invalid};
    m_p3               = to - offset;
    draw_line(float2(from - offset), float2(m_p3));
}

void PaintStroke::add_point(int2 pixel)
{
    if (!m_valid || m_finished)
        return;

    pixel -= m_ctx.image->data_window.min;
    if (pixel == m_p3)
        return;

    // mouse positions a few pixels apart make for curves too tight to be smooth
    if (m_settings.smoothing && length2(pixel - m_p3) < sqr(4))
        return;

    // shift mouse location history
    m_p0 = m_p1;
    m_p1 = m_p2;
    m_p2 = m_p3;
    m_p3 = pixel;

    // A smooth stroke trails the mouse by a position: the curve between two of them is steered by the one
    // after, and by the one before, which the stroke's first span has none of.
    if (!m_settings.smoothing)
        draw_line(float2(m_p2), float2(m_p3));
    else if (is_valid(m_p1))
        draw_curve(is_valid(m_p0) ? m_p0 : m_p1, m_p1, m_p2, m_p3);
}

bool PaintStroke::end()
{
    if (!m_valid || m_finished)
        return false;

    // the span up to the last mouse position, which a smooth stroke was still waiting to steer
    if (m_settings.smoothing && is_valid(m_p2))
        draw_curve(is_valid(m_p1) ? m_p1 : m_p2, m_p2, m_p3, m_p3);

    flush();
    m_finished                = true;
    m_ctx.image->stats_paused = false;

    // the tiles as they were, which is all the entry needs: the image already holds the stroke
    vector<ChannelRectsUndo::Rect> saved;
    for (auto &t : m_tiles)
        if (t)
            saved.push_back({t->box, std::move(t->original)});
    m_tiles.clear();
    if (saved.empty())
        return false;

    return modify_image(
        m_ctx, m_name, [](Image &) {}, [this, &saved](const Image &, const std::string &n) -> UndoPtr
        { return std::make_unique<ChannelRectsUndo>(m_channels, std::move(saved), n); });
}

void PaintStroke::cancel()
{
    if (!m_valid || m_finished)
        return;
    m_finished = true;
    m_pending.clear();

    vector<ChannelRectsUndo::Rect> saved;
    for (auto &t : m_tiles)
        if (t && !t->fresh)
            saved.push_back({t->box, std::move(t->original)});
    m_tiles.clear();

    m_ctx.image->stats_paused = false;
    ChannelRectsUndo(m_channels, std::move(saved), m_name).undo(*m_ctx.image);
}

float4 PaintStroke::original(int2 p) const
{
    const Image &img = *m_ctx.image;
    float4       c{0.f, 0.f, 0.f, 1.f};
    const Tile  *t = tile_at(p / k_tile_size);
    if (t && !t->fresh)
        for (size_t k = 0; k < m_channels.size(); ++k) c[int(k)] = t->original[k](p - t->box.min);
    else
        for (size_t k = 0; k < m_channels.size(); ++k) c[int(k)] = img.channels[size_t(m_channels[k])](p);
    return c;
}

void PaintStroke::composite(Tile &tile, const vector<Stamp> &stamps) const
{
    const Array2Df &mask = m_brush.mask();
    const int2      half = (mask.size() - 1) / 2;

    // only where the stroke may paint
    Box2i paintable = tile.box;
    paintable.intersect(m_bounds);

    // build the coverage up by each stamp in turn
    for (const Stamp &s : stamps)
    {
        Box2i      reach{s.center - half, s.center - half + mask.size()};
        const int2 corner = reach.min;
        reach.intersect(paintable);
        for (int y = reach.min.y; y < reach.max.y; ++y)
            for (int x = reach.min.x; x < reach.max.x; ++x)
            {
                float &c = tile.coverage(x - tile.box.min.x, y - tile.box.min.y);
                c += (1.f - c) * s.flow * mask(x - corner.x, y - corner.y);
            }
    }

    const int       n    = int(m_channels.size());
    const int2      size = tile.box.size();
    const PaintMode mode = m_settings.mode;
    const float4    fg   = m_settings.color;
    const Box2i     whole{int2{0}, m_size};

    for (int y = 0; y < size.y; ++y)
        for (int x = 0; x < size.x; ++x)
        {
            const float a = m_settings.opacity * tile.coverage(x, y);

            float4 dst{0.f, 0.f, 0.f, 1.f};
            for (int k = 0; k < n; ++k) dst[k] = tile.original[size_t(k)](x, y);

            // a clone reads other pixels; the rest is the brush preview's own arithmetic
            float4 out = dst;
            if (mode == PaintMode_Clone)
            {
                const int2 src = tile.box.min + int2{x, y} + m_settings.clone_offset;
                if (a > 0.f && whole.contains(src))
                    out = lerp(dst, original(src), a);
            }
            else if (a > 0.f)
                for (int k = 0; k < n; ++k)
                    out[k] = shader::brush_sample(mode, dst[k], k, a, fg, float(m_alpha_slot));

            for (int k = 0; k < n; ++k) tile.painted[size_t(k)](x, y) = out[k];
        }
}

void PaintStroke::flush()
{
    if (!m_valid || m_finished || m_pending.empty())
        return;

    Image          &img  = *m_ctx.image;
    const Array2Df &mask = m_brush.mask();
    const int2      half = (mask.size() - 1) / 2;

    // the tiles these stamps reach, made here so the tasks below only ever touch their own
    vector<Tile *> dirty;
    for (const Stamp &s : m_pending)
    {
        Box2i reach{s.center - half, s.center - half + mask.size()};
        reach.intersect(m_bounds);
        if (!reach.has_volume())
            continue;
        const int2 t0 = reach.min / k_tile_size, t1 = (reach.max - 1) / k_tile_size;
        for (int ty = t0.y; ty <= t1.y; ++ty)
            for (int tx = t0.x; tx <= t1.x; ++tx)
            {
                auto &slot = m_tiles[size_t(ty * m_grid.x + tx)];
                if (!slot)
                {
                    slot      = std::make_unique<Tile>();
                    slot->box = Box2i{int2{tx, ty} * k_tile_size, int2{tx + 1, ty + 1} * k_tile_size};
                    slot->box.intersect(Box2i{int2{0}, m_size});
                }
                if (!slot->dirty)
                {
                    slot->dirty = true;
                    dirty.push_back(slot.get());
                }
            }
    }

    // Save the new tiles before any is painted: a clone reads the saved pixels of tiles other than its own.
    stp::parallel_for(stp::blocked_range<int>(0, int(dirty.size()), 1),
                      [&](int begin, int end, int, int)
                      {
                          for (int i = begin; i < end; ++i)
                          {
                              Tile &tile = *dirty[size_t(i)];
                              if (!tile.fresh)
                                  continue;
                              const int2 size = tile.box.size();
                              tile.coverage   = Array2Df{size, 0.f};
                              for (int c : m_channels)
                              {
                                  const Channel &channel = img.channels[size_t(c)];
                                  Array2Df       saved{size};
                                  for (int y = 0; y < size.y; ++y)
                                      for (int x = 0; x < size.x; ++x)
                                          saved(x, y) = channel(tile.box.min.x + x, tile.box.min.y + y);
                                  tile.painted.push_back(saved);
                                  tile.original.push_back(std::move(saved));
                              }
                          }
                      });
    for (Tile *tile : dirty) tile->fresh = false;

    stp::parallel_for(stp::blocked_range<int>(0, int(dirty.size()), 1),
                      [&](int begin, int end, int, int)
                      {
                          for (int i = begin; i < end; ++i) composite(*dirty[size_t(i)], m_pending);
                      });

    // upload_tile() writes the pixels and pushes just this rectangle to the GPU
    for (Tile *tile : dirty)
    {
        for (size_t k = 0; k < m_channels.size(); ++k)
            img.channels[size_t(m_channels[k])].upload_tile(tile->box, tile->painted[k].data());
        tile->dirty = false;
    }

    m_pending.clear();
}
