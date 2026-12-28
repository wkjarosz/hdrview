//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

// Tests of user annotations, both as the command stream they flatten to and as the geometry that stream
// draws. The tests sweep over every shape, so a shape added later is covered as soon as it is registered.

#include <doctest/doctest.h>

#include "annotations.h"
#include "edit/pen.h"

#include "test_draw_list.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace test_draw;

namespace
{

/// An annotation of shape \p shape, with field values distinct enough to expose a mix-up.
Annotation sample(Annotation::Shape shape)
{
    Annotation a;
    a.shape        = shape;
    a.points       = {float2{10.f, 20.f}, float2{110.f, 70.f}};
    a.stroke_color = float4{1.f, 0.5f, 0.25f, 1.f};
    a.stroke_width = 4.f;
    a.font_size    = 24.f;
    a.text         = "label";
    if (shape == Annotation::Shape::Text)
        a.points = {a.p0()};

    // A scribble is a zigzag across the same extent as the other shapes, so the sweeps can check it for the
    // same properties.
    if (shape == Annotation::Shape::Freehand)
        a.points = {float2{10.f, 20.f}, float2{35.f, 70.f},  float2{60.f, 20.f},
                    float2{85.f, 70.f}, float2{110.f, 20.f}, float2{110.f, 70.f}};

    // A path across the same extent has three anchors, the middle one smooth, each between its two handles.
    // The two outer handles lie off the curve, where a drag leaves them, and are unused while the path is open.
    if (shape == Annotation::Shape::Path)
        a.points = {float2{-50.f, 0.f}, float2{10.f, 20.f},  float2{10.f, 60.f},
                    float2{35.f, 70.f}, float2{60.f, 70.f},  float2{85.f, 70.f},
                    float2{110.f, 60.f}, float2{110.f, 20.f}, float2{300.f, 300.f}};
    return a;
}

/// Every shape, so that a sweep does not list them by hand.
std::vector<Annotation::Shape> all_shapes()
{
    std::vector<Annotation::Shape> shapes;
    for (int i = 0; i < int(Annotation::Shape::COUNT); ++i) shapes.push_back(Annotation::Shape(i));
    return shapes;
}

/// A stand-in for a font: a fixed box per character, proportional to the size.
float2 measure_stand_in(const std::string &, float size, const std::string &text)
{ return float2{0.5f * size * float(text.size()), size}; }

/// Image-to-screen mapping at \p s screen pixels per image pixel.
/**
    It measures text with measure_stand_in(), so a Text annotation has a box and handles, like every other
    shape.
*/
VgTransform scaled_transform(float s)
{
    VgTransform x;
    x.to_screen    = [s](float2 p) { return p * s; };
    x.scale        = s;
    x.measure_text = measure_stand_in;
    return x;
}

} // namespace

TEST_CASE("Every shape flattens to a well-formed command stream")
{
    // The wire format has no per-command length, so the stream parses only if every command has the right
    // argument count. An arity mistake is the likeliest bug in a new shape.
    for (auto shape : all_shapes())
    {
        CAPTURE(annotation_shape_name(shape));

        const std::vector<VgCommand> out = to_vg_commands({sample(shape)}, 1.f);

        REQUIRE(!out.empty());
        for (const auto &c : out)
        {
            CAPTURE(int(c.type));
            const int n = VgCommand::num_floats(c.type);
            REQUIRE(n >= 0); // a command type the interpreter knows
            CHECK(int(c.data.size()) == n);
            CHECK(c.text.empty() == !VgCommand::has_text(c.type));
        }
    }
}

TEST_CASE("Every shape draws within its bounds()")
{
    // This ties bounds() to what is drawn. It catches argument-order mistakes that a command-level check
    // cannot see: Rect takes a corner and an extent, and Ellipse a center and radii. Swapping either puts
    // geometry outside bounds().
    for (auto shape : all_shapes())
    {
        // Text's extent depends on a font, which bounds() cannot access and this test does not load.
        if (shape == Annotation::Shape::Text)
            continue;

        CAPTURE(annotation_shape_name(shape));

        const Annotation a = sample(shape);
        TestDrawList     d;
        draw_vector_overlay(&d.list, to_vg_commands({a}, 1.f), identity_transform(), IM_COL32_WHITE);

        REQUIRE(d.list.VtxBuffer.Size > 0);
        const auto  b   = vertex_bounds(d.list);
        const Box2f box = a.bounds();

        // A stroke straddles the path, so the drawn extent is half a width past the geometry. The mitered corners
        // of the scribble extend further: its edges rise 50 over a run of 25, so a miter is sqrt(5) half widths
        // long. One more pixel of slack is tight enough that a shape drawn in the wrong place or at the wrong
        // size fails.
        const float miter = shape == Annotation::Shape::Freehand ? std::sqrt(5.f) : 1.f;
        const float slack = a.stroke_width * 0.5f * miter + 1.f;
        CHECK(b.min_x >= box.min.x - slack);
        CHECK(b.min_y >= box.min.y - slack);
        CHECK(b.max_x <= box.max.x + slack);
        CHECK(b.max_y <= box.max.y + slack);

        // The drawing also extends to the bounds, so a shape collapsed to a point fails.
        CHECK(b.min_x <= box.min.x + slack);
        CHECK(b.min_y <= box.min.y + slack);
        CHECK(b.max_x >= box.max.x - slack);
        CHECK(b.max_y >= box.max.y - slack);
    }
}

TEST_CASE("A stroke is a screen width, and a font size an image one, unless set otherwise")
{
    // the command stream carries whichever unit each size is set to
    auto kind = [](bool relative)
    { return int(relative ? VgCommand::ScaleKind_Relative : VgCommand::ScaleKind_Absolute); };

    for (auto shape : all_shapes())
        for (bool stroke_relative : {false, true})
            for (bool font_relative : {false, true})
            {
                CAPTURE(annotation_shape_name(shape));
                CAPTURE(stroke_relative);
                CAPTURE(font_relative);

                Annotation a            = sample(shape);
                a.stroke_width_relative = stroke_relative;
                a.font_size_relative    = font_relative;

                int widths = 0, sizes = 0;
                for (const auto &c : to_vg_commands({a}, 1.f))
                {
                    if (c.type == VgCommand::Type::StrokeWidth)
                    {
                        CHECK(c.data[0] == a.stroke_width);
                        CHECK(int(c.data[1]) == kind(stroke_relative));
                        ++widths;
                    }
                    if (c.type == VgCommand::Type::FontSize)
                    {
                        CHECK(c.data[0] == a.font_size);
                        CHECK(int(c.data[1]) == kind(font_relative));
                        ++sizes;
                    }
                }

                // Every shape emits a stroke width or a font size, so the checks above cannot pass by never
                // running.
                CHECK((shape == Annotation::Shape::Text ? sizes : widths) > 0);
            }
}

TEST_CASE("An invisible annotation draws nothing, and does not disturb its neighbors")
{
    for (auto shape : all_shapes())
    {
        CAPTURE(annotation_shape_name(shape));

        Annotation hidden = sample(shape);
        hidden.visible    = false;

        CHECK(to_vg_commands({hidden}, 1.f).empty());

        // A hidden annotation must leave the others unchanged. Because the interpreter carries state between
        // commands, skipping an annotation differs from drawing it transparently.
        const Annotation visible = sample(Annotation::Shape::Rect);
        CHECK(to_vg_commands({hidden, visible}, 1.f).size() == to_vg_commands({visible}, 1.f).size());
    }
}

TEST_CASE("A filled shape draws more than the same shape unfilled")
{
    for (auto shape : all_shapes())
    {
        // Only the closed shapes have an interior to fill.
        if (shape != Annotation::Shape::Rect && shape != Annotation::Shape::Ellipse)
            continue;

        CAPTURE(annotation_shape_name(shape));

        Annotation unfilled = sample(shape);
        Annotation filled   = unfilled;
        filled.fill_color   = float4{0.f, 0.f, 1.f, 1.f};

        TestDrawList a, b;
        draw_vector_overlay(&a.list, to_vg_commands({unfilled}, 1.f), identity_transform(), IM_COL32_WHITE);
        draw_vector_overlay(&b.list, to_vg_commands({filled}, 1.f), identity_transform(), IM_COL32_WHITE);

        CHECK(b.list.VtxBuffer.Size > a.list.VtxBuffer.Size);
    }
}

TEST_CASE("An arrow's head is proportioned in the unit its stroke is measured in")
{
    // The head is a multiple of the stroke width but is expressed in image coordinates, so it is where the
    // zoom is most easily dropped or applied twice. The head must follow the stroke's unit, growing on screen
    // with the image only when the stroke does.
    auto head_width_at = [](float scale, bool relative)
    {
        Annotation a            = sample(Annotation::Shape::Arrow);
        a.stroke_width_relative = relative;
        a.p0()                  = float2{0.f, 0.f};
        a.p1()                  = float2{1000.f, 0.f}; // long, so the head is never clamped by the shaft

        TestDrawList d;
        VgTransform  x = identity_transform();
        x.scale        = scale;
        x.to_screen    = [scale](float2 p) { return p * scale; };
        draw_vector_overlay(&d.list, to_vg_commands({a}, scale), x, IM_COL32_WHITE);

        // The arrow lies along y = 0, so everything off that line is the head or the stroke around it.
        const auto b = vertex_bounds(d.list);
        return b.max_y - b.min_y;
    };

    // With a screen-pixel stroke, the head is the same size on screen at any zoom. If the zoom were dropped,
    // the head would grow with the image; if it were applied twice, the head would shrink.
    CHECK(head_width_at(2.f, false) == doctest::Approx(head_width_at(1.f, false)).epsilon(0.02f));
    CHECK(head_width_at(4.f, false) == doctest::Approx(head_width_at(1.f, false)).epsilon(0.02f));

    // With an image-pixel stroke, the head grows with the image, as the shaft does.
    CHECK(head_width_at(2.f, true) == doctest::Approx(2.f * head_width_at(1.f, true)).epsilon(0.05f));
    CHECK(head_width_at(4.f, true) == doctest::Approx(4.f * head_width_at(1.f, true)).epsilon(0.05f));

    // The head is wider than the shaft, so the checks above measure the head.
    Annotation shaft_only = sample(Annotation::Shape::Line);
    shaft_only.p0()       = float2{0.f, 0.f};
    shaft_only.p1()       = float2{1000.f, 0.f};
    TestDrawList d;
    draw_vector_overlay(&d.list, to_vg_commands({shaft_only}, 1.f), identity_transform(), IM_COL32_WHITE);
    const auto sb = vertex_bounds(d.list);
    CHECK(head_width_at(1.f, false) > (sb.max_y - sb.min_y) * 1.5f);
}

TEST_CASE("Every shape reports a label without being given one")
{
    for (auto shape : all_shapes())
    {
        CAPTURE(annotation_shape_name(shape));

        Annotation a = sample(shape);
        a.label.clear();
        CHECK(!a.display_label().empty());

        a.label = "my label";
        CHECK(a.display_label() == "my label");
    }
}

namespace
{

/// A point on \p a's outline from which moving straight up, toward smaller y, leads away from the shape.
float2 point_on_outline(const Annotation &a)
{
    float2 h[Annotation::MaxHandles];
    annotation_handles(a, h, VgTransform{});
    switch (a.shape)
    {
    // The midpoint of the bounding box's top edge lies on a rectangle's side and at an ellipse's topmost point.
    case Annotation::Shape::Rect:
    case Annotation::Shape::Ellipse: return h[4];
    case Annotation::Shape::Line:
    case Annotation::Shape::Arrow: return (h[0] + h[1]) * 0.5f;
    // a path's first anchor, which the curve leaves downward
    case Annotation::Shape::Path: return a.points[1];
    // a scribble's first point, at the top of its box, or a string's anchor, at the top of its box
    default: return a.p0();
    }
}

constexpr float k_slop = 4.f;

/// Which side of a boxed shape's extent its handle \p i moves along each axis: -1 the low, 1 the high, 0 neither.
/**
    Handles are in annotation_handles() order: the corners (lo, hi.x/lo.y, hi, lo.x/hi.y), then the midpoints
    of the top, right, bottom and left edges.
*/
int2 held_side(int i)
{
    static constexpr int x[8] = {-1, 1, 1, -1, 0, 1, 0, -1};
    static constexpr int y[8] = {-1, -1, 1, 1, -1, 0, 1, 0};
    return int2{x[i], y[i]};
}

} // namespace

TEST_CASE("Every shape is hit within its tolerance and not beyond, unless it is hidden or locked")
{
    // The slop and half the stroke width widen every shape, both in screen pixels, so a miss by the same few
    // pixels has the same result at any zoom. A stroke in image pixels widens the shape with the zoom. Later
    // annotations draw over earlier ones, so the topmost is picked. A hidden or locked annotation is skipped
    // and does not shield the one behind it.
    for (auto shape : all_shapes())
        for (bool stroke_relative : {false, true})
            for (float scale : {0.25f, 1.f, 8.f})
            {
                CAPTURE(annotation_shape_name(shape));
                CAPTURE(stroke_relative);
                CAPTURE(scale);

                Annotation a            = sample(shape);
                a.stroke_width_relative = stroke_relative;
                const auto   x          = scaled_transform(scale);
                const float  tol        = k_slop + 0.5f * a.stroke_width * (stroke_relative ? scale : 1.f);
                const float2 on         = x.to_screen(point_on_outline(a));
                const float2 inside     = on - float2{0.f, tol - 1.f};
                const float2 beyond     = on - float2{0.f, 1.5f * tol};

                CHECK(annotation_at({a}, inside, x, k_slop) == 0);
                CHECK(annotation_at({a}, beyond, x, k_slop) == -1);
                CHECK(annotation_at({a, a}, inside, x, k_slop) == 1);

                Annotation hidden = a, locked = a;
                hidden.visible = false;
                locked.locked  = true;
                for (const Annotation &out_of_reach : {hidden, locked})
                {
                    CHECK(annotation_at({out_of_reach}, inside, x, k_slop) == -1);
                    CHECK(annotation_at({a, out_of_reach}, inside, x, k_slop) == 0);
                }
            }
}

TEST_CASE("A shape is hit through its middle only once it is filled")
{
    // Otherwise an unfilled outline would capture every click inside it, and the shape behind it would be
    // unreachable.
    for (auto shape : all_shapes())
    {
        // only shapes with an interior; a line's middle is the line itself
        if (shape != Annotation::Shape::Rect && shape != Annotation::Shape::Ellipse)
            continue;

        CAPTURE(annotation_shape_name(shape));

        Annotation   a      = sample(shape);
        const float2 middle = (a.p0() + a.p1()) * 0.5f;
        const auto   x      = identity_transform();

        CHECK(annotation_at({a}, middle, x, k_slop) == -1);

        a.fill_color = float4{0.f, 0.f, 1.f, 1.f};
        CHECK(annotation_at({a}, middle, x, k_slop) == 0);
    }
}

TEST_CASE("Every handle can be grabbed anywhere it is drawn, at any zoom")
{
    // Hit testing and drawing use the same handle list, so this checks that both apply the transform the same
    // way. A handle is drawn as a square of the hit radius, so the hit test must use the square. A circular
    // test would miss the square's corners, where users aim at a corner handle, and the click would go to
    // whatever is underneath.
    constexpr float radius = 6.f;
    const float     e = radius - 0.5f, o = radius + 0.5f; //< just inside the square, and just outside it

    for (auto shape : all_shapes())
        for (float scale : {0.5f, 1.f, 4.f})
        {
            CAPTURE(annotation_shape_name(shape));
            CAPTURE(scale);

            const Annotation a = sample(shape);
            const auto       x = scaled_transform(scale);

            float2    h[Annotation::MaxHandles];
            const int count = annotation_handles(a, h, x);
            // a path has none of these; path_point_at() picks its anchors and handles
            CHECK(count == (shape == Annotation::Shape::Text                                        ? 4
                            : shape == Annotation::Shape::Line || shape == Annotation::Shape::Arrow ? 2
                            : shape == Annotation::Shape::Path                                      ? 0
                                                                                                    : 8));

            for (int i = 0; i < count; ++i)
            {
                CAPTURE(i);
                const float2 at = x.to_screen(h[i]);
                for (float2 inside : {float2{0.f, 0.f}, float2{-e, -e}, float2{e, -e}, float2{e, e}, float2{-e, e}})
                {
                    CAPTURE(inside.x);
                    CAPTURE(inside.y);
                    CHECK(handle_at(a, at + inside, x, radius) == i);
                }
                // past each side the square ends, though a neighbor's may begin there
                for (float2 outside : {float2{-o, 0.f}, float2{o, 0.f}, float2{0.f, -o}, float2{0.f, o}})
                {
                    CAPTURE(outside.x);
                    CAPTURE(outside.y);
                    CHECK(handle_at(a, at + outside, x, radius) != i);
                }
            }

            // A point far from every handle hits none, so handle_at() does not simply return a handle every
            // time.
            CHECK(handle_at(a, x.to_screen(float2{500.f, 500.f}), x, radius) == -1);
        }
}

TEST_CASE("A dragged handle follows the cursor, and the opposite side stays fixed")
{
    // Corners and endpoints follow both cursor coordinates; an edge midpoint follows only the one across its
    // edge and stays centered along it. A resize pivots about the side not being dragged, which stays put even
    // when the drag carries the handle past it and turns the shape inside out. That renumbers the handles, so
    // each step continues from the index the previous step returned, as a continuing drag does.
    const auto x = scaled_transform(1.f);

    for (auto shape : all_shapes())
    {
        CAPTURE(annotation_shape_name(shape));

        // path points move by their own rules, which the path test checks
        if (shape == Annotation::Shape::Path)
            continue;

        const Annotation before = sample(shape);
        float2           h[Annotation::MaxHandles];
        const int        count = annotation_handles(before, h, x);
        REQUIRE(count > 0);

        for (int i = 0; i < count; ++i)
        {
            CAPTURE(i);

            // a small move, crossing nothing; and out past the far side, back through it, and out the other way
            const std::vector<std::vector<float2>> drags{
                {h[i] + float2{5.f, 3.f}}, {float2{300.f, 250.f}, float2{-200.f, -150.f}, float2{60.f, 45.f}}};

            for (const auto &drag : drags)
            {
                Annotation a     = before;
                int        index = i;
                for (float2 to : drag)
                {
                    CAPTURE(to.x);
                    CAPTURE(to.y);

                    // Glyphs cannot be stretched, so a string's box keeps its aspect ratio. Its height follows
                    // the cursor, and the corner opposite the handle stays fixed. The box lies on the cursor's
                    // side of that corner, and the returned index names the corner under the cursor.
                    if (shape == Annotation::Shape::Text)
                    {
                        float2 lo0, extent0;
                        REQUIRE(text_extent(before, x, lo0, extent0));
                        const float2 fixed{i == 0 || i == 3 ? lo0.x + extent0.x : lo0.x,
                                           i == 0 || i == 1 ? lo0.y + extent0.y : lo0.y};

                        index = move_annotation_handle(a, index, to, x);
                        REQUIRE(index >= 0);
                        REQUIRE(index < 4);

                        float2 lo, extent;
                        REQUIRE(text_extent(a, x, lo, extent));
                        const float ratio = std::abs(to.y - fixed.y) / extent0.y;
                        CHECK(extent.y == doctest::Approx(std::abs(to.y - fixed.y)));
                        CHECK(extent.x == doctest::Approx(extent0.x * ratio));
                        CHECK(a.font_size == doctest::Approx(before.font_size * ratio));
                        CHECK(lo.x == doctest::Approx(to.x >= fixed.x ? fixed.x : fixed.x - extent.x));
                        CHECK(lo.y == doctest::Approx(to.y >= fixed.y ? fixed.y : fixed.y - extent.y));

                        const int2 side = held_side(index);
                        CHECK((side.x < 0 ? lo.x + extent.x : lo.x) == doctest::Approx(fixed.x));
                        CHECK((side.y < 0 ? lo.y + extent.y : lo.y) == doctest::Approx(fixed.y));
                        continue;
                    }

                    index = move_annotation_handle(a, index, to, x);
                    REQUIRE(index >= 0);
                    REQUIRE(index < count);

                    float2 after[Annotation::MaxHandles];
                    REQUIRE(annotation_handles(a, after, x) == count);

                    if (!before.boxed())
                    {
                        // an endpoint keeps its index however the line turns, and the other endpoint stays put
                        CHECK(index == i);
                        CHECK(after[i].x == doctest::Approx(to.x));
                        CHECK(after[i].y == doctest::Approx(to.y));
                        CHECK(after[1 - i].x == doctest::Approx(h[1 - i].x));
                        CHECK(after[1 - i].y == doctest::Approx(h[1 - i].y));
                        continue;
                    }

                    // the handle at the returned index is at the cursor along each free axis, and where it
                    // started along the other
                    const int2 side = held_side(i);
                    CHECK(after[index].x == doctest::Approx(side.x ? to.x : h[i].x));
                    CHECK(after[index].y == doctest::Approx(side.y ? to.y : h[i].y));

                    // the box spans from the fixed side to the cursor, and an axis not dragged keeps both sides
                    const Box2f box0 = before.bounds(), box = a.bounds();
                    for (int k = 0; k < 2; ++k)
                    {
                        CAPTURE(k);
                        const float pivot = side[k] < 0 ? box0.max[k] : box0.min[k];
                        CHECK(box.min[k] == doctest::Approx(side[k] ? std::min(pivot, to[k]) : box0.min[k]));
                        CHECK(box.max[k] == doctest::Approx(side[k] ? std::max(pivot, to[k]) : box0.max[k]));
                    }

                    // Every point keeps its relative position in the box, so a scribble's whole path moves with
                    // it. Rect and Ellipse, whose points are the box's corners, come back with p0 the low corner.
                    REQUIRE(a.points.size() == before.points.size());
                    for (size_t p = 0; p < a.points.size(); ++p)
                    {
                        CAPTURE(p);
                        const float2 t0 = (before.points[p] - box0.min) / (box0.max - box0.min);
                        const float2 t  = (a.points[p] - box.min) / (box.max - box.min);
                        CHECK(t.x == doctest::Approx(t0.x).epsilon(1e-4));
                        CHECK(t.y == doctest::Approx(t0.y).epsilon(1e-4));
                    }
                }
            }
        }
    }
}

namespace
{

/// Compare every field, so a field the serializer omits shows up as a difference.
bool same(const Annotation &a, const Annotation &b)
{
    return a.shape == b.shape && a.points == b.points && a.stroke_color == b.stroke_color &&
           a.fill_color == b.fill_color && a.stroke_width == b.stroke_width && a.font_size == b.font_size &&
           a.font_face == b.font_face && a.text_align == b.text_align && a.text == b.text && a.label == b.label &&
           a.smooth == b.smooth && a.closed == b.closed && a.whole == b.whole && a.angle == b.angle &&
           a.visible == b.visible && a.locked == b.locked && a.stroke_width_relative == b.stroke_width_relative &&
           a.font_size_relative == b.font_size_relative;
}

} // namespace

TEST_CASE("Every shape reads back unchanged from a session file")
{
    for (auto shape : all_shapes())
    {
        CAPTURE(annotation_shape_name(shape));

        // We set every field away from its default, so a field the serializer omits reads back as the default
        // and fails.
        Annotation a            = sample(shape);
        a.fill_color            = float4{0.25f, 0.5f, 0.75f, 0.5f};
        a.text_align            = VgCommand::TextAlign_Right | VgCommand::TextAlign_Bottom;
        a.label                 = "a label of its own";
        a.visible               = false;
        a.locked                = true;
        a.stroke_width          = 7.5f;
        a.font_size             = 31.f;
        a.font_face             = "mono-bold";
        a.smooth                = true;
        a.closed                = true;
        a.whole                 = true;
        a.angle                 = 0.75f;
        a.stroke_width_relative = true;
        a.font_size_relative    = false;

        const Annotation b = json(a).get<Annotation>();
        CHECK(same(a, b));
    }
}

TEST_CASE("Two annotations are equal only when every field saved in a session is equal")
{
    // With every field away from its default, removing any one key from the JSON must give an annotation that
    // compares unequal. The round trip above ties the keys to the fields, so this checks operator== on each.
    Annotation a            = sample(Annotation::Shape::Path);
    a.fill_color            = float4{0.25f, 0.5f, 0.75f, 0.5f};
    a.text_align            = VgCommand::TextAlign_Right | VgCommand::TextAlign_Bottom;
    a.label                 = "a label of its own";
    a.visible               = false;
    a.locked                = true;
    a.stroke_width          = 7.5f;
    a.font_size             = 31.f;
    a.font_face             = "mono-bold";
    a.smooth                = true;
    a.closed                = true;
    a.whole                 = true;
    a.angle                 = 0.75f;
    a.stroke_width_relative = true;
    a.font_size_relative    = false;

    const json whole = a;
    CHECK(whole.get<Annotation>() == a);
    for (const auto &field : whole.items())
    {
        CAPTURE(field.key());
        json without = whole;
        without.erase(field.key());
        CHECK(without.get<Annotation>() != a);
    }
}

TEST_CASE("A field missing from a session file reads as its default")
{
    // An older session file may hold only the shape. Every missing field must read back as a new
    // annotation's default, not as whatever the variable held.
    json j     = json::object();
    j["shape"] = "ellipse";

    Annotation       a = j.get<Annotation>();
    const Annotation d;

    CHECK(a.shape == Annotation::Shape::Ellipse);
    CHECK(a.stroke_color == d.stroke_color);
    CHECK(a.stroke_width == d.stroke_width);
    CHECK(a.visible == d.visible);
    CHECK(a.locked == d.locked);
    CHECK(a.text.empty());
    CHECK(a.label.empty());
}

TEST_CASE("An unknown shape name reads as the default shape")
{
    // A session from a newer HDRView may name a shape this version lacks. Reading it as the default shape
    // preserves the rest of the annotation, instead of dropping it or reading past the table.
    json j     = json::object();
    j["shape"] = "no-such-shape";
    j["width"] = 5.f;

    const Annotation a = j.get<Annotation>();
    CHECK(int(a.shape) >= 0);
    CHECK(int(a.shape) < int(Annotation::Shape::COUNT));
    CHECK(a.stroke_width == doctest::Approx(5.f));
}

TEST_CASE("Simplifying a scribble drops only points within the tolerance")
{
    // We check distance, not point count: every dropped point must lie within the tolerance of what remains.
    auto distance_to_path = [](float2 p, const std::vector<float2> &path)
    {
        float best = FLT_MAX;
        for (size_t i = 1; i < path.size(); ++i)
        {
            const float2 a = path[i - 1], b = path[i];
            const float2 ab = b - a;
            const float  l2 = dot(ab, ab);
            const float  t  = l2 > 0.f ? std::clamp(dot(p - a, ab) / l2, 0.f, 1.f) : 0.f;
            best            = std::min(best, length(p - (a + ab * t)));
        }
        return best;
    };

    // a diagonal with a wobble that a tolerance either keeps or drops
    std::vector<float2> path;
    for (int i = 0; i <= 200; ++i) path.push_back(float2{float(i), float(i) + ((i % 2) ? 0.4f : -0.4f)});

    for (float tolerance : {0.1f, 1.f, 5.f})
    {
        CAPTURE(tolerance);
        const auto simplified = simplify_polyline(path, tolerance);

        REQUIRE(simplified.size() >= 2);
        CHECK(simplified.front() == path.front()); // the ends are never dropped
        CHECK(simplified.back() == path.back());
        CHECK(simplified.size() <= path.size());

        for (const auto &p : path)
        {
            CAPTURE(p.x);
            CHECK(distance_to_path(p, simplified) <= tolerance + 1e-3f);
        }
    }

    // A tolerance larger than the wobble collapses the path to the diagonal...
    CHECK(simplify_polyline(path, 5.f).size() < 10);
    // ...and a smaller one does not, so the check above measures the tolerance, not just shrinkage.
    CHECK(simplify_polyline(path, 0.1f).size() > 100);

    // A zero tolerance or a two-point path comes back unchanged.
    CHECK(simplify_polyline(path, 0.f).size() == path.size());
    CHECK(simplify_polyline({float2{0.f, 0.f}, float2{1.f, 1.f}}, 10.f).size() == 2);
}

TEST_CASE("A scribble is hit on its path, not anywhere inside its box")
{
    // The box test is only a first pass. A click in the gap between two strokes is inside the box but must
    // miss, or a scribble would capture every click inside its bounding box.
    Annotation a = sample(Annotation::Shape::Freehand);
    const auto x = identity_transform();

    // On the path.
    CHECK(annotation_at({a}, a.points[1], x, k_slop) == 0);

    // This point is well inside the box, in the trough between two legs of the zigzag: above the low vertex
    // at points[1], and between the peaks on either side of it.
    const Box2f  box = a.bounds();
    const float2 gap{a.points[1].x, box.min.y + 5.f};
    REQUIRE(gap.x > box.min.x);
    REQUIRE(gap.x < box.max.x);
    REQUIRE(gap.y < box.max.y);
    CHECK(annotation_at({a}, gap, x, k_slop) == -1);

    // This point is just outside the box but within the tolerance of the stroke at its edge. The rejection
    // test must widen the box by the same tolerance as the segments, or this click would miss.
    CHECK(annotation_at({a}, a.points.front() - float2{3.f, 0.f}, x, k_slop) == 0);

    // Outside the box entirely.
    CHECK(annotation_at({a}, float2{500.f, 500.f}, x, k_slop) == -1);
}

TEST_CASE("A smoothed scribble is a curve through the stroke that was drawn")
{
    // We check three properties, because no single one suffices: a curve can pass through every point yet
    // jump between them, or be continuous yet bulge far from the stroke.
    Annotation a = sample(Annotation::Shape::Freehand);
    a.smooth     = true;

    const auto path = annotation_path(a);
    REQUIRE(path.size() > a.points.size()); // sampled, not returned unchanged

    float longest = 0.f;
    for (size_t i = 1; i < a.points.size(); ++i) longest = std::max(longest, length(a.points[i] - a.points[i - 1]));
    REQUIRE(longest > 0.f);

    // The curve interpolates: every drawn point lies on it.
    for (const auto &p : a.points)
    {
        CAPTURE(p.x);
        float best = FLT_MAX;
        for (const auto &q : path) best = std::min(best, length(q - p));
        CHECK(best < 1e-3f);
    }

    // The curve starts and ends where the stroke does.
    CHECK(length(path.front() - a.points.front()) < 1e-4f);
    CHECK(length(path.back() - a.points.back()) < 1e-4f);

    // The curve is continuous: consecutive samples are a fraction of a span's length apart, with no jumps.
    for (size_t i = 1; i < path.size(); ++i)
    {
        CAPTURE(i);
        CHECK(length(path[i] - path[i - 1]) <= 0.25f * longest);
    }

    // The curve stays close to the stroke. The bound is well above the actual deviation and well below twice
    // it.
    for (const auto &q : path)
    {
        float best = FLT_MAX;
        for (size_t i = 1; i < a.points.size(); ++i)
        {
            const float2 s = a.points[i - 1], e = a.points[i], se = e - s;
            const float  l2 = dot(se, se);
            const float  t  = l2 > 0.f ? std::clamp(dot(q - s, se) / l2, 0.f, 1.f) : 0.f;
            best            = std::min(best, length(q - (s + se * t)));
        }
        CHECK(best <= 0.09f * longest);
    }
}

TEST_CASE("Smoothing draws a scribble as cubics and leaves other shapes unchanged")
{
    Annotation straight = sample(Annotation::Shape::Freehand);
    Annotation curved   = straight;
    curved.smooth       = true;

    // Only a scribble is smoothed; the flag has no effect on other shapes.
    for (auto shape : all_shapes())
    {
        if (shape == Annotation::Shape::Freehand)
            continue;

        CAPTURE(annotation_shape_name(shape));
        Annotation a = sample(shape), b = a;
        b.smooth = true;
        CHECK(to_vg_commands({a}, 1.f).size() == to_vg_commands({b}, 1.f).size());
        CHECK(annotation_path(a) == annotation_path(b));
    }

    // A smooth scribble is emitted as one cubic per span instead of as line segments.
    const auto flat   = to_vg_commands({straight}, 1.f);
    const auto bezier = to_vg_commands({curved}, 1.f);
    auto       count  = [](const std::vector<VgCommand> &cmds, VgCommand::Type t)
    {
        int n = 0;
        for (const auto &c : cmds)
            if (c.type == t)
                ++n;
        return n;
    };
    CHECK(count(flat, VgCommand::Type::LineTo) == int(straight.points.size()) - 1);
    CHECK(count(flat, VgCommand::Type::BezierTo) == 0);
    CHECK(count(bezier, VgCommand::Type::BezierTo) == int(curved.points.size()) - 1);
    CHECK(count(bezier, VgCommand::Type::LineTo) == 0);
}

TEST_CASE("A smoothed scribble is hit on the curve, not on the polyline")
{
    // Hit testing uses the same path as drawing, so a curve that bows away from the chord between two points
    // is hit where it is drawn, not where the polyline would be.
    Annotation a   = sample(Annotation::Shape::Freehand);
    a.smooth       = true;
    a.stroke_width = 1.f; // a thin stroke, so the tolerance cannot hide a mismatch

    const auto x    = identity_transform();
    const auto path = annotation_path(a);

    // Every point of the drawn curve is on the annotation.
    for (size_t i = 0; i < path.size(); i += 3)
    {
        CAPTURE(i);
        CHECK(annotation_at({a}, path[i], x, 1.f) == 0);
    }
}

TEST_CASE("A text annotation is hit over its glyphs, not only at its anchor")
{
    // The anchor is only where a string starts, so hit testing must measure the string. The measure here
    // stands in for a font, with a fixed box per character.
    Annotation a = sample(Annotation::Shape::Text);
    a.text       = "a caption";
    a.font_size  = 20.f;
    a.points     = {float2{100.f, 100.f}};

    const float2 glyph{10.f, 20.f};
    auto         x = identity_transform();
    x.measure_text = [glyph](const std::string &, float, const std::string &text)
    { return float2{glyph.x * float(text.size()), glyph.y}; };

    const float2 extent = float2{glyph.x * float(a.text.size()), glyph.y};

    for (int align : {VgCommand::TextAlign_Left | VgCommand::TextAlign_Top,
                      VgCommand::TextAlign_Center | VgCommand::TextAlign_Middle,
                      VgCommand::TextAlign_Right | VgCommand::TextAlign_Bottom})
    {
        CAPTURE(align);
        a.text_align = align;

        // Wherever the alignment puts the box, its middle is on the annotation and a point well outside
        // it is not.
        const float2 lo     = aligned_text_pos(a.p0(), extent, align);
        const float2 middle = lo + extent * 0.5f;
        CHECK(annotation_at({a}, middle, x, k_slop) == 0);
        CHECK(annotation_at({a}, lo + extent + float2{50.f, 50.f}, x, k_slop) == -1);

        // The far end of a long string also hits, which a test of the anchor alone would miss.
        CHECK(annotation_at({a}, lo + float2{extent.x - 1.f, extent.y * 0.5f}, x, k_slop) == 0);
    }

    // Without measure_text, a click on the anchor still hits.
    auto blind = identity_transform();
    CHECK(annotation_at({a}, a.p0(), blind, k_slop) == 0);
}

TEST_CASE("Resizing a text annotation's box scales the size it is drawn at")
{
    // Glyphs cannot be stretched, so a box drag must change the font size. We use a zoomed transform because
    // the box is in image pixels and a font size may be in screen pixels; a scale of one would hide the
    // conversion between them.
    constexpr float zoom = 2.f;
    const auto      x    = scaled_transform(zoom);

    for (bool relative : {true, false})
    {
        CAPTURE(relative);

        Annotation a         = sample(Annotation::Shape::Text);
        a.text               = "caption";
        a.font_size          = 20.f;
        a.font_size_relative = relative;
        a.points             = {float2{100.f, 100.f}};
        a.text_align         = VgCommand::TextAlign_Left | VgCommand::TextAlign_Top;

        float2    handles[Annotation::MaxHandles];
        const int count = annotation_handles(a, handles, x);
        REQUIRE(count == 4); // only the corners, since an edge drag would stretch the text

        // Without a font measure there is no box, and so no handles.
        CHECK(annotation_handles(a, handles, VgTransform{}) == 0);

        // A size in image pixels gives a box of that height on the image, which scales on screen with the
        // zoom. A size in screen pixels gives a box of that height on screen at any zoom.
        for (float z : {0.25f, 1.f, zoom, 8.f})
        {
            CAPTURE(z);
            float2 lo_z, extent_z;
            REQUIRE(text_extent(a, scaled_transform(z), lo_z, extent_z));
            const float screen_height = a.font_size * (relative ? z : 1.f);
            CHECK(extent_z.y * z == doctest::Approx(screen_height));
            CHECK(extent_z.x * z == doctest::Approx(0.5f * screen_height * float(a.text.size())));
        }

        float2 lo, extent;
        REQUIRE(text_extent(a, x, lo, extent));

        // Dragging the low corner up and left to double the box's height doubles the font size.
        const float2 fixed = lo + extent;
        move_annotation_handle(a, 0, float2{lo.x, fixed.y - 2.f * extent.y}, x);
        CHECK(a.font_size == doctest::Approx(40.f));

        // The corner opposite the dragged one stays fixed.
        float2 lo2, extent2;
        REQUIRE(text_extent(a, x, lo2, extent2));
        CHECK((lo2 + extent2).x == doctest::Approx(fixed.x));
        CHECK((lo2 + extent2).y == doctest::Approx(fixed.y));

        // Shrinking works the same way.
        move_annotation_handle(a, 0, float2{lo2.x, (lo2 + extent2).y - 0.5f * extent2.y}, x);
        CHECK(a.font_size == doctest::Approx(20.f));
    }
}

TEST_CASE("Text is baked at a handful of sizes, and at the same one however far it is zoomed")
{
    // Dear ImGui rasterizes a font into its atlas at each requested size, so we quantize the size and scale the
    // glyphs by the remainder. The baked sizes must be few and bounded, and must not depend on the zoom.
    // Otherwise zooming would rasterize a new set every frame, and the text would jump between sizes.
    // text_baked_size() takes no zoom, so this test checks the first property. The box test above checks the
    // second, since the box follows the zoom only as the font size's unit specifies.
    std::set<float> baked_sizes;

    for (float size = 0.1f; size < 20000.f; size *= 1.05f)
    {
        CAPTURE(size);

        const float baked = text_baked_size(size);
        baked_sizes.insert(baked);

        // never larger than the cap, which bounds the cost at large sizes
        CHECK(baked <= 128.f);
        CHECK(baked >= 1.f);

        // Below the cap, the baked size is at least the requested size, so text is scaled down, not up.
        if (size <= 128.f)
            CHECK(baked >= std::max(1.f, size));
    }

    // a handful of sizes: powers of two from 1 to the cap
    CHECK(baked_sizes.size() <= 8);
    CHECK(baked_sizes.size() > 1);
}

namespace
{

/// How far \p p is from the polyline \p line.
float distance_to(const std::vector<float2> &line, float2 p)
{
    float least = 1e30f;
    for (size_t i = 1; i < line.size(); ++i)
    {
        const float2 along = line[i] - line[i - 1];
        const float  len2  = dot(along, along);
        const float  t     = len2 > 0.f ? std::clamp(dot(p - line[i - 1], along) / len2, 0.f, 1.f) : 0.f;
        least              = std::min(least, length(p - (line[i - 1] + along * t)));
    }
    return least;
}

/// Distance between two curves: the largest distance from a point of either to the other.
float apart(const std::vector<float2> &one, const std::vector<float2> &other)
{
    float most = 0.f;
    for (const auto &p : one) most = std::max(most, distance_to(other, p));
    for (const auto &p : other) most = std::max(most, distance_to(one, p));
    return most;
}

} // namespace

TEST_CASE("A path's anchors and handles are moved, added and removed without disturbing the rest of its curve")
{
    const Annotation path = sample(Annotation::Shape::Path);
    const auto       x    = scaled_transform(2.f);
    REQUIRE(path_anchor_count(path) == 3);
    CHECK(path_span_count(path) == 2);

    // an open path runs from its first anchor to its last; a closed one has one more span back to the first
    const auto drawn = annotation_path(path);
    CHECK(drawn.front() == float2{10.f, 20.f});
    CHECK(drawn.back() == float2{110.f, 20.f});
    Annotation closed = path;
    closed.closed     = true;
    CHECK(path_span_count(closed) == 3);
    CHECK(annotation_path(closed).back() == float2{10.f, 20.f});
    CHECK(annotation_path(closed).size() > drawn.size());

    // an anchor inserted anywhere on any span lies on the curve and leaves it unchanged
    for (int span : {0, 1, 2})
        for (float t : {0.1f, 0.5f, 0.8f})
        {
            CAPTURE(span);
            CAPTURE(t);
            Annotation split = closed;
            const int  added = insert_path_anchor(split, span, t);
            CHECK(added == span + 1);
            REQUIRE(path_anchor_count(split) == 4);
            CHECK(apart(annotation_path(split), annotation_path(closed)) < 0.1f);
            CHECK(distance_to(annotation_path(closed), split.points[size_t(added) * 3 + 1]) < 0.1f);
            // removing it again restores the original anchors, though not their adjacent handles
            REQUIRE(remove_path_anchor(split, added));
            for (int k = 0; k < 3; ++k) CHECK(split.points[size_t(k) * 3 + 1] == closed.points[size_t(k) * 3 + 1]);
        }
    // Simplifying removes the anchors whose removal adds the least error. An anchor just inserted on a span is
    // removed first, and the curve returns to what it was.
    for (int span : {0, 1, 2})
    {
        CAPTURE(span);
        Annotation split = closed;
        insert_path_anchor(split, span, 0.35f);
        CHECK(simplify_path(split, 3) == 1);
        CHECK(path_anchor_count(split) == 3);
        CHECK(apart(annotation_path(split), annotation_path(closed)) < 0.1f);
        for (int k = 0; k < 3; ++k) CHECK(split.points[size_t(k) * 3 + 1] == closed.points[size_t(k) * 3 + 1]);
    }
    // asked for its current span count it removes nothing, and asked for one span it keeps the two ends
    Annotation simplified = path;
    CHECK(simplify_path(simplified, 2) == 0);
    CHECK(simplify_path(simplified, 1) == 1);
    CHECK(path_anchor_count(simplified) == 2);
    CHECK(simplified.points[1] == path.points[1]);
    CHECK(simplified.points[4] == path.points[7]);

    // corners are never removed, so a rectangle keeps all four
    Annotation corners = to_path(sample(Annotation::Shape::Rect));
    CHECK(simplify_path(corners, 1) == 0);
    CHECK(path_anchor_count(corners) == 4);

    // A smooth scribble's sixty spans reduce to the requested number, with the same two ends. The fewer spans
    // remain, the further the curve moves, but five spans (a twelfth) stay within half a pixel and one does not.
    Annotation wave;
    wave.shape  = Annotation::Shape::Freehand;
    wave.smooth = true;
    wave.points.clear();
    for (int i = 0; i <= 60; ++i) wave.points.push_back(float2{10.f + 5.f * i, 100.f + 40.f * std::sin(0.105f * i)});
    const Annotation dense    = to_path(wave);
    const auto       as_drawn = annotation_path(dense);
    float            before   = 0.f;
    for (int spans : {45, 20, 5, 1})
    {
        CAPTURE(spans);
        Annotation few = dense;
        CHECK(simplify_path(few, spans) == 60 - spans);
        CHECK(path_span_count(few) == spans);
        CHECK(few.points[1] == wave.points.front());
        CHECK(few.points[few.points.size() - 2] == wave.points.back());
        const float strayed = apart(annotation_path(few), as_drawn);
        CHECK(strayed >= before);
        CHECK((spans == 1 ? strayed > 0.5f : strayed < 0.5f));
        before = strayed;
    }

    // a path has at least two anchors
    Annotation shrunk = path;
    CHECK(remove_path_anchor(shrunk, 0));
    CHECK_FALSE(remove_path_anchor(shrunk, 0));
    CHECK(path_anchor_count(shrunk) == 2);

    // moving an anchor moves its handles
    Annotation moved = path;
    move_path_point(moved, 4, float2{40.f, 90.f});
    for (int i : {3, 4, 5}) CHECK(moved.points[size_t(i)] - path.points[size_t(i)] == float2{-20.f, 20.f});
    for (int i : {0, 1, 2, 6, 7, 8}) CHECK(moved.points[size_t(i)] == path.points[size_t(i)]);

    // Moving a handle rotates the opposite one to stay collinear through the anchor, at its own length. Without
    // mirroring, the opposite handle stays put.
    moved = path;
    move_path_point(moved, 5, float2{60.f, 100.f});
    CHECK(moved.points[5] == float2{60.f, 100.f});
    CHECK(moved.points[3].x == doctest::Approx(60.f));
    CHECK(moved.points[3].y == doctest::Approx(70.f - 25.f));
    moved = path;
    move_path_point(moved, 5, float2{60.f, 100.f}, false);
    CHECK(moved.points[3] == path.points[3]);

    // pulled out of an anchor, the two handles are reflections of each other through it
    pull_path_handles(moved, 1, float2{70.f, 80.f});
    CHECK(moved.points[5] == float2{70.f, 80.f});
    CHECK(moved.points[3] == float2{50.f, 60.f});

    // A click picks the anchor under it, and a handle only of the selected anchor. An open path's outer handles
    // do not shape the curve and cannot be picked.
    CHECK(path_point_at(path, x.to_screen(float2{60.f, 70.f}) + float2{3.f, -3.f}, x, 4.f, -1) == 4);
    CHECK(path_point_at(path, x.to_screen(float2{60.f, 70.f}) + float2{6.f, 0.f}, x, 4.f, -1) == -1);
    CHECK(path_point_at(path, x.to_screen(float2{85.f, 70.f}), x, 4.f, -1) == -1);
    CHECK(path_point_at(path, x.to_screen(float2{85.f, 70.f}), x, 4.f, 1) == 5);
    CHECK(path_point_at(path, x.to_screen(float2{85.f, 70.f}), x, 4.f, 0) == -1);
    CHECK(path_point_at(path, x.to_screen(float2{-50.f, 0.f}), x, 4.f, 0) == -1);
    CHECK(path_point_at(closed, x.to_screen(float2{-50.f, 0.f}), x, 4.f, 0) == 0);

    // path_span_at() finds the span under a position, and the parameter that splits the span there
    int   span = -1;
    float t    = -1.f;
    Annotation split = path;
    insert_path_anchor(split, 1, 0.3f);
    REQUIRE(path_span_at(path, x.to_screen(split.points[7]) + float2{1.f, 1.f}, x, 4.f, span, t));
    CHECK(span == 1);
    CHECK(t == doctest::Approx(0.3f).epsilon(0.05));
    CHECK_FALSE(path_span_at(path, x.to_screen(float2{60.f, 20.f}), x, 4.f, span, t));
}

TEST_CASE("A rotated shape is drawn, hit, resized and converted where its rotation puts it")
{
    // every sample spans the box from (10, 20) to (110, 70), and we rotate it by hand about that box's center
    const float  angle = 0.5f;
    const float2 lo{10.f, 20.f}, hi{110.f, 70.f}, center{60.f, 45.f};
    const auto   turn = [&](float2 p, float by)
    {
        const float2 d = p - center;
        return center + float2{std::cos(by) * d.x - std::sin(by) * d.y, std::sin(by) * d.x + std::cos(by) * d.y};
    };

    std::vector<Annotation> samples;
    for (auto shape : all_shapes())
    {
        Annotation a = sample(shape);
        a.whole      = shape == Annotation::Shape::Path;
        a.angle      = angle;
        if (a.boxed())
            samples.push_back(a);
    }
    REQUIRE(samples.size() == 4);

    VgTransform views[2] = {scaled_transform(2.f), scaled_transform(2.f)};
    views[1].to_screen   = [](float2 p) { return float2{600.f - 2.f * p.x, 2.f * p.y}; }; // flipped horizontally

    for (const Annotation &a : samples)
    {
        CAPTURE(annotation_shape_name(a.shape));

        // rotated back, the drawing fills the box, up to the stroke, which a scribble's miters extend
        TestDrawList d;
        draw_vector_overlay(&d.list, to_vg_commands({a}, 1.f), identity_transform(), IM_COL32_WHITE);
        REQUIRE(d.list.VtxBuffer.Size > 0);
        Box2f drawn;
        for (const auto &v : d.list.VtxBuffer) drawn.enclose(turn(float2{v.pos}, -angle));
        const float slack = a.stroke_width * 0.5f * std::sqrt(5.f) + 1.f;
        CHECK(length(drawn.min - lo) < slack * 1.5f);
        CHECK(length(drawn.max - hi) < slack * 1.5f);

        // points on the outline: where a rectangle and an ellipse both touch the box, or the points of a curve
        std::vector<float2> on{{hi.x, center.y}, {center.x, lo.y}};
        if (a.shape == Annotation::Shape::Freehand)
            on = a.points;
        else if (a.shape == Annotation::Shape::Path)
            on = {a.points[1], a.points[4], a.points[7]};
        for (const VgTransform &view : views)
            for (float2 p : on) CHECK(annotation_at({a}, view.to_screen(turn(p, angle)), view, 1.f) == 0);

        // the handles are the box's rotated corners and edge midpoints
        const auto x = scaled_transform(1.f);
        float2     h[Annotation::MaxHandles], after[Annotation::MaxHandles];
        REQUIRE(annotation_handles(a, h, x) == 8);
        CHECK(length(h[0] - turn(lo, angle)) < 1e-3f);
        CHECK(length(h[1] - turn(float2{hi.x, lo.y}, angle)) < 1e-3f);
        CHECK(length(h[6] - turn(float2{center.x, hi.y}, angle)) < 1e-3f);

        // a resize leaves the opposite handle in place, even when the drag turns the box inside out, and a
        // dragged corner follows the mouse
        for (int i = 0; i < 8; ++i)
        {
            CAPTURE(i);
            const auto opposite = [](int k) { return k < 4 ? (k + 2) % 4 : 4 + (k - 2) % 4; };
            Annotation b        = a;
            int        index    = i;
            for (float2 to : {h[i] + float2{5.f, 3.f}, float2{300.f, 250.f}, float2{-200.f, -150.f}})
            {
                index = move_annotation_handle(b, index, to, x);
                REQUIRE(annotation_handles(b, after, x) == 8);
                CHECK(length(after[opposite(index)] - h[opposite(i)]) < 0.05f);
                if (i < 4)
                    CHECK(length(after[index] - to) < 0.05f);
                CHECK(b.angle == angle);
            }
        }

        // twice as far from the opposite handle, with the proportions kept, a handle doubles the box both ways, and a
        // drag that is not along the diagonal keeps the proportions too
        for (int i = 0; i < 8; ++i)
        {
            CAPTURE(i);
            const int    opposite = i < 4 ? (i + 2) % 4 : 4 + (i - 2) % 4;
            const float2 out      = h[i] - h[opposite];
            for (float2 aside : {float2{0.f}, float2{7.f, -4.f}})
            {
                Annotation b = a;
                CHECK(drag_annotation_handle(b, i, out + aside, x, true) == i);
                REQUIRE(annotation_handles(b, after, x) == 8);
                CHECK(length(after[opposite] - h[opposite]) < 0.05f);
                const float2 grown = b.bounds().size() / (hi - lo);
                CHECK(grown.x == doctest::Approx(grown.y).epsilon(1e-3));
                if (aside == float2{0.f})
                    CHECK(grown.x == doctest::Approx(2.f).epsilon(1e-3));
            }
        }

        // a path has the rotated points, and converting an unrotated one there and back changes nothing
        const Annotation path = to_path(a);
        CHECK(path.has_anchors());
        CHECK(path.angle == 0.f);
        if (a.shape == Annotation::Shape::Path)
        {
            for (size_t p = 0; p < a.points.size(); ++p)
                CHECK(length(path.points[p] - turn(a.points[p], angle)) < 1e-3f);
            Annotation whole = path;
            whole.whole      = true;
            CHECK(to_path(whole) == path);
        }
        else if (a.shape == Annotation::Shape::Rect)
            CHECK(length(path.points[1] - turn(lo, angle)) < 1e-3f);
    }
}

TEST_CASE("A handle's cursor points the way it resizes on screen")
{
    VgTransform view = scaled_transform(2.f), flipped = view;
    flipped.to_screen = [](float2 p) { return float2{600.f - 2.f * p.x, 2.f * p.y}; };

    Annotation wide;
    wide.points = {float2{10.f, 20.f}, float2{210.f, 40.f}};
    // the corners come first, clockwise on screen from the upper left, and then the edges, from the top one
    CHECK(resize_cursor(wide, 0, view) == ImGuiMouseCursor_ResizeNWSE);
    CHECK(resize_cursor(wide, 1, view) == ImGuiMouseCursor_ResizeNESW);
    CHECK(resize_cursor(wide, 2, view) == ImGuiMouseCursor_ResizeNWSE);
    CHECK(resize_cursor(wide, 4, view) == ImGuiMouseCursor_ResizeNS);
    CHECK(resize_cursor(wide, 5, view) == ImGuiMouseCursor_ResizeEW);
    CHECK(resize_cursor(wide, 0, flipped) == ImGuiMouseCursor_ResizeNESW);

    // an eighth of a turn clockwise moves the upper left corner to the top, and the right edge to the lower right
    wide.angle = 0.25f * 3.14159265f;
    CHECK(resize_cursor(wide, 0, view) == ImGuiMouseCursor_ResizeNS);
    CHECK(resize_cursor(wide, 5, view) == ImGuiMouseCursor_ResizeNWSE);

    wide.shape = Annotation::Shape::Line;
    CHECK(resize_cursor(wide, 0, view) == ImGuiMouseCursor_ResizeAll);
}

TEST_CASE("A scribble converted to a path draws the same curve, smoothed or not")
{
    for (bool smooth : {false, true})
    {
        CAPTURE(smooth);
        Annotation scribble = sample(Annotation::Shape::Freehand);
        scribble.smooth     = smooth;
        const Annotation path = to_path(scribble);
        CHECK(path.shape == Annotation::Shape::Path);
        CHECK(path_anchor_count(path) == int(scribble.points.size()));
        // the scribble's own curve is sampled coarsely, eight chords to a span
        CHECK(apart(annotation_path(path), annotation_path(scribble)) < (smooth ? 0.5f : 1e-4f));
        CHECK(path.stroke_color == scribble.stroke_color);
    }
}
