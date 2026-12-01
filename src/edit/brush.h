//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "fwd.h"

/// The shape a brush tool stamps along a stroke: how opaque it is at each pixel around its center.
class Brush
{
public:
    /// The largest brush, whose mask is this many pixels to each side of its center.
    static constexpr int k_max_radius = 300;

    Brush(int radius = 15, float hardness = 0.0f, float flow = 1.0f);

    int   radius() const { return m_size + 1; }
    float spacing() const { return m_spacing; }
    float flow() const { return m_flow; }
    float hardness() const { return m_hardness; }
    float angle() const { return m_angle; }
    float roundness() const { return m_roundness; }

    void set_spacing(float);
    void set_radius(int);
    void set_flow(float flow) { m_flow = std::clamp(flow, 0.f, 1.f); }
    void set_hardness(float s);
    void set_angle(float angle);
    void set_roundness(float roundness);

    /// The angle in radians, as brush_opacity() in src/shared/edits.h takes it.
    float radians() const { return 2.f * 3.14159265358979f * m_angle / 360.f; }

    /// The brush's opacity at each pixel, before flow, cropped to the pixels it reaches.
    const Array2Df &mask() const { return m_brush; }

    /// How far apart, in pixels, consecutive stamps of a stroke have to be.
    float stamp_distance() const { return m_spacing * (2 * m_size + 1) * m_roundness; }

    /// How many pixels wide the brush is to a pixel that a stroke's center crosses, counting each by its opacity.
    float pass_width() const { return m_pass_width; }

private:
    void make_brush();

    Array2Df m_brush;
    float    m_pass_width;
    int      m_size;      ///< in pixels
    float    m_flow;      ///< between 0 and 1: how much one pass of the brush over a pixel covers it
    float    m_hardness;  ///< between 0 and 1
    float    m_angle;     ///< in degrees
    float    m_roundness; ///< between 0 and 1
    float    m_spacing;   ///< between 0 and 1
};
