//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/pen.h"
#include "edit/tools.h"
#include "fonts.h"
#include "image.h"

namespace
{

/// Selects a rectangle, or a whole row or column of pixels.
class SelectTool final : public Tool
{
public:
    SelectTool() :
        Tool({"Rectangular select", ICON_MY_SELECT, ImGuiKey_M, "Select a rectangle, or a row or column of pixels."})
    {
        m_variants = {{ICON_MY_SELECT, "Rectangle"},
                      {ICON_MY_SELECT_ROW, "Single row"},
                      {ICON_MY_SELECT_COLUMN, "Single column"}};
    }

    void update(ToolContext &ctx) override
    {
        if (ctx.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            m_pressed = true;
        if (!ctx.hovered && !m_pressed)
            return;
        if (m_variant == 0)
            select_rectangle(ctx);
        else if (m_pressed)
        {
            // the row or column under the mouse, across the whole image
            const Box2i &window           = ctx.edit.image->data_window;
            const int    axis             = m_variant == 1 ? 1 : 0;
            const int    at               = std::clamp(ctx.mouse_pixel()[axis], window.min[axis], window.max[axis] - 1);
            *ctx.selection_live           = window;
            ctx.selection_live->min[axis] = at;
            ctx.selection_live->max[axis] = at + 1;
        }

        if (m_pressed && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            *ctx.selection = *ctx.selection_live;
            m_pressed      = false;
        }
    }

    /// Forget the press in progress, so that its release does not change the selection.
    void finish() override { m_pressed = false; }

private:
    /// A drag from a handle resizes the selection, and any other drag makes a new one.
    void select_rectangle(ToolContext &ctx)
    {
        const auto &io   = ImGui::GetIO();
        Box2i      &live = *ctx.selection_live;

        // the handles are those of a rectangle annotation with the selection's corners
        Annotation box;
        box.points           = {float2{ctx.selection->min}, float2{ctx.selection->max}};
        const float2 pixel   = ctx.pixel_at_app_pos(io.MousePos);
        const bool   clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (clicked || !m_pressed)
        {
            m_handle = ctx.selection->has_volume() ? handle_at(box, io.MousePos, ctx.view, resize_handle_radius()) : -1;
            m_press  = pixel;
        }

        if (clicked && m_handle < 0)
            live = Box2i{int2{0}};
        const bool dragging = m_pressed && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
        if (dragging && m_handle < 0)
        {
            live.make_empty();
            live.enclose(int2{la::floor(ctx.pixel_at_app_pos(io.MouseClickedPos[ImGuiMouseButton_Left]))});
            live.enclose(ctx.mouse_pixel());
        }
        if (m_handle < 0)
            return;

        int handle = m_handle;
        if (dragging)
        {
            // from the selection as it was when the drag began, keeping at least one pixel
            handle         = drag_annotation_handle(box, m_handle, pixel - m_press, ctx.view, io.KeyShift);
            const Box2f to = box.bounds();
            live.min       = int2{la::round(to.min)};
            live.max       = la::max(int2{la::round(to.max)}, live.min + 1);
        }
        ImGui::SetMouseCursor(resize_cursor(box, handle, ctx.view));
    }

    bool   m_pressed = false; ///< Whether a press that began over the viewport is in progress
    int    m_handle = -1; ///< The handle being dragged, or else the one under the mouse, or -1
    float2 m_press{0.f};  ///< Where in the image the mouse was pressed
};

} // namespace

ToolPtr make_select_tool() { return std::make_unique<SelectTool>(); }
