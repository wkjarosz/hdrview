//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file test_paint.cpp
    \author Wojciech Jarosz

    The brush and the strokes the paint tools make with it, run with no window, GL context or frame loop.
*/

#include <doctest/doctest.h>

#include "edit/brush.h"
#include "edit/stroke.h"
#include "image.h"

#include "test_support.h"

#include <cmath>
#include <vector>

using namespace hdrview_test;

namespace
{

/// A 200 by 150 image whose every sample differs: channel \p c holds 1 + c + x / 1000 + y at (x, y).
ImagePtr ramp_image(int num_channels)
{
    return test_image(int2{200, 150}, num_channels, [num_channels](int c, int x, int y)
                      { return c == 3 && num_channels == 4 ? 1.f : 1.f + c + x * 0.001f + y; });
}

EditContext context(ImagePtr img, Box2i roi = Box2i{})
{
    EditContext ctx;
    ctx.image = std::move(img);
    ctx.roi   = roi;
    return ctx;
}

/// A brush that covers every pixel within its radius completely.
Brush hard_brush(int radius)
{
    Brush b(radius, 1.f, 1.f);
    return b;
}

} // namespace

TEST_CASE("A brush's mask is centered, symmetric about its center, and reaches no further than its radius")
{
    for (float angle : {0.f, 30.f, 90.f, 135.f})
        for (float roundness : {1.f, 0.5f})
            for (float hardness : {0.f, 0.5f, 1.f})
            {
                Brush b(12, hardness, 1.f);
                b.set_angle(angle);
                b.set_roundness(roundness);
                const Array2Df &m = b.mask();
                CAPTURE(angle);
                CAPTURE(roundness);
                CAPTURE(hardness);

                REQUIRE(m.width() % 2 == 1);
                REQUIRE(m.height() % 2 == 1);
                REQUIRE(m.width() <= 2 * b.radius() + 1);
                REQUIRE(m.height() <= 2 * b.radius() + 1);
                const int2 c = (m.size() - 1) / 2;
                CHECK(m(c) == doctest::Approx(1.f));

                float asymmetry = 0.f, most = 0.f;
                for (int y = 0; y < m.height(); ++y)
                    for (int x = 0; x < m.width(); ++x)
                    {
                        asymmetry = std::max(asymmetry, std::abs(m(x, y) - m(m.width() - 1 - x, m.height() - 1 - y)));
                        most      = std::max(most, m(x, y));
                    }
                CHECK(asymmetry < 1e-5f);
                CHECK(most <= 1.f);
            }

    // a round brush is as wide as it is tall, and a flattened one is not
    Brush b(12);
    CHECK(b.mask().width() == b.mask().height());
    b.set_roundness(0.5f);
    CHECK(b.mask().width() > b.mask().height());
}

TEST_CASE("A stroke paints where the brush covers, only inside the selection, and undo puts every sample back")
{
    for (int n : {1, 3, 4})
    {
        CAPTURE(n);
        auto       img    = ramp_image(n);
        const auto before = samples(img);
        // straddles four tiles, and the selection cuts the brush in half
        const int2   center{64, 64};
        const Box2i  roi{int2{40, 40}, int2{64, 120}};
        const float4 color{0.25f, 0.5f, 0.75f, 1.f};

        StrokeSettings s;
        s.color = color;
        {
            PaintStroke stroke(context(img, roi), hard_brush(10), s, "Brush", center);
            REQUIRE(stroke.valid());
            CHECK(stroke.end());
        }
        CHECK(img->history.undo_name() == "Brush");

        int painted = 0;
        for (int c = 0; c < n; ++c)
            for (int y = 0; y < 150; ++y)
                for (int x = 0; x < 200; ++x)
                {
                    const float was = before[size_t(c) * 200 * 150 + size_t(y) * 200 + x];
                    const float is  = img->channels[size_t(c)](x, y);
                    const float d   = std::hypot(float(x - center.x), float(y - center.y));
                    if (!roi.contains(int2{x, y}) || d > 11.f)
                        REQUIRE(is == was);
                    else if (d < 8.f)
                    {
                        // alpha stays 1 under an opaque color; every other channel takes the color's component
                        REQUIRE(is == doctest::Approx(c == 3 ? 1.f : color[c]));
                        ++painted;
                    }
                }
        CHECK(painted > 0);

        const auto after = samples(img);
        REQUIRE(img->history.undo(*img));
        CHECK(samples(img) == before);
        REQUIRE(img->history.redo(*img));
        CHECK(samples(img) == after);
    }
}

TEST_CASE("Flow builds a stroke's coverage up stamp by stamp, and opacity caps it")
{
    auto         img = test_image(int2{100, 100}, 1, [](int, int, int) { return 2.f; });
    const int2   p{50, 50};
    const float4 color{10.f, 0.f, 0.f, 1.f};

    // three stamps in one place at flow 1/2 cover 1 - (1/2)^3 = 7/8, of which opacity keeps 4/5
    Brush b = hard_brush(5);
    b.set_flow(0.5f);
    StrokeSettings s;
    s.color     = color;
    s.opacity   = 0.8f;
    s.smoothing = false;
    {
        PaintStroke stroke(context(img), b, s, "Brush", p);
        stroke.add_line(p + int2{1, 0}, p);
        stroke.add_line(p + int2{1, 0}, p);
        stroke.end();
    }
    CHECK(img->channels[0](p) == doctest::Approx(2.f + (10.f - 2.f) * 0.8f * 0.875f));

    // however often a stroke goes over a pixel at full flow, it lands at the opacity
    img = test_image(int2{100, 100}, 1, [](int, int, int) { return 2.f; });
    b.set_flow(1.f);
    {
        PaintStroke stroke(context(img), b, s, "Brush", p);
        for (int i = 0; i < 5; ++i)
        {
            stroke.add_point(p + int2{20, 0});
            stroke.add_point(p);
            stroke.flush();
        }
        stroke.end();
    }
    CHECK(img->channels[0](p) == doctest::Approx(2.f + (10.f - 2.f) * 0.8f));
    CHECK(img->channels[0](p + int2{10, 0}) == doctest::Approx(2.f + (10.f - 2.f) * 0.8f));
}

TEST_CASE("The eraser clears premultiplied pixels, or their alpha alone, and a canceled stroke leaves no trace")
{
    const int2 p{30, 30};
    for (PaintMode mode : {PaintMode_Erase, PaintMode_EraseAlpha})
    {
        CAPTURE(mode);
        auto       img    = ramp_image(4);
        const auto before = samples(img);

        StrokeSettings s;
        s.mode = mode;
        {
            PaintStroke stroke(context(img), hard_brush(6), s, "Eraser", p);
            stroke.end();
        }
        for (int c = 0; c < 3; ++c)
            CHECK(img->channels[size_t(c)](p) ==
                  (mode == PaintMode_Erase ? 0.f : before[size_t(c) * 200 * 150 + 30 * 200 + 30]));
        CHECK(img->channels[3](p) == 0.f);
    }

    auto       img    = ramp_image(4);
    const auto before = samples(img);
    {
        PaintStroke stroke(context(img), hard_brush(6), StrokeSettings{}, "Brush", p);
        stroke.add_point(p + int2{80, 40});
        stroke.flush();
        CHECK(samples(img) != before);
        stroke.cancel();
    }
    CHECK(samples(img) == before);
    CHECK(!img->history.has_undo());
}

TEST_CASE("The clone stamp paints the pixels the image held when the stroke began, offset from where it paints")
{
    auto       img    = ramp_image(3);
    const auto before = samples(img);
    auto       was    = [&](int c, int2 q) { return before[size_t(c) * 200 * 150 + size_t(q.y) * 200 + q.x]; };

    // The stroke runs right, reading from 30 pixels to its left: past the first 30 pixels it reads where it has
    // already painted, which must still give the image as it was.
    StrokeSettings s;
    s.mode         = PaintMode_Clone;
    s.clone_offset = int2{-30, 5};
    s.smoothing    = false;
    const int2 from{50, 70}, to{150, 70};
    {
        PaintStroke stroke(context(img), hard_brush(8), s, "Clone stamp", from);
        for (int x = from.x + 10; x <= to.x; x += 10)
        {
            stroke.add_point(int2{x, from.y});
            stroke.flush();
        }
        stroke.end();
    }
    for (int c = 0; c < 3; ++c)
        for (int x = from.x; x <= to.x; x += 7)
            for (int dy : {-4, 0, 4})
            {
                const int2 q{x, from.y + dy};
                REQUIRE(img->channels[size_t(c)](q) == was(c, q + s.clone_offset));
            }

    // a source outside the image paints nothing
    auto edge      = ramp_image(1);
    s.clone_offset = int2{-500, 0};
    {
        PaintStroke stroke(context(edge), hard_brush(8), s, "Clone stamp", from);
        stroke.end();
    }
    CHECK(samples(edge) == samples(ramp_image(1)));
}

TEST_CASE("A smoothed stroke reaches every mouse position it was given")
{
    const int2     points[] = {{20, 20}, {60, 100}, {120, 40}, {170, 120}, {180, 30}};
    StrokeSettings s;
    s.color = float4{1.f, 1.f, 1.f, 1.f};
    for (int count = 1; count <= 5; ++count)
    {
        CAPTURE(count);
        auto fresh = test_image(int2{200, 150}, 1, [](int, int, int) { return 0.f; });
        {
            PaintStroke stroke(context(fresh), hard_brush(3), s, "Brush", points[0]);
            for (int i = 1; i < count; ++i) stroke.add_point(points[i]);
            stroke.end();
        }
        for (int i = 0; i < count; ++i) CHECK(fresh->channels[0](points[i]) == 1.f);
    }
}
