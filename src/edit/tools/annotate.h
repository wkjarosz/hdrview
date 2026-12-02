//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "annotations.h"
#include "edit/pen.h"
#include "edit/tool.h"
#include "edit/toolbox.h"

#include <string>
#include <vector>

/// The annotate tool: draws, selects and edits an image's annotations, in the viewport and in the Annotations panel.
/**
    Dragging over empty space draws the chosen shape, dragging an annotation moves it, and dragging a handle of the
    selected annotation resizes it. PathPen edits the selected path. The edits for the selected annotation are
    commands(), which its context menu also lists. Code that edits annotations does not record history: frame()
    records any change once no drag, widget interaction or text entry is in progress.
*/
class AnnotateTool final : public Tool
{
public:
    AnnotateTool();

    bool draw_options(ToolContext &ctx) override;
    void update(ToolContext &ctx) override;
    void draw(const ToolContext &ctx) const override;
    /// Pressing the tool's key while it is selected cycles through the shapes.
    void reselect() override { set_shape(Annotation::Shape((int(m_shape) + 1) % int(Annotation::Shape::COUNT))); }
    void finish() override { cancel_drag(); }
    const std::vector<Command> &commands() const override { return m_commands; }
    bool                        draw_flyout(bool vertical) override;

    /** \name What goes on whichever tool is selected
        Under any tool, the user can select, restyle and rename annotations in the panel, and undo and redo.
    */
    ///@{
    /// Draw the Annotations panel into the current window.
    void draw_panel(ToolContext &ctx);
    /// Draw the selected annotation's context menu and record any finished edit; call once per frame.
    void frame(ToolContext &ctx);
    /// Draw the box, caret and selection of the text annotation being typed into, over the image.
    void draw_text_editing(const ToolContext &ctx) const;
    /// Cancel any drag and end any rename; call before an undo or redo.
    void settle();
    /// Select the annotation that an undo or redo changed relative to \p before, and reset the pen to match.
    void history_stepped(const ImagePtr &img, const std::vector<Annotation> &before);
    ///@}

private:
    /// What a drag is doing to the active annotation.
    enum class Drag
    {
        None,
        Creating,
        Moving,
        Resizing,
        PathPoint ///< The pen is moving an anchor or handle of a path
    };

    /// Index of the active annotation in \p img, or -1 if the active annotation is not in \p img.
    int active(const ConstImagePtr &img) const;
    /// Index of the active annotation in \p img, or -1 if there is none or it is locked.
    int editable(const ConstImagePtr &img) const;
    /// Make annotation \p index of \p img the active one, or none if \p index is -1.
    void set_active(int index, const ImagePtr &img = nullptr);
    /// Set the shape the tool draws, and show that shape as the tool's icon.
    void set_shape(Annotation::Shape shape);
    /// Cancel the current drag, restoring the annotation or removing one being created.
    void cancel_drag();
    /// Paint the annotations \p which into the image's pixels and remove them; see edit/rasterize.h.
    void rasterize(ToolContext &ctx, const std::vector<int> &which);
    /// Create, move and resize annotations with the mouse.
    void handle_mouse(ToolContext &ctx);
    void draw_menu(ToolContext &ctx);
    /// Draw the row of controls that edits an annotation, or the style of the next one.
    /**
        The row is \p width wide, or fills the rest of the line if \p width is 0.
    */
    void draw_controls(const ToolContext &ctx, Annotation &a, float width = 0.f);
    void draw_shape_picker(bool named, bool labeled);
    /// Draw the popup, opened from a row's font button, that sets a text annotation's face, size and alignment.
    void draw_font_popup(const ToolContext &ctx, Annotation &a, const ImVec2 &frame_padding, float item_spacing_x);
    const Command &command(const char *name) const;

    std::vector<Command> m_commands;

    /// The shape the tool draws, and the style each new annotation starts with.
    Annotation::Shape m_shape = Annotation::Shape::Rect;
    Annotation        m_style;

    /// The active annotation's index, and the image whose list it indexes.
    /**
        We store the image with the index because the index is meaningless once the current image changes.
        active() returns -1 unless the image matches. We say "active" because "selected" already refers to the
        rectangular ROI and to the channel-group selection.
    */
    ImagePtr m_active_on;
    int      m_active = -1;

    PathPen m_pen; ///< The pen for the active path

    Drag       m_drag        = Drag::None;
    int        m_drag_handle = -1;
    Annotation m_drag_start; ///< The annotation at mouse-down, which Escape restores
    float2     m_grab{0.f};  ///< Where in the image the drag began, for a move

    /// The context menu's state, set by a right click on an annotation.
    struct Menu
    {
        bool  open  = false; ///< Whether to open it this frame
        int   point = -1;    ///< The path anchor under the click, as an index into its points, or -1
        int   span  = -1;    ///< The path span under the click, or -1
        float t     = 0.f;   ///< The curve parameter along that span
    } m_menu;

    /// Set to open the active text annotation's row for typing, with the caret at the end.
    bool m_edit_text = false;

    /// The row the panel is renaming, or -1, and the name typed so far.
    int         m_renaming = -1;
    char        m_rename[128]{};
    std::string m_rename_was;    ///< The name before the rename, which Escape restores
    ImGuiID     m_rename_id = 0; ///< ID of the rename field, used to draw its caret over the image

    int m_row_drag = -1; ///< Row the panel is dragging to reorder, or -1
};

/// The annotate tool of \p box.
inline AnnotateTool &annotate_tool(const Toolbox &box) { return static_cast<AnnotateTool &>(box[MouseMode_Annotate]); }
