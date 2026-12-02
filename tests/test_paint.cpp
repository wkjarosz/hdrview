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
        // straddles four tiles, and the selection cuts the brush off partway into the ones on the right
        const int2   center{64, 64};
        const Box2i  roi{int2{40, 40}, int2{70, 120}};
        const float4 color{0.25f, 0.5f, 0.75f, 1.f};

        StrokeSettings s;
        s.color = color;
        {
            PaintStroke stroke(context(img, roi), hard_brush(10), s, "Brush", center);
            // no statistics start while the stroke is live, however long they are given
            img->chromaticity_bins(Box2i{});
            std::this_thread::sleep_for(std::chrono::milliseconds(n == 3 ? 50 : 0));
            CHECK_FALSE(img->chromaticity_bins(Box2i{})->computed);
            CHECK(stroke.end());
        }
        // and they do once it is over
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

TEST_CASE("One pass of a brush lays down its flow whatever its size and spacing, and opacity caps what more add")
{
    const int2   p{100, 50};
    const float4 color{10.f, 0.f, 0.f, 1.f};
    auto         blank = [] { return test_image(int2{200, 100}, 1, [](int, int, int) { return 2.f; }); };

    StrokeSettings s;
    s.color     = color;
    s.smoothing = false;
    // of the way from the image's 2 to the color's 10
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

                // straight across the pixel, from well before it to well after: within a stamp's share either way,
                // since spaced stamps do not land evenly about it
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

    // however often a stroke goes over a pixel at full flow, it lands at the opacity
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

TEST_CASE("A measurement's length is between its pixels, and its angle counterclockwise from pointing right")
{
    // a 3-4-5 triangle, and up on screen is toward smaller y
    CHECK(Measurement{int2{10, 20}, int2{13, 24}}.length() == doctest::Approx(5.f));
    CHECK(Measurement{int2{10, 20}, int2{15, 20}}.angle() == doctest::Approx(0.f));
    CHECK(Measurement{int2{10, 20}, int2{10, 15}}.angle() == doctest::Approx(90.f));
    CHECK(Measurement{int2{10, 20}, int2{15, 25}}.angle() == doctest::Approx(315.f));
}

TEST_CASE("A line covers the pixels along it, out to half its width and no further, its ends square or rounded")
{
    // along x, 4 wide: whole on the line and a pixel to either side, half two away, nothing beyond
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

    // On a diagonal the end is square to the line, not to the pixel grid: of two pixels equally far from the end,
    // the one ahead of the line is outside it and the one beside the line is inside.
    const float2 c{10.f, 10.f}, d{40.f, 40.f};
    CHECK(shader::line_coverage(c, d, 9.f, 0.f, 0.f, float2{42.f, 42.f}) == 0.f);
    CHECK(shader::line_coverage(c, d, 9.f, 0.f, 0.f, float2{42.f, 38.f}) == 1.f);
    // and turning the line a quarter turn about a point turns what it covers with it
    for (float2 q : {float2{3.f, 1.f}, float2{-2.f, 4.f}, float2{12.f, -3.f}, float2{31.f, 2.4f}})
        CHECK(shader::line_coverage(float2{0.f}, float2{30.f, 0.f}, 4.f, 0.f, 0.f, q) ==
              doctest::Approx(
                  shader::line_coverage(float2{0.f}, float2{0.f, 30.f}, 4.f, 0.f, 0.f, float2{-q.y, q.x})));

    // Grown, as a stroke around it is, it reaches that much further to the side and past its ends alike.
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{25.f, 24.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{25.f, 26.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{43.f, 20.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 4.f, 3.f, 0.f, float2{45.f, 20.f}) == 0.f);
    // A round cap reaches half the width past the end along the line, and falls short of the corner a square one
    // 10 wide and grown to match would fill.
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{44.f, 20.f}) == 1.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{46.f, 20.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 10.f, 0.f, 1.f, float2{44.f, 24.f}) == 0.f);
    CHECK(shader::line_coverage(a, b, 0.f, 5.f, 0.f, float2{44.f, 24.f}) == 1.f);

    // half way between the two, the end reaches where a square one does not and stops short of where a round one does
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

        // a half-transparent color over the pixel now clear leaves it premultiplied, at half the alpha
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

TEST_CASE("A smoothed stroke reaches every mouse position it was given, along a curve between them")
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

    // Through positions an eighth of a turn apart on a circle of radius 60 it follows the circle between them,
    // where the chord a stroke not smoothed takes runs four and a half pixels inside it. Between the positions
    // that have one to either side, that is: the first and last spans have a neighbor less to steer them.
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
        // easing leaves the ends and the middle where they were, and holds back the quarter
        CHECK(gradient_factor(type, false, true, start, end, mid) == doctest::Approx(0.5f));
        CHECK(gradient_factor(type, false, true, start, end, past) == 1.f);
        CHECK(gradient_factor(type, false, true, start, end, float2{20.f, 20.f}) < 0.25f);
    }

    // a linear gradient ignores how far a position is to the side, and goes negative behind the start
    CHECK(gradient_factor(GRADIENT_LINEAR, false, false, start, end, float2{30.f, 99.f}) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_LINEAR, false, false, start, end, before) == doctest::Approx(-0.25f));
    // a radial one sees only the distance from the start
    CHECK(gradient_factor(GRADIENT_RADIAL, false, false, start, end, float2{10.f, 0.f}) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_RADIAL, false, false, start, end, before) == doctest::Approx(0.25f));

    // an angle gradient turns once around the start, counterclockwise as the image is shown, with y down: opposite
    // the end is half way, straight up a quarter, and straight down three
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, before) == doctest::Approx(0.5f));
    const float up   = gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, 0.f});
    const float down = gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, 40.f});
    CHECK(up == doctest::Approx(0.25f));
    CHECK(down == doctest::Approx(0.75f));
    // On the ray toward the end, where a turn completes, it is half way from 1 back to 0, and a pixel to either
    // side it is nearly there: nothing above the ray, with y down, and a whole turn below.
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past) == doctest::Approx(0.5f));
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past - float2{0.f, 1.f}) < 0.01f);
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, past + float2{0.f, 1.f}) > 0.99f);
    // how far from the start makes no difference to it
    CHECK(gradient_factor(GRADIENT_ANGLE, false, false, start, end, float2{10.f, -500.f}) == doctest::Approx(up));

    // the color at a factor is the mix of the two, laid over the sample by the opacity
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

/// The coats \p a lays on a 200 by 150 canvas, at \p scale screen pixels to the image pixel.
std::vector<PaintCoat> coats_of(const Annotation &a, float scale = 1.f, const FontLookup &fonts = {})
{
    return rasterize_vg(to_vg_commands({a}, scale), scale, k_canvas, fonts);
}

double total(const PaintCoat &coat)
{
    double sum = 0.;
    for (int i = 0; i < coat.coverage.num_elements(); ++i) sum += coat.coverage(i);
    return sum;
}

float covered(const PaintCoat &coat, int2 p) { return coat.box.contains(p) ? coat.coverage(p - coat.box.min) : 0.f; }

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
    auto coats         = coats_of(ellipse);
    REQUIRE(coats.size() == 1);
    CHECK(total(coats[0]) == doctest::Approx(pi * 40. * 30.).epsilon(0.005));

    // a circle of radius 30 under a stroke 4 wide, whose width given in screen pixels at twice the zoom is the same
    Annotation circle = shape_between(Annotation::Shape::Ellipse, float2{40.f, 30.f}, float2{100.f, 90.f}, 4.f);
    coats             = coats_of(circle);
    REQUIRE(coats.size() == 1);
    CHECK(total(coats[0]) == doctest::Approx(2. * pi * 30. * 4.).epsilon(0.01));
    circle.stroke_width          = 8.f;
    circle.stroke_width_relative = false;
    CHECK(total(coats_of(circle, 2.f)[0]) == doctest::Approx(total(coats[0])));

    // A rectangle from (10, 10) to (50, 40): the fill stops at its edge, and a stroke 2 wide runs a pixel to
    // either side of it, out to a corner that stays sharp.
    Annotation rect = shape_between(Annotation::Shape::Rect, float2{10.f, 10.f}, float2{50.f, 40.f}, 2.f);
    rect.fill_color = float4{1.f};
    coats           = coats_of(rect);
    REQUIRE(coats.size() == 2);
    CHECK(total(coats[0]) == doctest::Approx(40. * 30.));
    CHECK(covered(coats[0], int2{10, 25}) == 1.f);
    CHECK(covered(coats[0], int2{9, 25}) == 0.f);
    CHECK(covered(coats[1], int2{9, 25}) == 1.f);
    CHECK(covered(coats[1], int2{10, 25}) == 1.f);
    CHECK(covered(coats[1], int2{8, 25}) == 0.f);
    CHECK(covered(coats[1], int2{11, 25}) == 0.f);
    CHECK(covered(coats[1], int2{9, 9}) == 1.f);

    // a line through pixel centers, 4 wide: it stops square at its ends, and fades over the pixel at its side
    coats = coats_of(shape_between(Annotation::Shape::Line, float2{20.5f, 20.5f}, float2{60.5f, 20.5f}, 4.f));
    REQUIRE(coats.size() == 1);
    CHECK(covered(coats[0], int2{20, 20}) == 1.f);
    CHECK(covered(coats[0], int2{19, 22}) == 0.f);
    CHECK(covered(coats[0], int2{19, 20}) == 0.f);
    CHECK(covered(coats[0], int2{40, 22}) == doctest::Approx(0.5f));
    CHECK(covered(coats[0], int2{40, 23}) == 0.f);

    // a shape mirrored about the diagonal covers the mirrored pixels, whichever it is
    Annotation arrow = shape_between(Annotation::Shape::Arrow, float2{10.f, 20.f}, float2{50.f, 70.f}, 3.f);
    Annotation mirrored = arrow;
    for (auto &p : mirrored.points) p = float2{p.y, p.x};
    const auto one = coats_of(arrow), other = coats_of(mirrored);
    REQUIRE(one.size() == 2);
    REQUIRE(other.size() == 2);
    for (size_t c = 0; c < 2; ++c)
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 80; ++x)
                REQUIRE(covered(one[c], int2{x, y}) == doctest::Approx(covered(other[c], int2{y, x})).epsilon(1e-4));

    // a scribble's curve passes through each of its points, and one that is filled is closed to be
    Annotation scribble = shape_between(Annotation::Shape::Freehand, float2{20.5f, 20.5f}, float2{20.5f, 100.5f}, 3.f);
    scribble.points     = {float2{20.5f, 20.5f}, float2{90.5f, 40.5f}, float2{40.5f, 70.5f}, float2{120.5f, 100.5f}};
    scribble.smooth     = true;
    coats               = coats_of(scribble);
    REQUIRE(coats.size() == 1);
    for (const auto &p : scribble.points) CHECK(covered(coats[0], int2{p}) == 1.f);
    // between two of them the curve bows off the chord a polyline would follow
    scribble.smooth = false;
    CHECK(total(coats_of(scribble)[0]) < total(coats[0]));

    scribble.points       = {float2{10.f, 10.f}, float2{50.f, 10.f}, float2{10.f, 50.f}};
    scribble.fill_color   = float4{1.f};
    scribble.stroke_width = 0.f;
    coats                 = coats_of(scribble);
    REQUIRE(coats.size() == 1);
    CHECK(total(coats[0]) == doctest::Approx(800.).epsilon(0.005));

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
    coats = coats_of(ring);
    REQUIRE(coats.size() == 1);
    CHECK(total(coats[0]) == doctest::Approx(pi * 40. * 40.).epsilon(0.005));

    // A closed path's stroke turns the corner at the anchor it begins and ends on as it does the others: a
    // square of corners is covered alike at its first corner and at the one across.
    Annotation square = shape_between(Annotation::Shape::Path, float2{0.f}, float2{0.f}, 8.f);
    square.closed     = true;
    square.points.clear();
    for (float2 corner : {float2{40.5f, 40.5f}, float2{80.5f, 40.5f}, float2{80.5f, 80.5f}, float2{40.5f, 80.5f}})
        square.points.insert(square.points.end(), 3, corner);
    coats = coats_of(square);
    REQUIRE(coats.size() == 1);
    for (int d = 0; d <= 4; ++d)
        CHECK(covered(coats[0], int2{40 - d, 40 - d}) == doctest::Approx(covered(coats[0], int2{80 + d, 80 + d})));
    CHECK(covered(coats[0], int2{38, 38}) == 1.f);

    // A rectangle, an ellipse or a line made a path covers what it did; text and an arrow stay what they are.
    for (auto shape : {Annotation::Shape::Rect, Annotation::Shape::Ellipse, Annotation::Shape::Line})
    {
        CAPTURE(int(shape));
        Annotation was = shape_between(shape, float2{130.3f, 20.6f}, float2{30.4f, 90.2f}, 3.f);
        was.fill_color = shape == Annotation::Shape::Line ? float4{0.f} : float4{1.f, 0.f, 0.f, 1.f};
        // a rectangle's stroke keeps its corners sharp, where a path's rounds them, so this compares the fills
        if (shape == Annotation::Shape::Rect)
            was.stroke_width = 0.f;
        const Annotation now = to_path(was);
        CHECK(now.shape == Annotation::Shape::Path);
        CHECK(now.closed == (shape != Annotation::Shape::Line));
        const auto before = coats_of(was), after = coats_of(now);
        REQUIRE(before.size() == after.size());
        // A tenth of a pixel's coverage: the path's curves are flattened to within a twentieth of a pixel, an
        // ellipse is itself drawn as chords, and a rectangle's corner pixels are shared out by another rule.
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

    // a cubic's flattening ends where the curve does and stays on it: here on the unit circle's quarter arc
    std::vector<float2> arc;
    const float         k = 0.5522847f * 100.f;
    flatten_cubic(arc, float2{100.f, 0.f}, float2{100.f, k}, float2{k, 100.f}, float2{0.f, 100.f});
    REQUIRE(arc.size() > 4);
    CHECK(arc.back() == float2{0.f, 100.f});
    for (size_t i = 0; i < arc.size(); ++i)
    {
        // the cubic itself strays from the circle by 0.03 here; a chord's middle no further from the cubic
        CHECK(length(arc[i]) == doctest::Approx(100.f).epsilon(0.0005));
        if (i > 0)
            CHECK(length(0.5f * (arc[i] + arc[i - 1])) == doctest::Approx(100.f).epsilon(0.001));
    }
}

TEST_CASE("Rasterizing an annotation paints it within the selection and removes it, and undo brings both back")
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

    // nothing of a hidden one is laid, and it stays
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

    // a color half clear goes halfway, and a gray group takes a color's luminance: 0.2126 of red's
    auto gray    = blank(1);
    a.fill_color = float4{1.f, 0.f, 0.f, 0.5f};
    gray->annotations = {a};
    CHECK(rasterize_annotations(context(gray), {0}, 1.f, {}) == 1);
    CHECK(gray->channels[0](40, 50) == doctest::Approx(0.5f * 2.f + 0.5f * 0.2126f).epsilon(1e-4));
}

#ifdef HDRVIEW_BUILD_TREE_ASSETS_DIR
TEST_CASE("Rasterized text sits in the box its size and alignment give it, and scales with its size")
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
        auto coats = coats_of(t, scale, fonts);
        REQUIRE(coats.size() == 1);
        return coats[0];
    };
    /// the pixels \p coat touches
    auto extent = [](const PaintCoat &coat)
    {
        Box2i box;
        for (int y = 0; y < coat.box.size().y; ++y)
            for (int x = 0; x < coat.box.size().x; ++x)
                if (coat.coverage(x, y) > 0.f)
                    box.enclose(coat.box.min + int2{x, y});
        return box;
    };

    // within the line it is set on, starting at its anchor, and not nothing
    const PaintCoat once = ink(a);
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

    // anchored by its bottom a line lower, or by its right edge its own width further along, it is the same ink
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
