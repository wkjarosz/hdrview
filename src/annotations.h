//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "box.h"
#include "fwd.h"
#include "json.h"
#include "vector_overlay.h"

#include <string>
#include <vector>

/// A shape the user drew over an image, in that image's pixel coordinates.
/**
    Markup over the image, not part of it: an edit of the annotations is an entry in the image's history like
    any other (AnnotationsUndo in edit/undo.h), but never marks the image modified, and reaches the pixels only
    when an annotation is rasterized on request (edit/rasterize.h). So an image a renderer owns can carry them as
    freely as one from a file.
    They are kept as shapes, addressable one at a time, and flattened into Image::vector_overlay's commands
    to be drawn.

    Geometry is in image pixels, a string's size among it, so it stays on the feature it was drawn over as
    the view is panned and zoomed. Stroke widths are in *screen* pixels, so a line stays easy to see at any
    zoom.
*/
struct Annotation
{
    /// The shapes a user can draw.
    enum class Shape : int
    {
        Rect = 0,
        Ellipse,
        Line,
        Arrow,
        Text,
        Freehand,
        Path,

        COUNT
    };

    Shape shape = Shape::Rect;

    /// Geometry, in image pixel coordinates. Never empty, so p0() and p1() always name a point.
    /**
        Freehand is the path as drawn; every other shape uses the first and last alone. Rect and Ellipse
        take them as opposite corners, in either order, Line and Arrow as tail and head, an arrow's head
        being at p1, and Text as its anchor. A Path is a chain of cubic Beziers, three points to an anchor: the
        handle its curve arrives by, the anchor itself, and the handle it leaves by; see the path functions below.
    */
    std::vector<float2> points{float2{0.f, 0.f}, float2{0.f, 0.f}};

    float2       &p0() { return points.front(); }
    float2       &p1() { return points.back(); }
    const float2 &p0() const { return points.front(); }
    const float2 &p1() const { return points.back(); }

    /// Outline of a shape, and the color of a Text annotation's glyphs.
    /** A subdued forest green: legible over most images, and not the white or orange a renderer uses. */
    float4 stroke_color{0.133f, 0.545f, 0.133f, 1.f};
    /// Interior of a closed shape. Alpha zero means unfilled, which is the default and the common case.
    float4 fill_color{0.f, 0.f, 0.f, 0.f};

    float stroke_width = 2.f;
    float font_size    = 16.f; ///< Shape::Text only

    /// Whether each size is in image pixels, and so zooms with what it marks, or in screen pixels.
    /**
        The protocol carries this per command, as VgCommand::ScaleKind, and these are what it is set from.
        A stroke defaults to screen pixels, so a line stays visible however far out the view is, and a font
        to image pixels, so a string stays the size of the feature it labels.
    */
    bool stroke_width_relative = false;
    bool font_size_relative    = true;
    /// Which face a Shape::Text is drawn in, as a NanoVG face name; see annotation_font_faces().
    std::string font_face = "sans";
    /// VgCommand::TextAlign flags, saying where p0 sits relative to the text it anchors.
    VgCommand::TextAlign text_align = VgCommand::TextAlign_Left | VgCommand::TextAlign_Top;

    std::string text;  ///< What a Shape::Text annotation says
    std::string label; ///< What the panel's row says; display_label() supplies one when this is empty

    /// Whether a Freehand path is curved through its points. The points are the same either way.
    bool smooth = false;

    /// Whether a Path's last anchor is joined to its first by one more curve.
    bool closed = false;

    bool visible = true; ///< Drawn, and hit-tested; an invisible annotation is neither
    bool locked  = false;

    /// Axis-aligned bounds of the geometry, in image pixel coordinates.
    /** A stroke straddles the outline, so what is drawn reaches past this; callers pad it themselves. */
    Box2f bounds() const;

    /// What the panel's row shows: the label, else the text, else the shape's name.
    std::string display_label() const;

    /// The most handles any shape shows: four corners and four edge midpoints.
    static constexpr int MaxHandles = 8;

    /// What a font size is kept between, in image pixels.
    static constexpr float MinFontSize = 1.f, MaxFontSize = 4096.f;

    /// Whether \p shape is resized by a box around it.
    static bool boxed(Shape shape)
    {
        return shape == Shape::Rect || shape == Shape::Ellipse || shape == Shape::Freehand;
    }
};

/// Whether two annotations are the same in every field, which is how the history tells that one was edited.
bool operator==(const Annotation &a, const Annotation &b);
inline bool operator!=(const Annotation &a, const Annotation &b) { return !(a == b); }

/// Read and write an annotation as a session file stores it.
/**
    A field added to Annotation has to be added to both of these and to operator==, and to the round-trip test
    that sweeps every field, or it will quietly come back as its default.
*/
void to_json(json &j, const Annotation &a);
void from_json(const json &j, Annotation &a);

/// Screen pixels per unit of \p a's font size, and of its stroke width.
/**
    That is \p scale when the size is relative, and one when it is not. These are the only places that say
    what the two flags mean; everything that has to know asks here. Measuring is linear in a font's size, so
    a string measured at font_size scales by the first into screen pixels, and dividing by \p scale again
    brings it back to image ones.
*/
float font_size_scale(const Annotation &a, float scale);
float stroke_width_scale(const Annotation &a, float scale);

/// Where \p a's text sits, in image coordinates, or false when \p xform cannot measure it.
bool text_extent(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &extent);

/// The same box in screen coordinates.
/** \p lo is the upper-left corner whichever way the view is flipped. Drawing and hit testing both read this. */
bool text_screen_box(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &hi);

/// The faces a text annotation can be drawn in; the viewport falls back to the first for any other.
struct AnnotationFace
{
    const char *name;  ///< NanoVG face name, as stored and as the overlay interpreter expects it
    const char *label; ///< What the font popup calls it
};
const std::vector<AnnotationFace> &annotation_font_faces();

/// Human-readable name for \p shape, as the panel and the shape picker show it.
const char *annotation_shape_name(Annotation::Shape shape);

/// Flatten every visible annotation of \p annotations, in order, so later ones draw over earlier ones.
std::vector<VgCommand> to_vg_commands(const std::vector<Annotation> &annotations, float scale);

/// Where \p a's handles sit, in image coordinates; returns how many were written to \p out.
/**
    A boxed shape reports four corners, in the order (lo, hi.x/lo.y, hi, lo.x/hi.y), then the midpoints of
    the edges leading away from each; Line and Arrow their two endpoints; Text its four corners, and none
    when \p xform cannot measure it; a Path none, its anchors being taken hold of through path_point_at(). Drawing
    and hit testing both read this, so a handle is where it looks.
*/
int annotation_handles(const Annotation &a, float2 out[Annotation::MaxHandles], const VgTransform *xform = nullptr);

/// Index of \p a's handle whose square of half-size \p radius holds \p screen_pos, or -1 if none does.
int handle_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius);

/// The polyline \p a is drawn as: its points, or the curve sampled through them.
/** Hit testing reads this too, so what is clicked is what is drawn. */
std::vector<float2> annotation_path(const Annotation &a);

/// The cubic Bezier \p b that runs from \p p1 to \p p2 on the smooth curve through all four points.
/**
    A centripetal Catmull-Rom spline, which passes through every point and, unlike the uniform one, neither loops
    nor overshoots where the points are unevenly spaced. \p p0 and \p p3 only steer it: an end of a path hands in
    its own point for the neighbor it lacks, and the curve leaves it without a tangent. A scribble's smoothing and
    a brush stroke's are both this.
*/
void catmull_rom_bezier(float2 p0, float2 p1, float2 p2, float2 p3, float2 b[4]);

/// Append the cubic Bezier from \p b0 to \p b3 to \p out as points no further than \p tolerance from it.
/**
    \p b0 itself is not appended, being the last point of whatever the curve continues.
*/
void flatten_cubic(std::vector<float2> &out, float2 b0, float2 b1, float2 b2, float2 b3, float tolerance = 0.05f);

/** \name Paths
    A Shape::Path's points come three to an anchor, so anchor \p k is point 3k + 1, with the handle its curve
    arrives by before it and the one it leaves by after. A span is the curve from one anchor to the next; a closed
    path has one more, from the last anchor back to the first. An open path keeps its two outer handles, unused,
    so closing and opening it lose nothing.
*/
///@{
int path_anchor_count(const Annotation &a);
int path_span_count(const Annotation &a);
/// The four control points of span \p span.
void path_span(const Annotation &a, int span, float2 b[4]);
/// Whether point \p index, a handle, shapes the curve: all do but the first and the last of an open path.
bool path_handle_used(const Annotation &a, int index);
/// Add an anchor at \p at to the end, a corner: its handles lie on it.
void append_path_anchor(Annotation &a, float2 at);
/// Move point \p index to \p to: an anchor takes its handles along, and a handle turns the one across from it.
/**
    The handle across keeps its length and stays in line, so the curve stays smooth through the anchor, unless
    \p mirror is false, which leaves it where it is and makes the anchor a corner.
*/
void move_path_point(Annotation &a, int index, float2 to, bool mirror = true);
/// Pull anchor \p anchor's handles out of it: the one it leaves by to \p to, and the other as far the other way.
void pull_path_handles(Annotation &a, int anchor, float2 to);
/// Split span \p span at parameter \p t with a new anchor, which leaves the curve as it was; the anchor's number.
int insert_path_anchor(Annotation &a, int span, float t);
/// Remove anchor \p anchor; false, and nothing removed, when that would leave fewer than two.
bool remove_path_anchor(Annotation &a, int anchor);
/// Remove the anchors \p a's curve misses least until it is down to \p spans spans; how many went.
/**
    The removal of Wang et al., "Bezier Spline Simplification Using Locally Integrated Error Metrics" (SIGGRAPH
    Asia 2023), by its two-to-one operation alone: an anchor goes by one curve taking the place of the two it
    joined, fitted to them with only its handles' lengths free. The least missed goes first, from a priority
    queue: the one whose going moves the curve least from where it ran at the start, so that removals do not add
    up to a drift unseen. One that insert_path_anchor() added comes out again exactly, and first. A corner stays,
    as do an open path's two ends, so a path may be left with more spans than asked for.
*/
int simplify_path(Annotation &a, int spans);
/// The span within \p tolerance screen pixels of \p screen_pos and the parameter nearest it there, or false.
bool path_span_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float tolerance, int &span,
                  float &t);
/// The point of \p a a press at \p screen_pos takes hold of, or -1: an anchor, or a handle of anchor \p selected.
/**
    Handles first, since one pulled a short way lies over its anchor's square. A handle lying on its anchor cannot
    be taken hold of, and none of an open path's two unused ones.
*/
int path_point_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius, int selected);
/// Whether an annotation of \p shape can be made a path: all but text, an arrow, whose head a path has none of,
/// and a path itself.
bool becomes_path(Annotation::Shape shape);
/// \p a as a path that draws the same, or \p a itself when its shape does not become one.
/**
    A scribble's points become the anchors, with the handles its smoothing gave them; a line its two ends; a
    rectangle its four corners, closed; and an ellipse four anchors at the ends of its axes, closed, whose handles
    make the usual cubic approximation of a quarter turn, within three parts in ten thousand of the radius.
*/
Annotation to_path(const Annotation &a);
///@}

/// Drop the points of \p path that stray less than \p tolerance from the line their neighbors describe.
/** Ramer-Douglas-Peucker, run once on a captured scribble, which holds far more points than its shape. */
std::vector<float2> simplify_polyline(const std::vector<float2> &path, float tolerance);

/// Move \p a's handle \p index to \p to, both in image coordinates; returns that handle's index afterwards.
/**
    Dragged past its opposite, the shape turns inside out, which re-orders it and so renumbers its handles.
    The index comes back so a drag held across the crossing keeps hold of the same corner.

    Text has no geometry to stretch: its box scales the font size by how much taller the box became, and
    moves the anchor to hold the opposite corner still.
*/
int move_annotation_handle(Annotation &a, int index, float2 to, const VgTransform *xform = nullptr);

/// Index of the annotation under \p screen_pos, searched front to back so the topmost wins, or -1.
/** \p slop widens every shape by that many screen pixels. Invisible and locked ones are skipped. */
int annotation_at(const std::vector<Annotation> &annotations, float2 screen_pos, const VgTransform &xform, float slop);
