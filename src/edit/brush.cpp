//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "common.h" // first, for M_PI

#include "edit/brush.h"
#include <cmath>

Brush::Brush(int radius, float hardness, float flow) :
    m_size(-1), m_flow(flow), m_hardness(hardness), m_angle(0.f), m_roundness(1.f), m_spacing(0.f)
{ set_radius(radius); }

void Brush::set_radius(int radius)
{
    radius = std::max(1, radius);
    if (m_size != radius - 1)
    {
        m_size = radius - 1;
        make_brush();
    }
}

void Brush::set_spacing(float spacing) { m_spacing = std::clamp(spacing, 0.f, 1.f); }

void Brush::set_hardness(float hardness)
{
    if (m_hardness != hardness)
    {
        m_hardness = std::clamp(hardness, 0.f, 1.f);
        make_brush();
    }
}

void Brush::set_angle(float angle)
{
    if (m_angle != angle)
    {
        m_angle = std::clamp(angle, 0.f, 180.f);
        make_brush();
    }
}

void Brush::set_roundness(float roundness)
{
    if (m_roundness != roundness)
    {
        m_roundness = std::clamp(roundness, 0.05f, 1.f);
        make_brush();
    }
}

void Brush::make_brush()
{
    int      n = 2 * m_size + 1;
    Array2Df new_brush(n, n);

    float start     = m_hardness * m_size;
    float end       = m_size + 1;
    float b         = 1.0f / m_roundness;
    float theta     = 2 * M_PI * m_angle / 360.0f;
    float sin_theta = sin(theta);
    float cos_theta = cos(theta);

    int min_x = n, max_x = 0, min_y = n, max_y = 0;
    for (int y = 0; y < n; y++)
    {
        for (int x = 0; x < n; x++)
        {
            float2 uv((x - m_size) * cos_theta + (y - m_size) * sin_theta,
                      b * ((y - m_size) * cos_theta - (x - m_size) * sin_theta));
            new_brush(x, y) = sqr(cosf(M_PI_2 * std::clamp(lerp_factor(start, end, length(uv)), 0.f, 1.f)));
            if (new_brush(x, y) > 0.00001f)
            {
                min_x = std::min(min_x, x);
                min_y = std::min(min_y, y);
                max_x = std::max(max_x, x);
                max_y = std::max(max_y, y);
            }
        }
    }

    // resize the brush array to fit the brush
    m_brush = Array2Df(max_x - min_x + 1, max_y - min_y + 1);
    for (int y = min_y; y <= max_y; y++)
        for (int x = min_x; x <= max_x; x++) m_brush(x - min_x, y - min_y) = new_brush(x, y);

    // along the row and the column through the center, averaged, since a stroke may cross either way
    float sum = 0.f;
    for (int x = 0; x < n; x++) sum += new_brush(x, m_size) + new_brush(m_size, x);
    m_pass_width = 0.5f * sum;
}
