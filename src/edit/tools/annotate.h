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
    A drag over empty space draws the chosen shape, one over an annotation moves it, and one from a handle of the
    selected annotation resizes it; the selected path is the pen's (PathPen). What can be done to the selected
    annotation is a set of commands(), which its context menu draws too. An edit is not recorded where it is made:
    frame() adds whatever changed to the image's history once it has settled.
*/
class AnnotateTool final : public Tool
{
public:
    AnnotateTool();

    bool draw_options(ToolContext &ctx) override;
    void update(ToolContext &ctx) override;
    void draw(const ToolContext &ctx) const override;
    /// The tool's own key steps through the shapes once it is the selected tool.
    void reselect() override { set_shape(Annotation::Shape((int(m_shape) + 1) % int(Annotation::Shape::COUNT))); }
    void finish() override { cancel_drag(); }
    const std::vector<Command> &commands() const override { return m_commands; }
    bool                        draw_flyout(bool vertical) override;

    /** \name What goes on whichever tool is selected
        The panel selects, restyles and renames annotations under any tool, and the history steps under any.
    */
    ///@{
    /// Draw the Annotations panel into the window just begun.
    void draw_panel(ToolContext &ctx);
    /// Draw the selected annotation's context menu, and record an edit that has settled; called once a frame.
    void frame(ToolContext &ctx);
    /// Draw the box, caret and selection of the text annotation being typed into, over the image.
    void draw_text_editing(const ToolContext &ctx) const;
    /// Put back what a drag had under way and end a rename, before the history steps.
    void settle();
    /// Select the annotation an undo or a redo changed from \p before, and bring the pen in line with it.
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
        PathPoint ///< An anchor or a handle of a path, which the pen is moving
    };

    /// Index of the annotation being worked on, or -1 when none of \p img's is.
    int active(const ConstImagePtr &img) const;
    /// Make annotation \p index of \p img the active one, or none.
    void set_active(int index, const ImagePtr &img = nullptr);
    /// Choose the shape the tool draws; the tool's own icon follows it.
    void set_shape(Annotation::Shape shape);
    /// Undo everything a drag was doing, and put the annotation back as it was.
    void cancel_drag();
    /// Lay the annotations \p which into the image's pixels, and remove them; see edit/rasterize.h.
    void rasterize(ToolContext &ctx, const std::vector<int> &which);
    /// Create, move and resize annotations with the mouse.
    void handle_mouse(ToolContext &ctx);
    void draw_menu(ToolContext &ctx);
    /// The one row of controls that edits an annotation, or the next one's look.
    /**
        As wide as \p width, or as the room left on the line when that is 0.
    */
    void draw_controls(const ToolContext &ctx, Annotation &a, float width = 0.f);
    void draw_shape_picker(bool named, bool labeled);
    /// Face and size for a text annotation, in a popup off its row's font button.
    void draw_font_popup(const ToolContext &ctx, Annotation &a, const ImVec2 &frame_padding, float item_spacing_x);
    const Command &command(const char *name) const;

    std::vector<Command> m_commands;

    /// Which shape the tool draws, and the look every new annotation starts with.
    Annotation::Shape m_shape = Annotation::Shape::Rect;
    Annotation        m_style;

    /// The annotation being worked on, and the image whose list that index refers to.
    /**
        The two travel together because an index alone means nothing once the current image changes; active()
        hands back -1 unless they still agree. Called active because selected already means the rectangular ROI
        and the channel-group selection both.
    */
    ImagePtr m_active_on;
    int      m_active = -1;

    PathPen m_pen; ///< The tool's hold on the active path

    Drag       m_drag        = Drag::None;
    int        m_drag_handle = -1;
    Annotation m_drag_start; ///< As it was at mouse-down, so Escape can put it back
    float2     m_grab{0.f};  ///< Where in the image the drag began, for a move

    /// What a right click asked the annotation's context menu for.
    struct Menu
    {
        bool  open  = false; ///< Whether to open it this frame
        int   point = -1;    ///< The anchor of a path the click was on, as an index into its points, or -1
        int   span  = -1;    ///< The span of a path the click was on, or -1
        float t     = 0.f;   ///< And how far along it
    } m_menu;

    /// Set when the viewport asks for a text annotation to be typed into, with the caret at the end of it.
    bool m_edit_text = false;

    /// Row the panel is renaming in place, or -1, and the name being typed into it.
    int         m_renaming = -1;
    char        m_rename[128]{};
    std::string m_rename_was;    ///< What it said before, so Escape can put it back
    ImGuiID     m_rename_id = 0; ///< The field holding it, so the viewport can show its caret

    int m_row_drag = -1; ///< Row the panel is dragging to reorder, or -1
};

/// The annotate tool of \p box.
inline AnnotateTool &annotate_tool(const Toolbox &box) { return static_cast<AnnotateTool &>(box[MouseMode_Annotate]); }
