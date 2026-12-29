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
    Annotations are markup over the image, not part of its pixels. An edit of the annotations is an entry in the
    image's history (AnnotationsUndo in edit/undo.h), but it does not mark the image modified. Annotations change
    the pixels only when the user rasterizes one (edit/rasterize.h), so an image that a renderer owns can carry
    them as freely as one loaded from a file.
    We store annotations as shapes, addressable one at a time, and flatten them into Image::vector_overlay's
    commands to draw them.

    Geometry is in image pixels, and so is a font size by default, so an annotation stays on the feature it was
    drawn over as the view is panned and zoomed. Stroke widths are in *screen* pixels by default, so a line is
    easy to see at any zoom.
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

    /// Geometry in image pixel coordinates; never empty, so p0() and p1() are always valid.
    /**
        Freehand uses every point, as drawn; the other shapes use only the first and last. Rect and Ellipse use
        them as opposite corners, in either order. Line and Arrow use them as tail and head, with the arrowhead at
        p1. Text uses p0 as its anchor. A Path is a chain of cubic Beziers with three points per anchor: the
        incoming handle, the anchor, and the outgoing handle; see the path functions below.
    */
    std::vector<float2> points{float2{0.f, 0.f}, float2{0.f, 0.f}};

    float2       &p0() { return points.front(); }
    float2       &p1() { return points.back(); }
    const float2 &p0() const { return points.front(); }
    const float2 &p1() const { return points.back(); }

    /// Outline of a shape, and the color of a Text annotation's glyphs.
    /** The default is a subdued forest green, legible over most images and unlike a renderer's white or orange. */
    float4 stroke_color{0.133f, 0.545f, 0.133f, 1.f};
    /// Interior of a closed shape; alpha zero, the default, means unfilled.
    float4 fill_color{0.f, 0.f, 0.f, 0.f};

    float stroke_width = 2.f;
    float font_size    = 16.f; ///< Shape::Text only

    /// Whether each size is in image pixels, and so zooms with the image, or in screen pixels.
    /**
        These set VgCommand::ScaleKind, which the overlay protocol carries per command. A stroke defaults to
        screen pixels, so a line is visible at any zoom. A font defaults to image pixels, so a string stays the
        size of the feature it labels.
    */
    bool stroke_width_relative = false;
    bool font_size_relative    = true;
    /// Which face a Shape::Text is drawn in, as a NanoVG face name; see annotation_font_faces().
    std::string font_face = "sans";
    /// Where p0 lies relative to the text, as VgCommand::TextAlign flags.
    VgCommand::TextAlign text_align = VgCommand::TextAlign_Left | VgCommand::TextAlign_Top;

    std::string text;  ///< The string a Shape::Text annotation draws
    std::string label; ///< Name in the Annotations panel; when empty, display_label() supplies one

    /// Whether a Freehand path is drawn as a curve through its points, which are the same either way.
    bool smooth = false;

    /// Whether a Path's last anchor is joined to its first by one more curve.
    bool closed = false;

    /// Whether a Path is edited by the box around it, as the other shapes are, instead of by its points.
    bool whole = false;

    /// The rotation of a boxed() shape about its box's center, in radians, from the image's x axis toward its y axis.
    /**
        The points store the shape before this rotation, and so does everything here that does not say otherwise.
        The box therefore turns with the shape, and a resize works along the box's own axes.
    */
    float angle = 0.f;

    bool visible = true; ///< Drawn, and hit-tested; an invisible annotation is neither
    bool locked  = false; ///< Not hit-tested, and not editable until unlocked

    /// Axis-aligned bounds of the geometry before its rotation, in image pixel coordinates.
    /** The stroke straddles the outline and extends past these bounds; callers add that padding. */
    Box2f bounds() const;

    /// The name shown in the Annotations panel: the label, else the text, else the shape's name.
    std::string display_label() const;

    /// The most handles any shape shows: four corners and four edge midpoints.
    static constexpr int MaxHandles = 8;

    /// Limits on a font size, in image pixels.
    static constexpr float MinFontSize = 1.f, MaxFontSize = 4096.f;

    /// Whether a box around this annotation resizes and rotates it.
    bool boxed() const
    {
        return shape == Shape::Rect || shape == Shape::Ellipse || shape == Shape::Freehand ||
               (shape == Shape::Path && whole);
    }
    /// Whether this is a path that the pen edits by its anchors and handles.
    bool has_anchors() const { return shape == Shape::Path && !whole; }
};

/// Whether two annotations match in every field; record_annotation_edit() uses this to detect an edit.
bool operator==(const Annotation &a, const Annotation &b);
inline bool operator!=(const Annotation &a, const Annotation &b) { return !(a == b); }

/// Read and write an annotation as a session file stores it.
/**
    A field added to Annotation must be added to both of these, to operator==, and to the round-trip test that
    sweeps every field. Otherwise it reads back as its default.
*/
void to_json(json &j, const Annotation &a);
void from_json(const json &j, Annotation &a);

/// Screen pixels per unit of \p a's font size, and of its stroke width.
/**
    The factor is \p scale when the size is relative, and one when it is not. Only these two functions interpret
    the two flags; all other code calls them. Text measurement is linear in font size, so multiplying a string
    measured at font_size by font_size_scale() gives screen pixels, and dividing by \p scale gives image pixels.
*/
float font_size_scale(const Annotation &a, float scale);
float stroke_width_scale(const Annotation &a, float scale);

/// The box that \p a's text occupies, in image coordinates, or false if it cannot be measured.
bool text_extent(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &extent);

/// The same box in screen coordinates.
/** \p lo is the upper-left corner however the view is flipped. Drawing and hit testing both use this. */
bool text_screen_box(const Annotation &a, const VgTransform &xform, float2 &lo, float2 &hi);

/// The faces a text annotation can be drawn in; we draw any other face as the first.
struct AnnotationFace
{
    const char *name;  ///< NanoVG face name, as stored and as passed to the overlay interpreter
    const char *label; ///< Name shown in the font popup
};
const std::vector<AnnotationFace> &annotation_font_faces();

/// Human-readable name for \p shape, as the panel and the shape picker show it.
const char *annotation_shape_name(Annotation::Shape shape);
/// The name of \p a's shape, or "Shape" for a path that is edited as a whole.
const char *annotation_shape_name(const Annotation &a);

/// Flatten every visible annotation of \p annotations, in order, so later ones draw over earlier ones.
std::vector<VgCommand> to_vg_commands(const std::vector<Annotation> &annotations, float scale);

/// Where \p a's handles sit, in image coordinates; returns how many were written to \p out.
/**
    A boxed shape has four corners, in the order (lo, hi.x/lo.y, hi, lo.x/hi.y), then the midpoint of the edge
    from each corner to the next, all rotated with it. Line and Arrow have their two endpoints. Text has its four
    corners, or none if it cannot be measured. A Path that is not whole has none here; path_point_at() finds its
    anchors and handles. Drawing and hit
    testing both use this list, so a handle is hit where it is drawn.
*/
int annotation_handles(const Annotation &a, float2 out[Annotation::MaxHandles], const VgTransform &xform);

/// Index of \p a's handle whose square of half-size \p radius holds \p screen_pos, or -1 if none does.
int handle_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius);

/// The polyline \p a is drawn as: its points, or the curve sampled through them.
/** Hit testing also uses this, so a click selects what is drawn. */
std::vector<float2> annotation_path(const Annotation &a);

/// The cubic Bezier \p b that runs from \p p1 to \p p2 on the smooth curve through all four points.
/**
    The curve is a centripetal Catmull-Rom spline. It passes through every point and, unlike the uniform spline,
    neither loops nor overshoots where the points are unevenly spaced. \p p0 and \p p3 only shape the tangents.
    At an end of a path, the caller passes the end point itself for the missing neighbor, which gives the span a
    zero-length handle at that end. Scribble smoothing and brush strokes both use this.
*/
void catmull_rom_bezier(float2 p0, float2 p1, float2 p2, float2 p3, float2 b[4]);

/// Append the cubic Bezier from \p b0 to \p b3 to \p out as points no further than \p tolerance from it.
/**
    \p b0 is not appended, since it is the end of whatever precedes this curve in \p out.
*/
void flatten_cubic(std::vector<float2> &out, float2 b0, float2 b1, float2 b2, float2 b3, float tolerance = 0.05f);

/** \name Paths
    A Shape::Path stores three points per anchor, so anchor \p k is point 3k + 1, with its incoming handle before
    it and its outgoing handle after it. A span is the curve from one anchor to the next; a closed path has one
    more span, from the last anchor back to the first. An open path keeps its two outer handles unused, so
    closing and reopening it preserves them.
*/
///@{
int path_anchor_count(const Annotation &a);
int path_span_count(const Annotation &a);
/// Whether handle \p index shapes the curve: all do except the outer two of an open path.
bool path_handle_used(const Annotation &a, int index);
/// Append a corner anchor at \p at, with both handles on the anchor.
void append_path_anchor(Annotation &a, float2 at);
/// Move point \p index to \p to; an anchor moves its handles with it, and a handle rotates the opposite one.
/**
    With \p mirror, the opposite handle keeps its length and stays collinear, so the curve stays smooth through
    the anchor. Without it, the opposite handle does not move and the anchor becomes a corner.
*/
void move_path_point(Annotation &a, int index, float2 to, bool mirror = true);
/// Set anchor \p anchor's outgoing handle to \p to and its incoming handle to the reflection of \p to.
void pull_path_handles(Annotation &a, int anchor, float2 to);
/// Split span \p span at parameter \p t with a new anchor, leaving the curve unchanged; returns the anchor's index.
int insert_path_anchor(Annotation &a, int span, float t);
/// Remove anchor \p anchor; returns false, removing nothing, if fewer than two anchors would remain.
bool remove_path_anchor(Annotation &a, int anchor);
/// Remove the anchors whose removal adds the least error until \p a has \p spans spans; returns how many it removed.
/**
    This is the two-to-one operation of Wang et al., "Bezier Spline Simplification Using Locally Integrated Error
    Metrics" (SIGGRAPH Asia 2023). Removing an anchor replaces the two spans it joins with one cubic, fitted to
    them with only its two handle lengths free. A priority queue orders the removals by error, which we measure
    against the curve as it was before simplification, so that successive removals cannot drift unnoticed. An
    anchor that insert_path_anchor() added is removed first and exactly. Corners and the two ends of an open path
    stay, so the result may have more spans than requested.
*/
int simplify_path(Annotation &a, int spans);
/// Find the span within \p tolerance screen pixels of \p screen_pos and the nearest parameter on it; false if none.
bool path_span_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float tolerance, int &span,
                  float &t);
/// The point of \p a that a click at \p screen_pos selects, or -1: an anchor, or a handle of anchor \p selected.
/**
    We test handles first, since a handle pulled a short way lies over its anchor's square. A handle that lies on
    its anchor cannot be picked, nor can an open path's two unused handles.
*/
int path_point_at(const Annotation &a, float2 screen_pos, const VgTransform &xform, float radius, int selected);
/// Whether \p a can be converted to a path that the pen edits.
/** All annotations can except text, an arrow (a path has no arrowhead), and such a path itself. */
bool becomes_path(const Annotation &a);
/// \p a converted to a path that draws the same, or \p a itself if becomes_path() is false for it.
/**
    The path's points include \p a's rotation. A whole path keeps its anchors.
    A scribble's points become anchors, with the handles of its smoothed curve. A line becomes its two ends, and a
    rectangle its four corners, closed. An ellipse becomes four anchors at the ends of its axes, closed, with
    handles that give the standard cubic approximation of a quarter circle, within 0.03% of the radius.
*/
Annotation to_path(const Annotation &a);
///@}

/// \p a with its rotation moved into its points, so that angle is zero and it draws the same.
/** A rectangle or ellipse becomes a whole path, since its two corners cannot store a rotation. */
Annotation apply_rotation(const Annotation &a);

/// Drop the points of \p path that lie within \p tolerance of the line through their neighbors.
/** Ramer-Douglas-Peucker; we run it once on each captured scribble, which is heavily oversampled. */
std::vector<float2> simplify_polyline(const std::vector<float2> &path, float tolerance);

/// Move \p a's handle \p index to \p to, both in image coordinates; returns that handle's index afterwards.
/**
    A rotated shape resizes along its box's axes, and the opposite side stays fixed. With \p keep_aspect, a box keeps
    its proportions: a corner scales it about the opposite corner, and an edge about the middle of the opposite edge.

    A drag past the opposite handle turns the shape inside out, which reorders its corners and renumbers its
    handles. We return the new index so that the caller can continue the drag with the same corner.

    Text cannot be stretched: dragging a corner of its box scales the font size by the change in the box's
    height, and moves the anchor so that the opposite corner stays fixed.
*/
int move_annotation_handle(Annotation &a, int index, float2 to, const VgTransform &xform, bool keep_aspect = false);

/// Move \p a's handle \p index by \p by, in image coordinates; otherwise the same as move_annotation_handle().
int drag_annotation_handle(Annotation &a, int index, float2 by, const VgTransform &xform, bool keep_aspect);

/// Index of the topmost annotation under \p screen_pos, or -1.
/** \p slop widens every shape by that many screen pixels. We skip invisible and locked annotations. */
int annotation_at(const std::vector<Annotation> &annotations, float2 screen_pos, const VgTransform &xform, float slop);
