//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file app-tools.cpp
    \author Wojciech Jarosz

    The tools the mouse can be in: the ones whose state HDRViewApp keeps, wrapped as Tools, beside those from
    edit/tools.h.
*/

#include "app.h"

#include "edit/tools.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include <hello_imgui/hello_imgui.h>

using namespace std;

ToolContext HDRViewApp::tool_context()
{
    auto &io = ImGui::GetIO();

    ToolContext ctx;
    ctx.edit             = edit_context(current_image());
    ctx.colors           = &m_toolbox.colors;
    ctx.measurements     = &m_toolbox.measurements;
    ctx.show_probes      = &m_draw_watched_pixels;
    ctx.zoom             = m_zoom;
    ctx.hovered          = !io.WantCaptureMouse && app_pos_in_viewport(io.MousePos) && !space_pans();
    ctx.pixel_at_app_pos = [this](float2 p) { return pixel_at_app_pos(p); };
    ctx.app_pos_at_pixel = [this](float2 p) { return app_pos_at_pixel(p); };
    ctx.tonemap          = [this](float4 v) { return tonemap_value(v); };
    ctx.preview          = [this](const EditPreview &p) { post_edit_preview(p); };
    ctx.icon             = [this](const char *icon)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 16.f / 14.f);
        ImGui::TextUnformatted(icon);
        ImGui::PopFont();
        ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    };
    return ctx;
}

void HDRViewApp::create_tools()
{
    // an icon beside the mouse that says which tool it is in
    auto indicator = [this](const char *icon)
    {
        return [this, icon](const ToolContext &)
        {
            auto         draw_list = ImGui::GetBackgroundDrawList();
            const float2 pos       = ImGui::GetIO().MousePos;
            ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
            ImGui::AddTextAligned(draw_list, pos + int2{18} + int2{1, 1}, IM_COL32_BLACK, icon, {0.5f, 0.5f});
            ImGui::AddTextAligned(draw_list, pos + int2{18}, IM_COL32_WHITE, icon, {0.5f, 0.5f});
            ImGui::PopFont();
        };
    };

    m_toolbox.tools.resize(MouseMode_COUNT);

    m_toolbox.tools[MouseMode_PanZoom] = make_unique<LambdaTool>(
        Tool::Info{"Pan and zoom", ICON_MY_PAN_ZOOM_TOOL, ImGuiKey_P, "Pan around or zoom into the image."}, true,
        nullptr, nullptr);

    m_toolbox.tools[MouseMode_RectangularSelection] = make_unique<LambdaTool>(
        Tool::Info{"Rectangular select", ICON_MY_SELECT, ImGuiKey_M, "Make a selection in the shape of a rectangle."},
        false,
        [this](ToolContext &ctx)
        {
            if (!ctx.hovered)
                return;
            auto &io = ImGui::GetIO();
            // set m_roi based on dragged region
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                m_roi_live = Box2i{int2{0}};
            else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                m_roi_live.make_empty();
                m_roi_live.enclose(pixel_index_at_app_pos(io.MouseClickedPos[0]));
                m_roi_live.enclose(pixel_index_at_app_pos(io.MousePos));
            }
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                m_roi = m_roi_live;
        },
        indicator(ICON_MY_SELECT));

    m_toolbox.tools[MouseMode_ColorInspector] = make_unique<LambdaTool>(
        Tool::Info{"Pixel/color inspector", ICON_MY_WATCHED_PIXEL, ImGuiKey_I,
                   "Inspect the pixel under the mouse; double-click to keep watching one."},
        false,
        // a drag moves the watched pixel it began on, or the newest when it began on none
        [this, grabbed = size_t(0)](ToolContext &ctx) mutable
        {
            if (!ctx.hovered)
                return;
            auto &io = ImGui::GetIO();
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                // add watched pixel
                m_watched_pixels.emplace_back(WatchedPixel{pixel_index_at_app_pos(io.MousePos)});
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                grabbed = m_watched_pixels.size() - 1;
                for (size_t i = 0; i < m_watched_pixels.size(); ++i)
                    if (ctx.mouse_near(m_watched_pixels[i].pixel))
                        grabbed = i;
            }
            else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && grabbed < m_watched_pixels.size())
                m_watched_pixels[grabbed].pixel = pixel_index_at_app_pos(io.MousePos);
        },
        [this](const ToolContext &)
        {
            // draw pixel watcher indicator
            ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
            ImGui::DrawCrosshairs(ImGui::GetBackgroundDrawList(), float2{ImGui::GetIO().MousePos} + int2{18}, " +");
            ImGui::PopFont();
        },
        std::function<void()>{},
        // as the ruler's: the controls ahead of the text, which a narrow window cuts short
        [this](ToolContext &ctx)
        {
            ctx.icon(ICON_MY_WATCHED_PIXEL);
            ImGui::Checkbox("Show in viewport", &m_draw_watched_pixels);
            ImGui::Tooltip("Draw the watched pixels and the measurements over the image.");
            ImGui::SameLine();
            ImGui::BeginDisabled(m_watched_pixels.empty());
            if (ImGui::Button("Clear"))
                m_watched_pixels.clear();
            ImGui::EndDisabled();
            ImGui::Tooltip("Stop watching every pixel.");
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Double-click to watch a pixel, or drag a watched pixel to move it.");
        });

    m_toolbox.tools[MouseMode_Annotate] = make_unique<LambdaTool>(
        Tool::Info{"Annotate", ICON_MY_ANNOTATE, ImGuiKey_A, "Draw shapes and text over the image."}, false,
        [this](ToolContext &ctx)
        {
            // Delete, or Backspace, which is what a laptop's keyboard has without Fn, removes the selected anchor
            // while the path can spare one, and otherwise the selected annotation. Both keys are asked for every
            // frame, which is what keeps them routed here.
            const bool del = tool_shortcut(ImGuiKey_Delete), backspace = tool_shortcut(ImGuiKey_Backspace);
            if (del || backspace)
                for (const char *name : {"Delete anchor", "Delete annotation"})
                    if (auto &del = action(name); del.enabled())
                    {
                        del.callback();
                        break;
                    }
            if (ctx.hovered)
                handle_annotate_tool();
        },
        indicator(ICON_MY_ANNOTATE),
        // The tool's own key cycles what it draws once it is the selected tool.
        [this]
        { set_annotation_shape(Annotation::Shape((int(m_annotation_shape) + 1) % int(Annotation::Shape::COUNT))); },
        // the Annotations panel's own row of controls, for the selected annotation or the next one drawn
        [this](ToolContext &ctx)
        {
            ctx.icon(ICON_MY_ANNOTATE);
            const int active = active_annotation();
            // The controls sit in a table, whose cells pad their rows above and below: here that would push the row
            // down and off the bar, which is a frame tall.
            ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, 0.f);
            draw_annotation_controls(active >= 0 ? ctx.edit.image->annotations[size_t(active)] : m_annotation_style,
                                     HelloImGui::EmSize(18.f));
            ImGui::PopStyleVar();
            ImGui::SameLine();
            ImGui::Checkbox("Show in viewport", &m_draw_annotations);
        });

    m_toolbox.tools[MouseMode_Eyedropper] = make_eyedropper_tool();
    m_toolbox.tools[MouseMode_Brush]      = make_brush_tool();
    m_toolbox.tools[MouseMode_Eraser]     = make_eraser_tool();
    m_toolbox.tools[MouseMode_CloneStamp] = make_clone_stamp_tool();
    m_toolbox.tools[MouseMode_Line]       = make_line_tool();
    m_toolbox.tools[MouseMode_Gradient]   = make_gradient_tool();
    m_toolbox.tools[MouseMode_Ruler]      = make_ruler_tool();
}
