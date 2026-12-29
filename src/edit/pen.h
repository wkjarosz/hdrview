//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "annotations.h"
#include "fwd.h"

#include <imgui.h>

#include <vector>

/** \name How near the mouse has to be, in screen pixels
    resize_handle_radius() is the radius of the round handles that resize a shape or the selection, in whole
    pixels.
    annotation_handle_radius() is half the side of a path anchor's square. A click within annotation_slop() of an
    annotation picks it. path_curve_tolerance() adds half the stroke width, so it measures from the stroke's edge.
*/
///@{
float resize_handle_radius();
float annotation_handle_radius();
float annotation_slop();
float path_curve_tolerance(const Annotation &a, const VgTransform &xform);
///@}

/// The mouse cursor that shows the direction in which \p a's handle \p index resizes it on screen.
/** The end of a line moves in any direction, so its cursor shows all of them. */
ImGuiMouseCursor resize_cursor(const Annotation &a, int index, const VgTransform &xform);

/// The pen, with which the annotate tool draws and edits the selected path.
/**
    While a path is being drawn, each click adds an anchor, and dragging from it pulls out the anchor's handles.
    Enter or a double click ends the path, a click on its first anchor closes it, and Escape removes the last
    anchor. After that, dragging an anchor moves it with its handles, and dragging a handle rotates the opposite
    handle with it. With Alt, dragging an anchor pulls its handles out anew, and dragging a handle moves it alone.
    Ctrl+click on the curve inserts an anchor, as a double click does, and Ctrl+click on an anchor removes it.
    PathPen reads the mouse and keys from Dear ImGui.
*/
struct PathPen
{
    bool drawing = false; ///< Whether a click adds an anchor to the selected path, as it does until the path is ended
    int  anchor  = -1;    ///< The selected anchor, whose handles are drawn and which Delete removes, or -1
    int  point   = -1;    ///< The point a drag is moving, as an index into the path's points
    bool pulling = false; ///< Whether that drag pulls out both handles of an anchor
    float2 grab{0.f};       ///< From the mouse to that point when the drag began, in image pixels

    /// What a click would do where the mouse is.
    enum class Click
    {
        None,
        AddAnchor,    ///< Add an anchor to the path being drawn, or begin a path
        ClosePath,    ///< Join the path being drawn to its first anchor
        MoveAnchor,   ///< Drag an anchor and its handles
        PullHandles,  ///< Drag both handles out of an anchor anew
        RemoveAnchor, ///< Remove an anchor from the path
        MoveHandle,   ///< Drag a handle, rotating the opposite handle with it
        BreakHandle,  ///< Drag a handle alone, which makes its anchor a corner
        InsertAnchor  ///< Insert an anchor on the curve
    };
    struct Target
    {
        Click click = Click::None;
        int   point = -1;  ///< The anchor or handle under the mouse, as an index into the path's points
        int   span  = -1;  ///< The span under the mouse
        float t     = 0.f; ///< The curve parameter along that span
    };
    /// What a click would do at the mouse position with the current modifiers, as update() carries it out.
    /**
        \param list        The image's annotations
        \param selected    Which of them is selected, or -1
        \param draws_paths Whether the annotate tool draws paths, so that a click on empty space begins one
    */
    Target target(const std::vector<Annotation> &list, int selected, bool draws_paths, const VgTransform &xform) const;

    /// The mark to draw beside the mouse for \p click, or null.
    /**
        "+" means add an anchor, "-" remove one, "o" close the path, and "^" reshape an anchor's handles.
    */
    static const char *mark(Click click);
    /// Whether \p click begins a drag that moves what is under the mouse, which the move cursor indicates.
    static bool moves(Click click) { return click == Click::MoveAnchor || click == Click::MoveHandle; }

    /// What update() did with this frame's input.
    enum class Result
    {
        Ignored,   ///< Left the input to the caller
        Handled,   ///< Handled the input
        DragBegan, ///< Began a drag of a point; the caller passes \p dragging to update() until it ends
        DragEnded, ///< Ended that drag
        Discarded  ///< Removed the selected path, which had too few anchors to draw
    };
    /// Handle the mouse and keys for annotation \p selected of \p img, if it is a path edited by its anchors.
    /**
        An edit that completes in one click goes into the image's history under its name. \p pixel is the mouse
        position in the image. \p dragging is true while a drag that returned DragBegan is in progress. When a
        drag begins, update() copies the path into \p before, which the caller restores if the drag is canceled.
    */
    Result update(Image &img, int selected, float2 pixel, const VgTransform &xform, bool dragging, Annotation &before);
};
