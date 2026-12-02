//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "annotations.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <optional>
#include <queue>
#include <utility>

void catmull_rom_bezier(float2 p0, float2 p1, float2 p2, float2 p3, float2 b[4])
{
    // The knots a square root of the distance apart. With the points evenly spaced this is the uniform spline,
    // whose handles are a sixth of the vector between a point's neighbors.
    const float d1 = std::sqrt(length(p1 - p0)), d2 = std::sqrt(length(p2 - p1)), d3 = std::sqrt(length(p3 - p2));
    b[0] = b[1] = p1;
    b[2] = b[3] = p2;
    if (d2 <= 0.f)
        return;
    if (d1 > 0.f)
        b[1] = (d1 * d1 * p2 - d2 * d2 * p0 + (2.f * d1 * d1 + 3.f * d1 * d2 + d2 * d2) * p1) / (3.f * d1 * (d1 + d2));
    if (d3 > 0.f)
        b[2] = (d3 * d3 * p1 - d2 * d2 * p3 + (2.f * d3 * d3 + 3.f * d3 * d2 + d2 * d2) * p2) / (3.f * d3 * (d3 + d2));
}

namespace
{

// Stable identifiers for Shape as stored in .hsess session files. Independent of the display names
// annotation_shape_name() returns, so relabeling one in the GUI cannot change what an old session means.
const char *const g_shape_ids[int(Annotation::Shape::COUNT)] = {"rect",     "ellipse", "line", "arrow",
                                                                 "text",     "freehand", "path"};

/// An arrowhead's length and half-width, in multiples of the stroke width.
constexpr float k_head_length = 4.f, k_head_half_width = 2.f;
/// Most of the shaft an arrowhead may occupy, so a very short arrow stays an arrow.
constexpr float k_max_head_fraction = 0.6f;

VgCommand cmd(VgCommand::Type type, std::vector<float> data = {}, std::string text = {})
{
    VgCommand c;
    c.type = type;
    c.data = std::move(data);
    c.text = std::move(text);
    return c;
}

std::vector<float> color_floats(const float4 &c) { return {c.x, c.y, c.z, c.w}; }

/// Whether \p c would paint anything at all.
bool is_visible_color(const float4 &c) { return c.w > 0.f; }

/// How finely a curved span is sampled when it has to stand in as a polyline.
constexpr int k_curve_samples = 8;

/// The cubic Bezier for the span from \p pts[i] to \p pts[i + 1], as its four control points.
/**
    An end repeats its own point for the neighbor it lacks, so the curve starts and finishes along the path.
*/
void catmull_rom_span(const std::vector<float2> &pts, size_t i, float2 b[4])
{
    catmull_rom_bezier(i > 0 ? pts[i - 1] : pts[i], pts[i], pts[i + 1], i + 2 < pts.size() ? pts[i + 2] : pts[i + 1],
                       b);
}

/// Emit the shaft and head of an arrow from \p a's p0 to its p1.
void append_arrow(std::vector<VgCommand> &out, const Annotation &a, float scale)
{
    const float2 along  = a.p1() - a.p0();
    const float  length = std::sqrt(along.x * along.x + along.y * along.y);

    // No direction to point in, so no head; the shaft alone keeps a click without a drag visible.
    if (length <= 0.f)
    {
        out.push_back(cmd(VgCommand::Type::BeginPath));
        out.push_back(cmd(VgCommand::Type::MoveTo, {a.p0().x, a.p0().y}));
        out.push_back(cmd(VgCommand::Type::LineTo, {a.p1().x, a.p1().y}));
        out.push_back(cmd(VgCommand::Type::Stroke));
        return;
    }

    const float2 dir  = along / length;
    const float2 perp = float2{-dir.y, dir.x};

    // The head is proportioned in multiples of the stroke and goes out in image coordinates with the rest
    // of the geometry, so the stroke is brought into them first: a screen-pixel one by way of the zoom, an
    // image-pixel one being there already.
    const float  stroke    = a.stroke_width * stroke_width_scale(a, scale) / std::max(scale, 1e-6f);
    const float  head_len  = std::min(k_head_length * stroke, k_max_head_fraction * length);
    const float  head_half = head_len * (k_head_half_width / k_head_length);
    const float2 base      = a.p1() - dir * head_len;

    // The shaft stops where the head begins, so a translucent stroke shows no darker wedge under it.
    out.push_back(cmd(VgCommand::Type::BeginPath));
    out.push_back(cmd(VgCommand::Type::MoveTo, {a.p0().x, a.p0().y}));
    out.push_back(cmd(VgCommand::Type::LineTo, {base.x, base.y}));
    out.push_back(cmd(VgCommand::Type::Stroke));

    // The interpreter has no arrowhead command, so the head is a closed subpath that is filled. Its color
    // is the stroke's: an arrowhead is the end of the line, not the interior of a shape.
    const float2 left = base + perp * head_half, right = base - perp * head_half;
    out.push_back(cmd(VgCommand::Type::FillColor, color_floats(a.stroke_color)));
    out.push_back(cmd(VgCommand::Type::BeginPath));
    out.push_back(cmd(VgCommand::Type::MoveTo, {a.p1().x, a.p1().y}));
    out.push_back(cmd(VgCommand::Type::LineTo, {left.x, left.y}));
    out.push_back(cmd(VgCommand::Type::LineTo, {right.x, right.y}));
    out.push_back(cmd(VgCommand::Type::ClosePath));
    out.push_back(cmd(VgCommand::Type::Fill));
}

} // namespace

bool operator==(const Annotation &a, const Annotation &b)
{
    // Numbers by their bits, so that one that is not a number is the same as itself: compared as numbers it
    // would differ from itself, and the history would take an annotation holding one for edited every frame.
    const auto same = [](const auto &x, const auto &y) { return std::memcmp(&x, &y, sizeof(x)) == 0; };
    const auto same_points = [](const std::vector<float2> &x, const std::vector<float2> &y)
    { return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size() * sizeof(float2)) == 0; };
    return a.shape == b.shape && same_points(a.points, b.points) && same(a.stroke_color, b.stroke_color) &&
           same(a.fill_color, b.fill_color) && same(a.stroke_width, b.stroke_width) && same(a.font_size, b.font_size) &&
           a.stroke_width_relative == b.stroke_width_relative && a.font_size_relative == b.font_size_relative &&
           a.font_face == b.font_face && a.text_align == b.text_align && a.text == b.text && a.label == b.label &&
           a.smooth == b.smooth && a.closed == b.closed && a.visible == b.visible && a.locked == b.locked;
}

void to_json(json &j, const Annotation &a)
{
    j                   = json::object();
    j["shape"]          = g_shape_ids[size_t(a.shape) < std::size(g_shape_ids) ? size_t(a.shape) : 0];
    j["points"]         = a.points;
    j["stroke"]         = a.stroke_color;
    j["fill"]           = a.fill_color;
    j["width"]          = a.stroke_width;
    j["font_size"]      = a.font_size;
    j["font_face"]      = a.font_face;
    j["width_relative"] = a.stroke_width_relative;
    j["size_relative"]  = a.font_size_relative;
    j["align"]          = a.text_align;
    j["smooth"]         = a.smooth;
    j["closed"]         = a.closed;
    j["visible"]        = a.visible;
    j["locked"]         = a.locked;

    // Omitted when empty, which is the common case: a shape with no text and no label of its own.
    if (!a.text.empty())
        j["text"] = a.text;
    if (!a.label.empty())
        j["label"] = a.label;
}

void from_json(const json &j, Annotation &a)
{
    a = Annotation{};

    const auto id = j.value<std::string>("shape", g_shape_ids[0]);
    for (size_t i = 0; i < std::size(g_shape_ids); ++i)
        if (id == g_shape_ids[i])
            a.shape = Annotation::Shape(i);

    // Anything the file leaves out keeps the default it was constructed with, so an older session reads.
    // A shape with no points at all could not be drawn or picked up, so an empty array is refused rather
    // than stored: p0() and p1() are allowed to assume there is always a point.
    if (j.contains("points"))
        if (auto pts = j.at("points").get<std::vector<float2>>(); !pts.empty())
            a.points = std::move(pts);
    if (j.contains("stroke"))
        j.at("stroke").get_to(a.stroke_color);
    if (j.contains("fill"))
        j.at("fill").get_to(a.fill_color);

    a.stroke_width          = j.value("width", a.stroke_width);
    a.font_size             = j.value("font_size", a.font_size);
    a.font_face             = j.value<std::string>("font_face", a.font_face);
    a.stroke_width_relative = j.value("width_relative", a.stroke_width_relative);
    a.font_size_relative    = j.value("size_relative", a.font_size_relative);
    a.text_align            = j.value("align", a.text_align);
    a.smooth                = j.value("smooth", a.smooth);
    a.closed                = j.value("closed", a.closed);
    a.visible               = j.value("visible", a.visible);
    a.locked                = j.value("locked", a.locked);
    a.text                  = j.value<std::string>("text", a.text);
    a.label                 = j.value<std::string>("label", a.label);
}

const std::vector<AnnotationFace> &annotation_font_faces()
{
    static const std::vector<AnnotationFace> faces{
        {"sans", "Sans"}, {"sans-bold", "Sans bold"}, {"mono", "Mono"}, {"mono-bold", "Mono bold"}};
    return faces;
}

const char *annotation_shape_name(Annotation::Shape shape)
{
    switch (shape)
    {
    case Annotation::Shape::Rect: return "Rectangle";
    case Annotation::Shape::Ellipse: return "Ellipse";
    case Annotation::Shape::Line: return "Line";
    case Annotation::Shape::Arrow: return "Arrow";
    case Annotation::Shape::Text: return "Text";
    case Annotation::Shape::Freehand: return "Scribble";
    case Annotation::Shape::Path: return "Path";
    default: return "Annotation";
    }
}

Box2f Annotation::bounds() const
{
    Box2f box;
    // A path's curves lie within their control points, the two unused handles of an open one aside.
    if (shape == Shape::Path)
    {
        for (int s = 0; s < path_span_count(*this); ++s)
        {
            float2 b[4];
            path_span(*this, s, b);
            for (const auto &p : b) box.enclose(p);
        }
        if (box.is_empty())
            box.enclose(points[points.size() > 1 ? 1 : 0]);
        return box;
    }

    box.enclose(p0());
    // Text has no second point, and its extent depends on a font this cannot reach, so report the anchor.
    if (shape != Shape::Text)
        for (const auto &p : points) box.enclose(p);
    return box;
}

std::string Annotation::display_label() const
{
    if (!label.empty())
        return label;
    if (shape == Shape::Text && !text.empty())
        return text;
    return annotation_shape_name(shape);
}

namespace
{

/// Append \p a as overlay drawing commands, visible or not; \p scale sizes an arrowhead.
void append_vg_commands(std::vector<VgCommand> &out, const Annotation &a, float scale)
{
    if (a.shape == Annotation::Shape::Text)
    {
        // The interpreter draws text in the *fill* color, so the one color the user picked goes there.
        out.push_back(cmd(VgCommand::Type::FontFace, {}, a.font_face));
        out.push_back(
            cmd(VgCommand::Type::FontSize, {a.font_size, float(a.font_size_relative ? VgCommand::ScaleKind_Relative
                                                                                    : VgCommand::ScaleKind_Absolute)}));
        out.push_back(cmd(VgCommand::Type::TextAlign, {float(a.text_align)}));
        out.push_back(cmd(VgCommand::Type::FillColor, color_floats(a.stroke_color)));
        out.push_back(cmd(VgCommand::Type::Text, {a.p0().x, a.p0().y}, a.text));
        return;
    }

    out.push_back(cmd(VgCommand::Type::StrokeWidth,
                      {a.stroke_width, float(a.stroke_width_relative ? VgCommand::ScaleKind_Relative
                                                                     : VgCommand::ScaleKind_Absolute)}));
    out.push_back(cmd(VgCommand::Type::StrokeColor, color_floats(a.stroke_color)));

    if (a.shape == Annotation::Shape::Arrow)
    {
        append_arrow(out, a, scale);
        return;
    }

    const bool filled = is_visible_color(a.fill_color);
    if (filled)
        out.push_back(cmd(VgCommand::Type::FillColor, color_floats(a.fill_color)));

    out.push_back(cmd(VgCommand::Type::BeginPath));
    switch (a.shape)
    {
    case Annotation::Shape::Rect:
    {
        // Rect takes a corner and an extent, so the corners are ordered first: a drag that ran right to
        // left would give it a negative width.
        const float2 lo{std::min(a.p0().x, a.p1().x), std::min(a.p0().y, a.p1().y)};
        const float2 hi{std::max(a.p0().x, a.p1().x), std::max(a.p0().y, a.p1().y)};
        out.push_back(cmd(VgCommand::Type::Rect, {lo.x, lo.y, hi.x - lo.x, hi.y - lo.y}));
    }
    break;

    case Annotation::Shape::Ellipse:
    {
        const float2 center = (a.p0() + a.p1()) * 0.5f;
        const float2 radii{std::abs(a.p1().x - a.p0().x) * 0.5f, std::abs(a.p1().y - a.p0().y) * 0.5f};
        out.push_back(cmd(VgCommand::Type::Ellipse, {center.x, center.y, radii.x, radii.y}));
    }
    break;

    case Annotation::Shape::Freehand:
        // The path as it was drawn, point to point or as the curve through them: the interpreter
        // tessellates a cubic itself, so a smooth stroke costs one command per span. Closed only when it
        // is to be filled, so the fill has an interior to cover.
        out.push_back(cmd(VgCommand::Type::MoveTo, {a.points.front().x, a.points.front().y}));
        if (a.smooth)
            for (size_t i = 0; i + 1 < a.points.size(); ++i)
            {
                float2 b[4];
                catmull_rom_span(a.points, i, b);
                out.push_back(cmd(VgCommand::Type::BezierTo, {b[1].x, b[1].y, b[2].x, b[2].y, b[3].x, b[3].y}));
            }
        else
            for (size_t i = 1; i < a.points.size(); ++i)
                out.push_back(cmd(VgCommand::Type::LineTo, {a.points[i].x, a.points[i].y}));
        if (filled)
            out.push_back(cmd(VgCommand::Type::ClosePath));
        break;

    case Annotation::Shape::Path:
        // One curve per span, and the closing one too when it is closed; a fill closes it with a straight edge
        // otherwise, as it does a scribble.
        if (path_anchor_count(a) > 0)
            out.push_back(cmd(VgCommand::Type::MoveTo, {a.points[1].x, a.points[1].y}));
        for (int s = 0; s < path_span_count(a); ++s)
        {
            float2 b[4];
            path_span(a, s, b);
            out.push_back(cmd(VgCommand::Type::BezierTo, {b[1].x, b[1].y, b[2].x, b[2].y, b[3].x, b[3].y}));
        }
        if (a.closed || filled)
            out.push_back(cmd(VgCommand::Type::ClosePath));
        break;

    case Annotation::Shape::Line:
    default:
        out.push_back(cmd(VgCommand::Type::MoveTo, {a.p0().x, a.p0().y}));
        out.push_back(cmd(VgCommand::Type::LineTo, {a.p1().x, a.p1().y}));
        break;
    }

    // Filled before stroked, so the outline sits over the interior.
    if (filled)
        out.push_back(cmd(VgCommand::Type::Fill));
    out.push_back(cmd(VgCommand::Type::Stroke));
}

} // namespace

std::vector<VgCommand> to_vg_commands(const std::vector<Annotation> &annotations, float scale)
{
    std::vector<VgCommand> out;
    for (const auto &a : annotations)
        if (a.visible)
            append_vg_commands(out, a, scale);
    return out;
}

namespace
{

/// Distance from \p p to the segment \p a -- \p b, all in the same space.
float distance_to_segment(float2 p, float2 a, float2 b)
{
    const float2 along = b - a;
    const float  len2  = dot(along, along);
    if (len2 <= 0.f)
        return length(p - a);
    const float t = std::clamp(dot(p - a, along) / len2, 0.f, 1.f);
    return length(p - (a + along * t));
}

/// How far a string's anchor sits from the low corner of the box it occupies, under \p align.
/**
    The inverse of what aligned_text_pos() subtracts, so an anchor can be recovered from a box.
*/
float2 text_anchor_offset(VgCommand::TextAlign align, float2 extent)
{
    float x = 0.f;
    if (align & VgCommand::TextAlign_Center)
        x = extent.x * 0.5f;
    else if (align & VgCommand::TextAlign_Right)
        x = extent.x;

    float y = 0.f;
    if (align & VgCommand::TextAlign_Middle)
        y = extent.y * 0.5f;
    else if (align & VgCommand::TextAlign_Bottom)
        y = extent.y;
    else if (align & VgCommand::TextAlign_Baseline)
        y = extent.y * 0.8f;

    return float2{x, y};
}

/// Distance from \p p to the box \p lo -- \p hi, and zero inside it.
float distance_to_box(float2 p, float2 lo, float2 hi)
{
    const float dx = std::max({lo.x - p.x, 0.f, p.x - hi.x});
    const float dy = std::max({lo.y - p.y, 0.f, p.y - hi.y});
    return std::sqrt(dx * dx + dy * dy);
}

/// The extent of \p pts in screen coordinates, ordered so lo is the lower corner.
void screen_extent(const std::vector<float2> &pts, const VgTransform &xform, float2 &lo, float2 &hi)
{
    lo = float2{FLT_MAX, FLT_MAX};
    hi = float2{-FLT_MAX, -FLT_MAX};
    for (const auto &p : pts)
    {
        const float2 s = xform.to_screen(p);
        lo             = float2{std::min(lo.x, s.x), std::min(lo.y, s.y)};
        hi             = float2{std::max(hi.x, s.x), std::max(hi.y, s.y)};
    }
}

void screen_extent(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &hi)
{
    screen_extent(a.points, xform, lo, hi);
}

} // namespace

float font_size_scale(const Annotation &a, float scale) { return a.font_size_relative ? std::max(scale, 1e-6f) : 1.f; }

float stroke_width_scale(const Annotation &a, float scale)
{
    return a.stroke_width_relative ? std::max(scale, 1e-6f) : 1.f;
}

bool text_extent(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &extent)
{
    if (a.shape != Annotation::Shape::Text || !xform.measure_text)
        return false;

    // Measured at the size that is stored, which keeps the glyphs baked at one size however far the view is
    // zoomed, then taken to the screen and back down into image coordinates.
    const float2 measured = xform.measure_text(a.font_face, a.font_size, a.text);
    extent                = measured * font_size_scale(a, xform.scale) / std::max(xform.scale, 1e-6f);
    lo                    = a.p0() - text_anchor_offset(a.text_align, extent);

    // Zero wide until something is typed, but a line tall from the start, so a text annotation shows where
    // it is the moment it is placed.
    return extent.y > 0.f;
}

bool text_screen_box(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &hi)
{
    float2 image_lo, extent;
    if (!text_extent(a, xform, image_lo, extent))
        return false;

    const float2 s0 = xform.to_screen(image_lo), s1 = xform.to_screen(image_lo + extent);
    lo = float2{std::min(s0.x, s1.x), std::min(s0.y, s1.y)};
    hi = float2{std::max(s0.x, s1.x), std::max(s0.y, s1.y)};
    return true;
}

int annotation_handles(const Annotation &a, float2 out[Annotation::MaxHandles], const VgTransform *xform)
{
    // Text is boxed by what it measures, which needs a font; without one it has no handles to show.
    if (a.shape == Annotation::Shape::Text)
    {
        float2 lo, extent;
        if (!xform || !text_extent(a, *xform, lo, extent))
            return 0;

        // The corners only: glyphs cannot be stretched, so an edge is not something to drag.
        out[0] = lo;
        out[1] = float2{lo.x + extent.x, lo.y};
        out[2] = lo + extent;
        out[3] = float2{lo.x, lo.y + extent.y};
        return 4;
    }

    switch (a.shape)
    {
    case Annotation::Shape::Rect:
    case Annotation::Shape::Ellipse:
    case Annotation::Shape::Freehand:
    {
        const Box2f  box = a.bounds();
        const float2 lo = box.min, hi = box.max;
        out[0] = lo;
        out[1] = float2{hi.x, lo.y};
        out[2] = hi;
        out[3] = float2{lo.x, hi.y};
        for (int i = 0; i < 4; ++i) out[4 + i] = (out[i] + out[(i + 1) % 4]) * 0.5f;
        return 8;
    }

    case Annotation::Shape::Line:
    case Annotation::Shape::Arrow:
        out[0] = a.p0();
        out[1] = a.p1();
        return 2;

    default: return 0;
    }
}

int handle_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius)
{
    float2    handles[Annotation::MaxHandles];
    const int count = annotation_handles(a, handles, &xform);
    for (int i = 0; i < count; ++i)
    {
        // A handle is drawn as a square of this half-size, so the square is what answers: measured as a
        // radius, its own corners fall outside it, and those are what a corner handle is grabbed by.
        const float2 d = abs(xform.to_screen(handles[i]) - screen_pos);
        if (std::max(d.x, d.y) <= radius)
            return i;
    }
    return -1;
}

int annotation_at(const std::vector<Annotation> &annotations, float2 screen_pos, const VgTransform &xform, float slop)
{
    for (int i = int(annotations.size()) - 1; i >= 0; --i)
    {
        const Annotation &a = annotations[size_t(i)];
        if (!a.visible || a.locked)
            continue;

        // The stroke straddles the outline, so half of it widens the target along with the slop; a
        // relative width is in image pixels and has to be brought up to the screen to be added to them.
        const float stroke = a.stroke_width * stroke_width_scale(a, xform.scale);
        const float tol    = slop + stroke * 0.5f;
        const bool  filled = a.fill_color.w > 0.f;

        switch (a.shape)
        {
        case Annotation::Shape::Rect:
        {
            float2 lo, hi;
            screen_extent(a, xform, lo, hi);
            if (filled && screen_pos.x >= lo.x - tol && screen_pos.x <= hi.x + tol && screen_pos.y >= lo.y - tol &&
                screen_pos.y <= hi.y + tol)
                return i;

            const float2 corners[4] = {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};
            for (int c = 0; c < 4; ++c)
                if (distance_to_segment(screen_pos, corners[c], corners[(c + 1) % 4]) <= tol)
                    return i;
        }
        break;

        case Annotation::Shape::Ellipse:
        {
            float2 lo, hi;
            screen_extent(a, xform, lo, hi);
            const float2 center = (lo + hi) * 0.5f;
            const float2 radii  = (hi - lo) * 0.5f;

            // A degenerate axis has no interior to speak of, so it is treated as the segment it looks like.
            if (radii.x <= 0.f || radii.y <= 0.f)
            {
                if (distance_to_segment(screen_pos, lo, hi) <= tol)
                    return i;
                break;
            }

            // Normalized radius, turned back into a screen distance by the smaller semi-axis: exact on a
            // circle, and close enough on an ellipse that the outline stays as easy to hit as a rectangle's.
            const float2 d      = (screen_pos - center) / radii;
            const float  radial = length(d);
            if (filled && radial <= 1.f)
                return i;
            if (std::abs(radial - 1.f) * std::min(radii.x, radii.y) <= tol)
                return i;
        }
        break;

        case Annotation::Shape::Line:
        case Annotation::Shape::Arrow:
            if (distance_to_segment(screen_pos, xform.to_screen(a.p0()), xform.to_screen(a.p1())) <= tol)
                return i;
            break;

        case Annotation::Shape::Freehand:
        case Annotation::Shape::Path:
        {
            const auto path = annotation_path(a);

            // The box first: a scribble is mostly empty space, and walking hundreds of segments to answer
            // "nowhere near it" is the common case. Measured over the drawn path, since a curve through
            // the points bows outside the box they describe.
            float2 lo, hi;
            screen_extent(path, xform, lo, hi);
            if (distance_to_box(screen_pos, lo, hi) > tol)
                break;
            for (size_t k = 1; k < path.size(); ++k)
                if (distance_to_segment(screen_pos, xform.to_screen(path[k - 1]), xform.to_screen(path[k])) <= tol)
                    return i;
        }
        break;

        case Annotation::Shape::Text:
        {
            const float2 anchor = xform.to_screen(a.p0());

            // The box the glyphs occupy. With nothing to measure with there is only the anchor, which is
            // where the string starts, so a click has to land near it.
            float2 box_lo, box_hi;
            if (text_screen_box(a, xform, box_lo, box_hi))
            {
                if (distance_to_box(screen_pos, box_lo, box_hi) <= tol)
                    return i;
            }
            else if (length(anchor - screen_pos) <= std::max(tol, a.font_size * 0.5f))
                return i;
        }
        break;

        default: break;
        }
    }
    return -1;
}

void flatten_cubic(std::vector<float2> &out, float2 b0, float2 b1, float2 b2, float2 b3, float tolerance)
{
    // Evenly in the parameter, as many spans as keep the chords within the tolerance: a cubic strays from its
    // chord by at most 3/4 of its largest second difference over the square of the span count.
    const float bend = std::max(length(b0 - 2.f * b1 + b2), length(b1 - 2.f * b2 + b3));
    const int   n    = std::clamp(int(std::ceil(std::sqrt(0.75f * bend / tolerance))), 1, 512);
    for (int k = 1; k <= n; ++k)
    {
        const float t = float(k) / float(n), u = 1.f - t;
        out.push_back(u * u * u * b0 + 3.f * u * u * t * b1 + 3.f * u * t * t * b2 + t * t * t * b3);
    }
}

int path_anchor_count(const Annotation &a) { return a.shape == Annotation::Shape::Path ? int(a.points.size()) / 3 : 0; }

int path_span_count(const Annotation &a)
{
    const int n = path_anchor_count(a);
    return n < 2 ? 0 : a.closed ? n : n - 1;
}

void path_span(const Annotation &a, int span, float2 b[4])
{
    const size_t from = size_t(span) * 3, to = size_t((span + 1) % path_anchor_count(a)) * 3;
    b[0] = a.points[from + 1];
    b[1] = a.points[from + 2];
    b[2] = a.points[to];
    b[3] = a.points[to + 1];
}

bool path_handle_used(const Annotation &a, int index)
{
    return a.closed || (index != 0 && index != path_anchor_count(a) * 3 - 1);
}

void append_path_anchor(Annotation &a, float2 at) { a.points.insert(a.points.end(), 3, at); }

void move_path_point(Annotation &a, int index, float2 to, bool mirror)
{
    if (index < 0 || index >= path_anchor_count(a) * 3)
        return;
    const size_t anchor = size_t(index / 3) * 3 + 1;
    if (size_t(index) == anchor)
    {
        const float2 delta = to - a.points[anchor];
        for (size_t i = anchor - 1; i <= anchor + 1; ++i) a.points[i] += delta;
        return;
    }

    a.points[size_t(index)] = to;
    float2      &across     = a.points[size_t(index) < anchor ? anchor + 1 : anchor - 1];
    const float  reach = length(across - a.points[anchor]), pulled = length(to - a.points[anchor]);
    if (mirror && reach > 0.f && pulled > 0.f)
        across = a.points[anchor] - (to - a.points[anchor]) * (reach / pulled);
}

void pull_path_handles(Annotation &a, int anchor, float2 to)
{
    if (anchor < 0 || anchor >= path_anchor_count(a))
        return;
    const size_t at  = size_t(anchor) * 3 + 1;
    a.points[at + 1] = to;
    a.points[at - 1] = 2.f * a.points[at] - to;
}

int insert_path_anchor(Annotation &a, int span, float t)
{
    if (span < 0 || span >= path_span_count(a))
        return -1;
    float2 b[4];
    path_span(a, span, b);

    // de Casteljau: the two halves' control points are the curve's own, taken a fraction t of the way along
    const float2 l1 = lerp(b[0], b[1], t), mid = lerp(b[1], b[2], t), r2 = lerp(b[2], b[3], t);
    const float2 l2 = lerp(l1, mid, t), r1 = lerp(mid, r2, t), at = lerp(l2, r1, t);

    const size_t from = size_t(span) * 3, to = size_t((span + 1) % path_anchor_count(a)) * 3;
    a.points[from + 2] = l1;
    a.points[to]       = r2;
    const float2 anchor[3] = {l2, at, r1};
    a.points.insert(a.points.begin() + (from + 3), anchor, anchor + 3);
    return span + 1;
}

bool remove_path_anchor(Annotation &a, int anchor)
{
    if (anchor < 0 || anchor >= path_anchor_count(a) || path_anchor_count(a) <= 2)
        return false;
    a.points.erase(a.points.begin() + anchor * 3, a.points.begin() + anchor * 3 + 3);
    return true;
}

namespace
{

using double2 = la::vec<double, 2>;

/// How far \p p is from the polyline \p line.
float distance_to_polyline(const std::vector<float2> &line, float2 p)
{
    float least = FLT_MAX;
    for (size_t i = 1; i < line.size(); ++i) least = std::min(least, distance_to_segment(p, line[i - 1], line[i]));
    return least;
}

double2 cubic_at(const double2 b[4], double t)
{
    const double u = 1. - t;
    return u * u * u * b[0] + 3. * u * u * t * b[1] + 3. * u * t * t * b[2] + t * t * t * b[3];
}

/// The first of \p candidates that is not zero, as the direction a cubic sets out in when its handle is on its end.
double2 first_nonzero(std::initializer_list<double2> candidates)
{
    for (const auto &c : candidates)
        if (length2(c) > 0.)
            return c;
    return double2{0.};
}

/// The one cubic \p q that best stands in for the two, \p c and then \p d, that meet where \p c ends.
/**
    The two-to-one removal of Wang et al., "Bezier Spline Simplification Using Locally Integrated Error Metrics"
    (SIGGRAPH Asia 2023). The cubic keeps the two outer ends and the directions the curve leaves and reaches them
    in, so what it joins stays as smooth as it was, and is free in the lengths of its two handles and in where
    along it, at parameter s, the two curves met. Its error is the squared distance to the two integrated along
    it, each run over its share of the parameter and weighted as the paper weights them; for a given s the best
    lengths solve a two by two system, and s is then searched for. Two curves that were one, split, come back as
    that one exactly: s is then what their third derivatives' ratio gives.
*/
void merge_cubics(const double2 c[4], const double2 d[4], double2 q[4])
{
    const double2 u = first_nonzero({c[1] - c[0], c[2] - c[0], c[3] - c[0]});
    const double2 v = first_nonzero({d[2] - d[3], d[1] - d[3], d[0] - d[3]});

    // Gauss-Legendre over [0, 1] with four points, exact for the sixth-degree polynomials integrated here
    static constexpr double k_at[4]     = {0.0694318442029737, 0.3300094782075719, 0.6699905217924281,
                                           0.9305681557970263};
    static constexpr double k_weight[4] = {0.1739274225687269, 0.3260725774312731, 0.3260725774312731,
                                           0.1739274225687269};

    // the error at s with the best handle lengths there, which it leaves in alpha and beta
    double     alpha = 0., beta = 0.;
    const auto error_at = [&](double s)
    {
        struct Sample
        {
            double  weight, b1, b2;
            double2 rest; ///< What the lengths have to make up: the curve to match, less the part they do not move
        };
        Sample samples[8];
        for (int half = 0; half < 2; ++half)
        {
            const double from = half ? s : 0., span = half ? 1. - s : s;
            for (int i = 0; i < 4; ++i)
            {
                const double x = from + span * k_at[i], y = 1. - x;
                const double b1 = 3. * y * y * x, b2 = 3. * y * x * x;
                samples[half * 4 + i] = {k_weight[i] * span * (1. / span + 1.), b1, b2,
                                         cubic_at(half ? d : c, k_at[i]) - (y * y * y + b1) * c[0] -
                                             (b2 + x * x * x) * d[3]};
            }
        }

        double m11 = 0., m12 = 0., m22 = 0., r1 = 0., r2 = 0.;
        for (const Sample &k : samples)
        {
            m11 += k.weight * k.b1 * k.b1 * dot(u, u);
            m12 += k.weight * k.b1 * k.b2 * dot(u, v);
            m22 += k.weight * k.b2 * k.b2 * dot(v, v);
            r1 += k.weight * k.b1 * dot(u, k.rest);
            r2 += k.weight * k.b2 * dot(v, k.rest);
        }
        // a handle may not turn around, which would put a cusp where the curve was smooth
        const double det = m11 * m22 - m12 * m12;
        alpha            = det > 0. ? (r1 * m22 - r2 * m12) / det : m11 > 0. ? r1 / m11 : 0.;
        beta             = det > 0. ? (r2 * m11 - r1 * m12) / det : m22 > 0. ? r2 / m22 : 0.;
        if (alpha < 0.)
            alpha = 0., beta = m22 > 0. ? r2 / m22 : 0.;
        if (beta < 0.)
            beta = 0., alpha = m11 > 0. ? std::max(0., r1 / m11) : 0.;

        double error = 0.;
        for (const Sample &k : samples) error += k.weight * length2(k.rest - alpha * k.b1 * u - beta * k.b2 * v);
        return error;
    };

    // Where to begin: where the two would have been split from one curve, by the ratio of their third
    // derivatives, and where their lengths put the join. Then a golden-section search about the better.
    const double2 c3 = c[3] - 3. * c[2] + 3. * c[1] - c[0], d3 = d[3] - 3. * d[2] + 3. * d[1] - d[0];
    const double  lc = length(c[1] - c[0]) + length(c[2] - c[1]) + length(c[3] - c[2]);
    const double  ld = length(d[1] - d[0]) + length(d[2] - d[1]) + length(d[3] - d[2]);
    double        s  = lc + ld > 0. ? std::clamp(lc / (lc + ld), 0.02, 0.98) : 0.5;
    if (const double r = length2(c3) > 0. ? dot(d3, c3) / length2(c3) : 0.; r > 0.)
        if (const double split = std::clamp(1. / (1. + std::cbrt(r)), 0.02, 0.98); error_at(split) < error_at(s))
            s = split;

    constexpr double k_golden = 0.6180339887498949;
    double           lo = std::max(0.01, s - 0.2), hi = std::min(0.99, s + 0.2);
    double           x1 = hi - k_golden * (hi - lo), x2 = lo + k_golden * (hi - lo);
    double           e1 = error_at(x1), e2 = error_at(x2), best = error_at(s);
    for (int i = 0; i < 24; ++i)
    {
        if (e1 < e2)
            hi = x2, x2 = x1, e2 = e1, x1 = hi - k_golden * (hi - lo), e1 = error_at(x1);
        else
            lo = x1, x1 = x2, e1 = e2, x2 = lo + k_golden * (hi - lo), e2 = error_at(x2);
    }
    if (const double found = 0.5 * (lo + hi); error_at(found) < best)
        s = found;

    error_at(s);
    q[0] = c[0];
    q[1] = c[0] + alpha * u;
    q[2] = d[3] + beta * v;
    q[3] = d[3];
}

} // namespace

int simplify_path(Annotation &a, int spans)
{
    const int n = path_anchor_count(a), to_remove = path_span_count(a) - spans;
    if (n <= 2)
        return 0;

    // The anchors as a ring or a row, each with the stretch of the curve as it was at the start that the span
    // leaving it now stands for, which is what a removal is held to.
    struct Node
    {
        float2              in, at, out;
        int                 before, after;
        int                 version = 0; ///< Raised whenever a removal changes what removing this one would do
        bool                alive = true;
        std::vector<float2> stretch;
    };
    std::vector<Node> nodes(static_cast<size_t>(n));
    for (int k = 0; k < n; ++k)
    {
        Node &node  = nodes[size_t(k)];
        node.in     = a.points[size_t(k) * 3];
        node.at     = a.points[size_t(k) * 3 + 1];
        node.out    = a.points[size_t(k) * 3 + 2];
        node.before = a.closed ? (k + n - 1) % n : k - 1;
        node.after  = a.closed ? (k + 1) % n : k + 1 < n ? k + 1 : -1;
        if (k < path_span_count(a))
        {
            float2 b[4];
            path_span(a, k, b);
            node.stretch.push_back(b[0]);
            flatten_cubic(node.stretch, b[0], b[1], b[2], b[3]);
        }
    }

    // What removing an anchor would do: the handles its neighbors would take, and how far from the curve as it
    // was the one span between them would run, either way. An end of an open path has none, nor does a corner.
    struct Removal
    {
        float  error;
        int    anchor, version;
        float2 out, in;
        bool   operator>(const Removal &other) const { return error > other.error; }
    };
    constexpr float k_corner = 0.05f; // radians between the tangents either side
    const auto      removal  = [&](int index) -> std::optional<Removal>
    {
        const Node &k = nodes[size_t(index)];
        if (!k.alive || k.before < 0 || k.after < 0 || k.before == k.after)
            return std::nullopt;
        const Node &p = nodes[size_t(k.before)], &next = nodes[size_t(k.after)];

        const double2 c[4] = {double2(p.at), double2(p.out), double2(k.in), double2(k.at)};
        const double2 d[4] = {double2(k.at), double2(k.out), double2(next.in), double2(next.at)};
        const double2 arrives = first_nonzero({c[3] - c[2], c[3] - c[1], c[3] - c[0]});
        const double2 leaves  = first_nonzero({d[1] - d[0], d[2] - d[0], d[3] - d[0]});
        if (length2(arrives) > 0. && length2(leaves) > 0. &&
            std::acos(std::clamp(dot(normalize(arrives), normalize(leaves)), -1., 1.)) > k_corner)
            return std::nullopt;

        double2 q[4];
        merge_cubics(c, d, q);

        std::vector<float2> now{float2(q[0])};
        flatten_cubic(now, float2(q[0]), float2(q[1]), float2(q[2]), float2(q[3]));
        float error = 0.f;
        for (const auto *was : {&p.stretch, &k.stretch})
            for (const auto &point : *was) error = std::max(error, distance_to_polyline(now, point));
        for (const auto &point : now)
            error = std::max(error, std::min(distance_to_polyline(p.stretch, point),
                                             distance_to_polyline(k.stretch, point)));
        return Removal{error, index, k.version, float2(q[1]), float2(q[2])};
    };

    // the least missed anchor first, until the path is down to the spans asked for
    std::priority_queue<Removal, std::vector<Removal>, std::greater<Removal>> queue;
    for (int k = 0; k < n; ++k)
        if (const auto r = removal(k))
            queue.push(*r);

    int removed = 0;
    while (!queue.empty() && n - removed > 2 && removed < to_remove)
    {
        const Removal r = queue.top();
        queue.pop();
        Node &k = nodes[size_t(r.anchor)];
        if (!k.alive || r.version != k.version)
            continue;

        Node &p = nodes[size_t(k.before)], &next = nodes[size_t(k.after)];
        p.out   = r.out;
        next.in = r.in;
        p.stretch.insert(p.stretch.end(), k.stretch.begin(), k.stretch.end());
        p.after     = k.after;
        next.before = k.before;
        k.alive     = false;
        ++removed;

        // every removal that reads one of the two changed anchors is out of date: theirs, and their far neighbors'
        for (int changed : {k.before, k.after, p.before, next.after})
            if (changed >= 0)
            {
                ++nodes[size_t(changed)].version;
                if (const auto again = removal(changed))
                    queue.push(*again);
            }
    }

    a.points.clear();
    for (const Node &node : nodes)
        if (node.alive)
            a.points.insert(a.points.end(), {node.in, node.at, node.out});
    return removed;
}

bool path_span_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float tolerance, int &span,
                  float &t)
{
    // each span as a run of chords, fine enough to say which stretch of it is nearest
    constexpr int k_chords = 32;
    float         best     = tolerance;
    bool          found    = false;
    for (int s = 0; s < path_span_count(a); ++s)
    {
        float2 b[4];
        path_span(a, s, b);
        float2 from = xform.to_screen(b[0]);
        for (int k = 1; k <= k_chords; ++k)
        {
            const float  v = float(k) / k_chords, u = 1.f - v;
            const float2 to = xform.to_screen(u * u * u * b[0] + 3.f * u * u * v * b[1] + 3.f * u * v * v * b[2] +
                                              v * v * v * b[3]);
            const float2 along = to - from;
            const float  len2  = dot(along, along);
            const float  w     = len2 > 0.f ? std::clamp(dot(screen_pos - from, along) / len2, 0.f, 1.f) : 0.f;
            if (const float d = length(screen_pos - (from + along * w)); d <= best)
            {
                best  = d;
                span  = s;
                t     = (float(k - 1) + w) / k_chords;
                found = true;
            }
            from = to;
        }
    }
    return found;
}

int path_point_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius, int selected)
{
    const int  n   = path_anchor_count(a);
    const auto hit = [&](int index)
    {
        const float2 d = abs(xform.to_screen(a.points[size_t(index)]) - screen_pos);
        return std::max(d.x, d.y) <= radius;
    };

    if (selected >= 0 && selected < n)
        for (int index : {selected * 3, selected * 3 + 2})
        {
            if (path_handle_used(a, index) && a.points[size_t(index)] != a.points[size_t(selected) * 3 + 1] &&
                hit(index))
                return index;
        }
    for (int k = n - 1; k >= 0; --k)
        if (hit(k * 3 + 1))
            return k * 3 + 1;
    return -1;
}

bool becomes_path(Annotation::Shape shape)
{
    return shape == Annotation::Shape::Freehand || shape == Annotation::Shape::Line ||
           shape == Annotation::Shape::Rect || shape == Annotation::Shape::Ellipse;
}

Annotation to_path(const Annotation &a)
{
    if (!becomes_path(a.shape))
        return a;

    Annotation path = a;
    path.shape      = Annotation::Shape::Path;
    path.smooth     = false;
    path.closed     = a.shape == Annotation::Shape::Rect || a.shape == Annotation::Shape::Ellipse;
    path.points.clear();

    const float2 lo{std::min(a.p0().x, a.p1().x), std::min(a.p0().y, a.p1().y)};
    const float2 hi{std::max(a.p0().x, a.p1().x), std::max(a.p0().y, a.p1().y)};
    if (a.shape == Annotation::Shape::Rect)
        for (float2 corner : {lo, float2{hi.x, lo.y}, hi, float2{lo.x, hi.y}}) append_path_anchor(path, corner);
    else if (a.shape == Annotation::Shape::Ellipse)
    {
        // An anchor at the end of each half axis, its handles this fraction of the other axis along the tangent.
        constexpr float k_quarter = 0.5522847f;
        const float2    center = 0.5f * (lo + hi), radii = 0.5f * (hi - lo);
        const float2    out[4] = {{1.f, 0.f}, {0.f, 1.f}, {-1.f, 0.f}, {0.f, -1.f}};
        for (const float2 &o : out)
            for (float side : {-1.f, 0.f, 1.f})
                path.points.push_back(center + radii * (o + side * k_quarter * float2{-o.y, o.x}));
    }
    else
    {
        // a line's two ends, or a scribble's points with the handles its smoothing gave them
        const std::vector<float2> through =
            a.shape == Annotation::Shape::Line ? std::vector<float2>{a.p0(), a.p1()} : a.points;
        for (const auto &p : through) append_path_anchor(path, p);
        if (a.shape == Annotation::Shape::Freehand && a.smooth)
            for (size_t i = 0; i + 1 < through.size(); ++i)
            {
                float2 b[4];
                catmull_rom_span(through, i, b);
                path.points[i * 3 + 2] = b[1];
                path.points[i * 3 + 3] = b[2];
            }
    }
    return path;
}

std::vector<float2> annotation_path(const Annotation &a)
{
    if (a.shape == Annotation::Shape::Path)
    {
        std::vector<float2> out;
        if (path_anchor_count(a) > 0)
            out.push_back(a.points[1]);
        for (int s = 0; s < path_span_count(a); ++s)
        {
            float2 b[4];
            path_span(a, s, b);
            flatten_cubic(out, b[0], b[1], b[2], b[3]);
        }
        return out;
    }

    if (!a.smooth || a.shape != Annotation::Shape::Freehand || a.points.size() < 2)
        return a.points;

    std::vector<float2> out;
    out.reserve((a.points.size() - 1) * k_curve_samples + 1);
    out.push_back(a.points.front());

    for (size_t i = 0; i + 1 < a.points.size(); ++i)
    {
        float2 b[4];
        catmull_rom_span(a.points, i, b);
        for (int k = 1; k <= k_curve_samples; ++k)
        {
            const float t = float(k) / float(k_curve_samples), u = 1.f - t;
            out.push_back(u * u * u * b[0] + 3.f * u * u * t * b[1] + 3.f * u * t * t * b[2] + t * t * t * b[3]);
        }
    }
    return out;
}

std::vector<float2> simplify_polyline(const std::vector<float2> &path, float tolerance)
{
    if (path.size() < 3 || tolerance <= 0.f)
        return path;

    // Iterative Ramer-Douglas-Peucker: keep the endpoints, keep whichever point between them strays
    // furthest if it strays far enough, and consider the two halves it makes in turn. Iterative rather
    // than recursive because a captured scribble can be thousands of points long.
    std::vector<bool>                      keep(path.size(), false);
    std::vector<std::pair<size_t, size_t>> spans{{0, path.size() - 1}};
    keep.front() = keep.back() = true;

    while (!spans.empty())
    {
        const auto [first, last] = spans.back();
        spans.pop_back();
        if (last <= first + 1)
            continue;

        size_t worst   = first;
        float  worst_d = 0.f;
        for (size_t i = first + 1; i < last; ++i)
            if (const float d = distance_to_segment(path[i], path[first], path[last]); d > worst_d)
            {
                worst   = i;
                worst_d = d;
            }

        if (worst_d > tolerance)
        {
            keep[worst] = true;
            spans.push_back({first, worst});
            spans.push_back({worst, last});
        }
    }

    std::vector<float2> out;
    out.reserve(path.size());
    for (size_t i = 0; i < path.size(); ++i)
        if (keep[i])
            out.push_back(path[i]);
    return out;
}

/// Corner \p index of a box once it flips: across x, left exchanges with right, and across y, top with bottom.
static int flipped_corner(int index, bool flip_x, bool flip_y)
{
    static constexpr int mirrored_x[4] = {1, 0, 3, 2}, mirrored_y[4] = {3, 2, 1, 0};
    if (flip_x)
        index = mirrored_x[index];
    if (flip_y)
        index = mirrored_y[index];
    return index;
}

int move_annotation_handle(Annotation &a, int index, float2 to, const VgTransform *xform)
{
    if (a.shape == Annotation::Shape::Text)
    {
        float2 lo, extent;
        if (!xform || index < 0 || index > 3 || !text_extent(a, *xform, lo, extent))
            return index;

        // The corner opposite the one being dragged stays where it is.
        const bool   left = index == 0 || index == 3, top = index == 0 || index == 1;
        const float2 fixed{left ? lo.x + extent.x : lo.x, top ? lo.y + extent.y : lo.y};

        // Glyphs cannot be stretched, so the box's new height is what the font size follows. A drag that
        // would turn it inside out is ignored.
        const float height = std::abs(to.y - fixed.y);
        if (height <= 0.f || extent.y <= 0.f || a.font_size <= 0.f)
            return index;

        // The size the drag asks for, and the size it can have. The box has to follow the second: sized
        // from what was asked for, it would keep growing after the size stopped, and the corner meant to
        // stay put would slide away in whichever direction that corner is measured from.
        const float size =
            std::clamp(a.font_size * (height / extent.y), Annotation::MinFontSize, Annotation::MaxFontSize);
        const float ratio = size / a.font_size;

        const float2 new_extent = extent * ratio;
        const float2 new_lo{to.x >= fixed.x ? fixed.x : fixed.x - new_extent.x,
                            to.y >= fixed.y ? fixed.y : fixed.y - new_extent.y};

        a.font_size = size;
        a.p0()      = new_lo + text_anchor_offset(a.text_align, new_extent);

        // a box that lands across the fixed corner has the cursor holding another of its corners
        return flipped_corner(index, left ? to.x > fixed.x : to.x < fixed.x, top ? to.y > fixed.y : to.y < fixed.y);
    }

    if (a.shape == Annotation::Shape::Line || a.shape == Annotation::Shape::Arrow)
    {
        if (index == 0)
            a.p0() = to;
        else if (index == 1)
            a.p1() = to;
        return index; // an endpoint is an endpoint however the line is turned around
    }

    if (!Annotation::boxed(a.shape))
        return index;

    const Box2f before = a.bounds();
    float2      lo = before.min, hi = before.max;

    // Corners move both of their edges; the midpoints that follow them move only the edge they sit on, in
    // the order annotation_handles() lays them out.
    switch (index)
    {
    case 0: lo = to; break;
    case 1: hi.x = to.x, lo.y = to.y; break;
    case 2: hi = to; break;
    case 3: lo.x = to.x, hi.y = to.y; break;
    case 4: lo.y = to.y; break;
    case 5: hi.x = to.x; break;
    case 6: hi.y = to.y; break;
    case 7: lo.x = to.x; break;
    default: return index;
    }

    // A drag past the far side leaves lo above hi; ordering them here keeps the first point the low corner,
    // which is what every reader of a Rect or Ellipse assumes.
    const bool   flip_x = lo.x > hi.x, flip_y = lo.y > hi.y;
    const float2 to_lo{std::min(lo.x, hi.x), std::min(lo.y, hi.y)};
    const float2 to_hi{std::max(lo.x, hi.x), std::max(lo.y, hi.y)};

    // Every point moves with the box: for a Rect or Ellipse, whose two points are its corners, that is the
    // corner drag itself, and for a scribble it scales the whole path. An axis the box has no extent along
    // cannot be scaled, so those points go to the new edge.
    const float2 extent = before.max - before.min;
    for (auto &p : a.points)
    {
        const float2 t{extent.x > 0.f ? (p.x - before.min.x) / extent.x : 0.f,
                       extent.y > 0.f ? (p.y - before.min.y) / extent.y : 0.f};
        p = to_lo + t * (to_hi - to_lo);
    }

    // Ordering lo and hi renumbers the corner the cursor is holding, and the edge midpoints follow their edges.
    if (index < 4)
        index = flipped_corner(index, flip_x, flip_y);
    else
    {
        if (flip_y && (index == 4 || index == 6))
            index = index == 4 ? 6 : 4;
        if (flip_x && (index == 5 || index == 7))
            index = index == 5 ? 7 : 5;
    }
    return index;
}
