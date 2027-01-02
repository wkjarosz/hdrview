//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file test_paint.cpp
    \author Wojciech Jarosz

    Tests of the brush and of paint strokes, run without a window, GL context or frame loop.
*/

#include <doctest/doctest.h>

#include "edit/brush.h"
#include "edit/edit_ops.h"
#include "edit/rasterize.h"
#include "edit/stroke.h"
#include "edit/tool.h"
#include "image.h"
#include "shared/edits.h"

#include "test_support.h"

#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

using namespace hdrview_test;

namespace
{

/// A 200 by 150 image of distinct samples: channel \p c holds 1 + c + x / 1000 + y at (x, y), and alpha holds 1.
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

TEST_CASE("A stroke paints where the brush covers, only inside the selection, and undo restores every sample")
{
    for (int n : {1, 3, 4})
    {
        CAPTURE(n);
        auto       img    = ramp_image(n);
        const auto before = samples(img);
        // the brush straddles four tiles, and the selection clips it partway into the two on the right
        const int2   center{64, 64};
        const Box2i  roi{int2{40, 40}, int2{70, 120}};
        const float4 color{0.25f, 0.5f, 0.75f, 1.f};

        StrokeSettings s;
        s.color = color;
        {
            PaintStroke stroke(context(img, roi), hard_brush(10), s, "Brush", center);
            // statistics do not start while the stroke is in progress, even after a wait
            img->chromaticity_bins(Box2i{});
            std::this_thread::sleep_for(std::chrono::milliseconds(n == 3 ? 50 : 0));
            CHECK_FALSE(img->chromaticity_bins(Box2i{})->computed);
            CHECK(stroke.end());
        }
        // and they start once the stroke ends
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!img->chromaticity_bins(Box2i{})->computed && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        CHECK(img->chromaticity_bins(Box2i{})->computed);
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
                        // an opaque color leaves alpha at 1 and sets every other channel to its component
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

TEST_CASE("One pass of a brush adds its flow at any size and spacing, and opacity caps further passes")
{
    const int2   p{100, 50};
    const float4 color{10.f, 0.f, 0.f, 1.f};
    auto         blank = [] { return test_image(int2{200, 100}, 1, [](int, int, int) { return 2.f; }); };

    StrokeSettings s;
    s.color     = color;
    s.smoothing = false;
    // the fraction of the way from the image's 2 to the color's 10
    auto covered = [&](const ImagePtr &img) { return (img->channels[0](p) - 2.f) / (10.f - 2.f); };

    for (int radius : {5, 12})
        for (float spacing : {0.f, 0.25f})
            for (float hardness : {1.f, 0.f})
            {
                CAPTURE(radius);
                CAPTURE(spacing);
                CAPTURE(hardness);
                Brush b = hard_brush(radius);
                b.set_hardness(hardness);
                b.set_flow(0.5f);
                b.set_spacing(spacing);

                // a stroke straight across the pixel; spaced stamps do not land symmetrically about it, so we
                // allow an error of one stamp's share
                auto img = blank();
                {
                    PaintStroke stroke(context(img), b, s, "Brush", p - int2{60, 0});
                    stroke.add_point(p + int2{60, 0});
                    stroke.end();
                }
                CHECK(covered(img) == doctest::Approx(0.5f).epsilon(spacing > 0.f ? 0.25 : 0.01));

                // a second pass covers half of what the first left
                {
                    PaintStroke stroke(context(img), b, s, "Brush", p - int2{60, 0});
                    stroke.add_point(p + int2{60, 0});
                    stroke.end();
                }
                CHECK(covered(img) == doctest::Approx(0.75f).epsilon(spacing > 0.f ? 0.25 : 0.01));
            }

    // however often a stroke at full flow crosses a pixel, its coverage stops at the opacity
    auto img  = blank();
    s.opacity = 0.8f;
    {
        PaintStroke stroke(context(img), hard_brush(5), s, "Brush", p);
        for (int i = 0; i < 5; ++i)
        {
            stroke.add_point(p + int2{20, 0});
            stroke.add_point(p);
            stroke.flush();
        }
        stroke.end();
    }
    CHECK(covered(img) == doctest::Approx(0.8f));
}

TEST_CASE("A measurement's length is the distance between its pixels, and its angle is counterclockwise from +x")
{
    // a 3-4-5 triangle, and up on screen is toward smaller y
    CHECK(Measurement{int2{10, 20}, int2{13, 24}}.length() == doctest::Approx(5.f));
    CHECK(Measurement{int2{10, 20}, int2{15, 20}}.angle() == doctest::Approx(0.f));
    CHECK(Measurement{int2{10, 20}, int2{10, 15}}.angle() == doctest::Approx(90.f));
    CHECK(Measurement{int2{10, 20}, int2{15, 25}}.angle() == doctest::Approx(315.f));
}

TEST_CASE("A line covers the pixels along it, out to half its width and no further, its ends square or rounded")
{
    // along x, 4 wide: full coverage on the line and a pixel to either side, half at two pixels, zero beyond
    const float2 a{10.f, 20.f}, b{40.f, 20.f};
    for (float x : {10.f, 25.f, 40.f})
    {
        CHECK(shader::line_coverage(a, b, 4.f, 0.f, 0.f, float2{x, 20.f}) == 1.f);
        CHECK(shader::line_coverage(a, b, 4.f, 0.f, 0.f, float2{x, 21.f}) == 1.f);
        CHECK(shader::line_coverage(a, b, 4.f, 0.f, 0.f, float2{x, 22.f}) == doctest::Approx(0.5f));
        CHECK(shader::line_coverage(a, b, 4.f, 0.f, 0.f, float2{x, 23.f}) == 0.f);
    }
    // it stops at its ends, whichever way it is drawn
    for (float y : {19.f, 20.f, 21.f})
    {
        CHECK(shader::line_coverage(a, b, 4.f, 0.f, 0.f, float2{8.f, y}) == 0.f);
        CHECK(shader::line_coverage(b, a, 4.f, 0.f, 0.f, float2{42.f, y}) == 0.f);
    }

    // On a diagonal, the end is perpendicular to the line, not aligned with the pixel grid. Of two pixels equally
    // far from the end, the one ahead of the line is outside it and the one beside the line is inside.
    const float2 c{10.f, 10.f}, d{40.f, 40.f};
    CHECK(shader::line_coverage(c, d, 9.f, 0.f, 0.f, float2{42.f, 42.f}) == 0.f);
    CHECK(shader::line_coverage(c, d, 9.f, 0.f, 0.f, float2{42.f, 38.f}) == 1.f);
    // rotating the line a quarter turn about the origin rotates its coverage too
    for (float2 q : {float2{3.f, 1.f}, float2{-2.f, 4.f}, float2{12.f, -3.f}, float2{31.f, 2.4f}})
        CHECK(shader::line_coverage(float2{0.f}, float2{30.f, 0.f}, 4.f, 0.f, 0.f, q) ==
              doctest::Approx(
                  shader::line_coverage(float2{0.f}, float2{0.f, 30.f}, 4.f, 0.f, 0.f, float2{-q.y, q.x})));

    // A line grown by 3, as for a stroke around it, reaches 3 pixels further both to the side and past its ends.
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{25.f, 24.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{25.f, 26.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{43.f, 20.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{45.f, 20.f}) == 0.f);
    // A round cap extends half the width past the end, but does not cover the corner that a square end grown by
    // the same 5 covers.
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{44.f, 20.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{46.f, 20.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{44.f, 24.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 0.f, 5.f, 0.f, float2{44.f, 24.f}) == 1.f);

    // an end halfway between square and round extends further than a square end and less far than a round one
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 0.5f, float2{42.f, 20.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 0.f, float2{42.f, 20.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 0.5f, float2{44.f, 20.f}) == 0.f);

    // a line from a pixel to itself is a dot as wide as the line
    CHECK(shader::line_coverage(a, a, 4.f, 0.f, 0.f, a) == 1.f);
    CHECK(shader::line_coverage(a, a, 4.f, 0.f, 0.f, a + float2{1.f, 0.f}) == 1.f);
    CHECK(shader::line_coverage(a, a, 4.f, 0.f, 0.f, a + float2{3.f, 0.f}) == 0.f);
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

        // a half-transparent color over the cleared pixel gives a premultiplied pixel with alpha 0.5
        if (mode == PaintMode_Erase)
        {
            s.mode  = PaintMode_Paint;
            s.color = float4{2.f, 4.f, 6.f, 0.5f};
            {
                PaintStroke stroke(context(img), hard_brush(6), s, "Brush", p);
                stroke.end();
            }
            for (int c = 0; c < 4; ++c) CHECK(img->channels[size_t(c)](p) == (c == 3 ? 0.5f : 1.f + c));
        }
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

TEST_CASE("The clone stamp copies the pixels from before the stroke, at the source offset")
{
    auto       img    = ramp_image(3);
    const auto before = samples(img);
    auto       was    = [&](int c, int2 q) { return before[size_t(c) * 200 * 150 + size_t(q.y) * 200 + q.x]; };

    // The stroke runs right and reads from 30 pixels to its left. After the first 30 pixels, it reads pixels it has
    // already painted, which must still give their values from before the stroke.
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

TEST_CASE("A smoothed stroke passes through every mouse position, along a curve between them")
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

    // Through positions an eighth of a turn apart on a circle of radius 60, a smoothed stroke follows the circle.
    // An unsmoothed stroke follows the chords, which run four and a half pixels inside the circle. We check only
    // spans between interior positions, since the first and last spans lack a neighbor on one side.
    for (bool smoothing : {true, false})
    {
        CAPTURE(smoothing);
        s.smoothing = smoothing;
        auto       fresh = test_image(int2{200, 150}, 1, [](int, int, int) { return 0.f; });
        const auto on    = [](float turn, float radius)
        {
            return int2{int(std::lround(70.f + radius * std::cos(turn))),
                        int(std::lround(70.f + radius * std::sin(turn)))};
        };
        const float eighth = 0.785398163f;
        {
            PaintStroke stroke(context(fresh), hard_brush(2), s, "Brush", on(0.f, 60.f));
            for (int i = 1; i <= 4; ++i) stroke.add_point(on(i * eighth, 60.f));
            stroke.end();
        }
        for (float between : {1.5f, 2.5f})
        {
            CHECK(fresh->channels[0](on(between * eighth, 60.f)) == (smoothing ? 1.f : 0.f));
            CHECK(fresh->channels[0](on(between * eighth, 55.5f)) == (smoothing ? 0.f : 1.f));
        }
    }
}

TEST_CASE("A gradient runs from 0 at its start to 1 at its end, along, around or away from the line between them")
{
    using namespace shader;
    const float2 start{10.f, 20.f}, end{50.f, 20.f};
    const float2 mid{30.f, 20.f}, past{70.f, 20.f}, before{0.f, 20.f};

    for (int type : {GRADIENT_LINEAR, GRADIENT_RADIAL})
    {
        CAPTURE(type);
        CHECK(gradient_factor(type, false, false, start, end, start) == 0.f);
        CHECK(gradient_factor(type, false, false, start, end, end) == doctest::Approx(1.f));
        CHECK(gradient_factor(type, false, false, start, end, mid) == doctest::Approx(0.5f));
        // twice as far as the end is twice along, unless clamped
        CHECK(gradient_factor(type, false, false, start, end, past) == doctest::Approx(1.5f));
        CHECK(gradient_factor(type, true, false, start, end, past) == 1.f);
        // easing does not change the ends or the middle, and lowers the value at a quarter
        CHECK(gradient_factor(type, false, true, start, end, mid) == doctest::Approx(0.5f));
        CHECK(gradient_factor(type, false, true, start, end, past) == 1.f);
        CHECK(gradient_factor(type, false, true, start, end, float2{20.f, 20.f}) < 0.25f);
    }

    // a linear gradient ignores how far a position is to the side, and goes negative behind the start
    CHECK(gradient_factor(GRADIENT_LINEAR, false, false, start, end, float2{30.f, 99.f}) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_LINEAR, false, false, start, end, before) == doctest::Approx(-0.25f));
    // a radial one depends only on the distance from the start
    CHECK(gradient_factor(GRADIENT_RADIAL, false, false, start, end, float2{10.f, 0.f}) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_RADIAL, false, false, start, end, before) == doctest::Approx(0.25f));

    // an angle gradient goes once around the start, counterclockwise on screen (y down): 0.5 opposite the end,
    // 0.25 straight up, and 0.75 straight down
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, before) == doctest::Approx(0.5f));
    const float up   = gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, 0.f});
    const float down = gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, 40.f});
    CHECK(up == doctest::Approx(0.25f));
    CHECK(down == doctest::Approx(0.75f));
    // On the ray through the end, where the turn completes, the value is 0.5, halfway between 1 and 0. One pixel
    // above the ray (y down) it is near 0, and one pixel below it is near 1.
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past - float2{0.f, 1.f}) < 0.01f);
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past + float2{0.f, 1.f}) > 0.99f);
    // the distance from the start does not affect it
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, -500.f}) == doctest::Approx(up));

    // the color at a factor mixes the two colors and is composited over the sample by the opacity
    const float4 from{1.f, 2.f, 3.f, 1.f}, to{5.f, 6.f, 7.f, 1.f};
    for (int slot = 0; slot < 3; ++slot)
    {
        CHECK(gradient_sample(100.f, slot, 0.f, from, to, 1.f, -1.f) == from[slot]);
        CHECK(gradient_sample(100.f, slot, 1.f, from, to, 1.f, -1.f) == to[slot]);
        CHECK(gradient_sample(100.f, slot, 0.5f, from, to, 1.f, -1.f) == doctest::Approx(from[slot] + 2.f));
        CHECK(gradient_sample(100.f, slot, 0.5f, from, to, 0.f, -1.f) == 100.f);
        CHECK(gradient_sample(100.f, slot, 0.f, from, to, 0.25f, -1.f) == doctest::Approx(75.f + 0.25f * from[slot]));
    }
    // over a premultiplied pixel, an opaque color leaves the alpha at 1 and a clear one leaves the pixel alone
    CHECK(gradient_sample(0.5f, 3, 0.5f, from, to, 1.f, 3.f) == 1.f);
    CHECK(gradient_sample(0.5f, 3, 0.5f, float4{1.f, 2.f, 3.f, 0.f}, float4{5.f, 6.f, 7.f, 0.f}, 1.f, 3.f) == 0.5f);
}

namespace
{

const Box2i k_canvas{int2{0}, int2{200, 150}};

/// The coverage masks of \p a on a 200 by 150 canvas, at \p scale screen pixels per image pixel.
std::vector<CoverageMask> masks_of(const Annotation &a, float scale = 1.f, const FontLookup &fonts = {})
{
    return rasterize_vg(to_vg_commands({a}, scale), scale, k_canvas, fonts);
}

double total(const CoverageMask &mask)
{
    double sum = 0.;
    for (int i = 0; i < mask.coverage.num_elements(); ++i) sum += mask.coverage(i);
    return sum;
}

float covered(const CoverageMask &mask, int2 p) { return mask.box.contains(p) ? mask.coverage(p - mask.box.min) : 0.f; }

/// An annotation of \p shape between two points, stroked \p width image pixels wide and not filled.
Annotation shape_between(Annotation::Shape shape, float2 p0, float2 p1, float width)
{
    Annotation a;
    a.shape                 = shape;
    a.points                = {p0, p1};
    a.stroke_width          = width;
    a.stroke_width_relative = true;
    return a;
}

} // namespace

TEST_CASE("A rasterized shape covers its area when filled, its length times its width when stroked")
{
    const double pi = 3.14159265358979;

    // an ellipse of radii 40 and 30, filled and not stroked
    Annotation ellipse = shape_between(Annotation::Shape::Ellipse, float2{40.f, 30.f}, float2{120.f, 90.f}, 0.f);
    ellipse.fill_color = float4{1.f};
    auto masks         = masks_of(ellipse);
    REQUIRE(masks.size() == 1);
    CHECK(total(masks[0]) == doctest::Approx(pi * 40. * 30.).epsilon(0.005));

    // a circle of radius 30 stroked 4 wide; a width of 8 screen pixels at twice the zoom gives the same stroke
    Annotation circle = shape_between(Annotation::Shape::Ellipse, float2{40.f, 30.f}, float2{100.f, 90.f}, 4.f);
    masks             = masks_of(circle);
    REQUIRE(masks.size() == 1);
    CHECK(total(masks[0]) == doctest::Approx(2. * pi * 30. * 4.).epsilon(0.01));
    circle.stroke_width          = 8.f;
    circle.stroke_width_relative = false;
    CHECK(total(masks_of(circle, 2.f)[0]) == doctest::Approx(total(masks[0])));

    // For a rectangle from (10, 10) to (50, 40), the fill stops at its edge. A stroke 2 wide covers a pixel to
    // either side of the edge, with sharp corners.
    Annotation rect = shape_between(Annotation::Shape::Rect, float2{10.f, 10.f}, float2{50.f, 40.f}, 2.f);
    rect.fill_color = float4{1.f};
    masks           = masks_of(rect);
    REQUIRE(masks.size() == 2);
    CHECK(total(masks[0]) == doctest::Approx(40. * 30.));
    CHECK(covered(masks[0], int2{10, 25}) == 1.f);
    CHECK(covered(masks[0], int2{9, 25}) == 0.f);
    CHECK(covered(masks[1], int2{9, 25}) == 1.f);
    CHECK(covered(masks[1], int2{10, 25}) == 1.f);
    CHECK(covered(masks[1], int2{8, 25}) == 0.f);
    CHECK(covered(masks[1], int2{11, 25}) == 0.f);
    CHECK(covered(masks[1], int2{9, 9}) == 1.f);

    // a line 4 wide through pixel centers, with square ends and a one-pixel antialiased edge along its sides
    masks = masks_of(shape_between(Annotation::Shape::Line, float2{20.5f, 20.5f}, float2{60.5f, 20.5f}, 4.f));
    REQUIRE(masks.size() == 1);
    CHECK(covered(masks[0], int2{20, 20}) == 1.f);
    CHECK(covered(masks[0], int2{19, 22}) == 0.f);
    CHECK(covered(masks[0], int2{19, 20}) == 0.f);
    CHECK(covered(masks[0], int2{40, 22}) == doctest::Approx(0.5f));
    CHECK(covered(masks[0], int2{40, 23}) == 0.f);

    // mirroring a shape about the diagonal mirrors its coverage
    Annotation arrow = shape_between(Annotation::Shape::Arrow, float2{10.f, 20.f}, float2{50.f, 70.f}, 3.f);
    Annotation mirrored = arrow;
    for (auto &p : mirrored.points) p = float2{p.y, p.x};
    const auto one = masks_of(arrow), other = masks_of(mirrored);
    REQUIRE(one.size() == 2);
    REQUIRE(other.size() == 2);
    for (size_t c = 0; c < 2; ++c)
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 80; ++x)
                REQUIRE(covered(one[c], int2{x, y}) == doctest::Approx(covered(other[c], int2{y, x})).epsilon(1e-4));

    // a smooth scribble passes through each of its points, and a filled one is closed
    Annotation scribble = shape_between(Annotation::Shape::Freehand, float2{20.5f, 20.5f}, float2{20.5f, 100.5f}, 3.f);
    scribble.points     = {float2{20.5f, 20.5f}, float2{90.5f, 40.5f}, float2{40.5f, 70.5f}, float2{120.5f, 100.5f}};
    scribble.smooth     = true;
    masks               = masks_of(scribble);
    REQUIRE(masks.size() == 1);
    for (const auto &p : scribble.points) CHECK(covered(masks[0], int2{p}) == 1.f);
    // between points the curve bows away from the polyline's chords, so it is longer
    scribble.smooth = false;
    CHECK(total(masks_of(scribble)[0]) < total(masks[0]));

    scribble.points       = {float2{10.f, 10.f}, float2{50.f, 10.f}, float2{10.f, 50.f}};
    scribble.fill_color   = float4{1.f};
    scribble.stroke_width = 0.f;
    masks                 = masks_of(scribble);
    REQUIRE(masks.size() == 1);
    CHECK(total(masks[0]) == doctest::Approx(800.).epsilon(0.005));

    // a closed path of four anchors whose handles make a circle of radius 40 fills its area
    Annotation ring;
    ring.shape        = Annotation::Shape::Path;
    ring.closed       = true;
    ring.stroke_width = 0.f;
    ring.fill_color   = float4{1.f};
    ring.points.clear();
    const float2 center{80.f, 70.f};
    for (int q = 0; q < 4; ++q)
    {
        const float2 out{q == 0 ? 1.f : q == 2 ? -1.f : 0.f, q == 1 ? 1.f : q == 3 ? -1.f : 0.f};
        const float2 turn{-out.y, out.x};
        for (float side : {-1.f, 0.f, 1.f}) ring.points.push_back(center + 40.f * (out + side * 0.5522847f * turn));
    }
    masks = masks_of(ring);
    REQUIRE(masks.size() == 1);
    CHECK(total(masks[0]) == doctest::Approx(pi * 40. * 40.).epsilon(0.005));

    // A closed path's stroke joins at its first anchor as at the others: a square path has the same coverage at
    // its first corner and at the opposite corner.
    Annotation square = shape_between(Annotation::Shape::Path, float2{0.f}, float2{0.f}, 8.f);
    square.closed     = true;
    square.points.clear();
    for (float2 corner : {float2{40.5f, 40.5f}, float2{80.5f, 40.5f}, float2{80.5f, 80.5f}, float2{40.5f, 80.5f}})
        square.points.insert(square.points.end(), 3, corner);
    masks = masks_of(square);
    REQUIRE(masks.size() == 1);
    for (int d = 0; d <= 4; ++d)
        CHECK(covered(masks[0], int2{40 - d, 40 - d}) == doctest::Approx(covered(masks[0], int2{80 + d, 80 + d})));
    CHECK(covered(masks[0], int2{38, 38}) == 1.f);

    // A rectangle, ellipse or line converted to a path covers the same pixels. Other shapes stay unchanged.
    for (auto shape : {Annotation::Shape::Rect, Annotation::Shape::Ellipse, Annotation::Shape::Line})
    {
        CAPTURE(int(shape));
        Annotation was = shape_between(shape, float2{130.3f, 20.6f}, float2{30.4f, 90.2f}, 3.f);
        was.fill_color = shape == Annotation::Shape::Line ? float4{0.f} : float4{1.f, 0.f, 0.f, 1.f};
        // a rectangle's stroke has sharp corners and a path's has round ones, so we compare only the fills
        if (shape == Annotation::Shape::Rect)
            was.stroke_width = 0.f;
        const Annotation now = to_path(was);
        CHECK(now.shape == Annotation::Shape::Path);
        CHECK(now.closed == (shape != Annotation::Shape::Line));
        const auto before = masks_of(was), after = masks_of(now);
        REQUIRE(before.size() == after.size());
        // We allow a tenth of a pixel's coverage. The path's curves are flattened to within a twentieth of a
        // pixel, an ellipse is drawn as chords, and a rectangle's corner pixels are computed by another rule.
        const float tolerance = 0.1f;
        for (size_t c = 0; c < before.size(); ++c)
        {
            CHECK(before[c].color == after[c].color);
            CHECK(total(before[c]) > 100.);
            for (int y = 0; y < 150; ++y)
                for (int x = 0; x < 200; ++x)
                    REQUIRE(std::abs(covered(before[c], int2{x, y}) - covered(after[c], int2{x, y})) < tolerance);
        }
    }
    for (auto shape : {Annotation::Shape::Text, Annotation::Shape::Arrow, Annotation::Shape::Path})
        CHECK(to_path(shape_between(shape, float2{1.f}, float2{2.f}, 1.f)).shape == shape);

    // a flattened cubic ends where the curve does and stays on it; here the cubic approximates a quarter circle
    std::vector<float2> arc;
    const float         k = 0.5522847f * 100.f;
    flatten_cubic(arc, float2{100.f, 0.f}, float2{100.f, k}, float2{k, 100.f}, float2{0.f, 100.f});
    REQUIRE(arc.size() > 4);
    CHECK(arc.back() == float2{0.f, 100.f});
    for (size_t i = 0; i < arc.size(); ++i)
    {
        // the cubic deviates from the circle by 0.03, and the chord midpoints deviate a little more
        CHECK(length(arc[i]) == doctest::Approx(100.f).epsilon(0.0005));
        if (i > 0)
            CHECK(length(0.5f * (arc[i] + arc[i - 1])) == doctest::Approx(100.f).epsilon(0.001));
    }
}

TEST_CASE("Rasterizing an annotation paints it within the selection and removes it, and undo restores both")
{
    auto blank = [](int channels) { return test_image(int2{200, 150}, channels, [](int, int, int) { return 2.f; }); };

    auto     img = blank(3);
    Annotation a = shape_between(Annotation::Shape::Rect, float2{20.f, 20.f}, float2{100.f, 80.f}, 0.f);
    // sRGB's 0.5 is 0.21404 in linear light
    a.fill_color = float4{1.f, 0.f, 0.5f, 1.f};
    Annotation hidden = a;
    hidden.visible    = false;
    img->annotations  = {hidden, a};
    const auto before = samples(img);

    // a hidden annotation is not painted and stays in the list
    CHECK(rasterize_annotations(context(img), {0}, 1.f, {}) == 0);
    CHECK(samples(img) == before);
    CHECK(img->annotations.size() == 2);

    CHECK(rasterize_annotations(context(img, Box2i{int2{0}, int2{60, 150}}), {0, 1}, 1.f, {}) == 1);
    CHECK(img->history.undo_name() == "Rasterize annotation");
    REQUIRE(img->annotations.size() == 1);
    CHECK_FALSE(img->annotations[0].visible);
    CHECK(img->channels[0](40, 50) == 1.f);
    CHECK(img->channels[1](40, 50) == 0.f);
    CHECK(img->channels[2](40, 50) == doctest::Approx(0.21404f).epsilon(1e-4));
    // inside the rectangle but outside the selection, and outside the rectangle
    for (int2 p : {int2{80, 50}, int2{10, 50}, int2{40, 100}}) CHECK(img->channels[0](p) == 2.f);

    const auto after = samples(img);
    REQUIRE(img->history.undo(*img));
    CHECK(samples(img) == before);
    REQUIRE(img->annotations.size() == 2);
    CHECK(img->annotations[1].points == a.points);
    REQUIRE(img->history.redo(*img));
    CHECK(samples(img) == after);
    CHECK(img->annotations.size() == 1);

    // a color with alpha 0.5 goes halfway, and a gray group gets the color's luminance: 0.2126 for red
    auto gray    = blank(1);
    a.fill_color = float4{1.f, 0.f, 0.f, 0.5f};
    gray->annotations = {a};
    CHECK(rasterize_annotations(context(gray), {0}, 1.f, {}) == 1);
    CHECK(gray->channels[0](40, 50) == doctest::Approx(0.5f * 2.f + 0.5f * 0.2126f).epsilon(1e-4));
}

#ifdef HDRVIEW_BUILD_TREE_ASSETS_DIR
TEST_CASE("Rasterized text lies in the box set by its size and alignment, and scales with its size")
{
    const std::string ttf = file_bytes(HDRVIEW_BUILD_TREE_ASSETS_DIR "/fonts/Roboto/Roboto-Regular.ttf");
    REQUIRE(!ttf.empty());
    const FontLookup fonts = [&ttf](const std::string &)
    { return std::vector<FontFile>{{(const unsigned char *)ttf.data(), 0}}; };

    Annotation a;
    a.shape     = Annotation::Shape::Text;
    a.text      = "HDR";
    a.font_size = 40.f;
    a.points    = {float2{50.f, 40.f}, float2{50.f, 40.f}};
    auto ink    = [&fonts](const Annotation &t, float scale = 1.f)
    {
        auto masks = masks_of(t, scale, fonts);
        REQUIRE(masks.size() == 1);
        return masks[0];
    };
    /// the pixels \p mask touches
    auto extent = [](const CoverageMask &mask)
    {
        Box2i box;
        for (int y = 0; y < mask.box.size().y; ++y)
            for (int x = 0; x < mask.box.size().x; ++x)
                if (mask.coverage(x, y) > 0.f)
                    box.enclose(mask.box.min + int2{x, y});
        return box;
    };

    // the text is not empty, lies within its line, and starts at its anchor
    const CoverageMask once = ink(a);
    const Box2i     box  = extent(once);
    CHECK(total(once) > 300.);
    CHECK(box.min.x >= 50);
    CHECK(box.min.x < 56);
    CHECK(box.min.y >= 40);
    CHECK(box.max.y < 80);

    // twice the size covers four times as much, and a size in screen pixels at twice the zoom is the same size
    Annotation big = a;
    big.font_size  = 80.f;
    CHECK(total(ink(big)) == doctest::Approx(4. * total(once)).epsilon(0.03));
    big.font_size_relative = false;
    CHECK(total(ink(big, 2.f)) == doctest::Approx(total(once)).epsilon(1e-4));

    // aligned by its bottom one line lower, the text covers the same pixels; aligned right, it ends at the anchor
    Annotation low = a;
    low.text_align = VgCommand::TextAlign_Left | VgCommand::TextAlign_Bottom;
    low.p0().y += 40.f;
    CHECK(extent(ink(low)).min == box.min);
    CHECK(total(ink(low)) == doctest::Approx(total(once)));
    Annotation right = a;
    right.text_align = VgCommand::TextAlign_Right | VgCommand::TextAlign_Top;
    CHECK(extent(ink(right)).max.x <= 50);
    CHECK(extent(ink(right)).max.x > 44);

    // a second line is a line lower
    Annotation two = a;
    two.text       = "HDR\nHDR";
    CHECK(total(ink(two)) == doctest::Approx(2. * total(once)).epsilon(1e-4));
    CHECK(extent(ink(two)).max.y == box.max.y + 40);
}
#endif

TEST_CASE("a tool shows a linear color with the sRGB encoding that Dear ImGui expects")
{
    ToolContext ctx;
    ctx.tonemap = [](float4 v) { return v; };
    // sRGB encodes the linear value 0.0331 as 0.2, and we clamp what Dear ImGui's 8 bits cannot represent
    CHECK(ctx.shown_color({0.0331f, 0.f, 4.f, 0.f}) == IM_COL32(51, 0, 255, 255));
}
