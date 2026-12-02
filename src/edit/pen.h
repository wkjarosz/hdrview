//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "annotations.h"
#include "fwd.h"

#include <vector>

/** \name How near the mouse has to be, in screen pixels
    The annotate tool's handles are squares of the first, an annotation is picked up within the second of what
    is drawn of it, and a path's curve within that of its stroke.
*/
///@{
float annotation_handle_radius();
float annotation_slop();
float path_curve_tolerance(const Annotation &a, const VgTransform &xform);
///@}

/// The pen: what the annotate tool does with the selected path, an anchor or a handle at a time.
/**
    A path is drawn by a click to an anchor, a drag from it pulling the anchor's handles out, until Enter or a
    double click ends it or a click on its first anchor closes it; Escape takes the last anchor back. Afterwards
    a drag moves an anchor with its handles, or a handle, which turns the one across from it; Alt pulls an anchor's
    handles out afresh, or moves a handle alone. With Ctrl a click on the curve inserts an anchor, as a double
    click does, and one on an anchor removes it. The mouse and the keys are read from Dear ImGui.
*/
struct PathPen
{
    bool drawing = false; ///< Whether a click adds an anchor to the selected path, as it does until the path is ended
    int  anchor  = -1;    ///< The anchor selected, whose handles show and which Delete removes, or -1
    int  point   = -1;    ///< The point a drag is moving, as an index into the path's points
    bool pulling = false; ///< Whether that drag pulls both of an anchor's handles out of it

    /// What a click would do where the mouse is.
    enum class Click
    {
        None,
        AddAnchor,    ///< Add an anchor to the path being drawn, or begin a path
        ClosePath,    ///< Join the path being drawn to its first anchor
        MoveAnchor,   ///< Drag an anchor, its handles with it
        PullHandles,  ///< Drag an anchor's two handles out of it afresh
        RemoveAnchor, ///< Take an anchor out of the path
        MoveHandle,   ///< Drag a handle, the one across turning with it
        BreakHandle,  ///< Drag a handle alone, which makes its anchor a corner
        InsertAnchor  ///< Put an anchor on the curve
    };
    struct Target
    {
        Click click = Click::None;
        int   point = -1;  ///< The anchor or handle under the mouse, as an index into the path's points
        int   span  = -1;  ///< The span under the mouse
        float t     = 0.f; ///< And how far along it
    };
    /// What a click would do, from where the mouse is and the modifiers held, which update() then does.
    /**
        \param list        The image's annotations
        \param selected    Which of them is selected, or -1
        \param draws_paths Whether a path is the shape the annotate tool draws, so that a click begins one
    */
    Target target(const std::vector<Annotation> &list, int selected, bool draws_paths, const VgTransform &xform) const;

    /// The mark to show beside the mouse for \p click, or null: a plus to add, a minus to remove, a ring to close
    /// the path, a caret to reshape an anchor's handles.
    static const char *mark(Click click);
    /// Whether \p click begins a drag that moves what is under the mouse, which the mouse's own cursor can say.
    static bool moves(Click click) { return click == Click::MoveAnchor || click == Click::MoveHandle; }

    /// What update() did with this frame's input.
    enum class Result
    {
        Ignored,   ///< Nothing: the input is the caller's
        Handled,   ///< Took it
        DragBegan, ///< Took it, and a drag of a point is under way, for update() to be told of
        DragEnded, ///< Took it, and that drag is over
        Discarded  ///< Took it, and removed the selected path, which had too few anchors to draw
    };
    /// Respond to the mouse and the keys over annotation \p selected of \p img, if it is a path.
    /**
        An edit that is over at once goes into the image's history by name. \p pixel is where the mouse is in the
        image. \p dragging says whether the drag a DragBegan began is still under way, and \p before takes the
        path as it was when one begins, for the caller to put back if the drag is canceled.
    */
    Result update(Image &img, int selected, float2 pixel, const VgTransform &xform, bool dragging, Annotation &before);
};
