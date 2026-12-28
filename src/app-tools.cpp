//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file app-tools.cpp
    \author Wojciech Jarosz

    This file builds the ToolContext and creates every tool: LambdaTools over state in HDRViewApp, and the tools
    from edit/tools.h and edit/tools/annotate.h.
*/

#include "app.h"

#include "edit/tools.h"
#include "edit/tools/annotate.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"
#include "platform_utils.h"

#include <hello_imgui/hello_imgui.h>

using namespace std;

ToolContext HDRViewApp::tool_context()
{
    ToolContext ctx;
    ctx.edit             = edit_context(current_image());
    ctx.colors           = &m_toolbox.colors;
    ctx.measurements     = &m_toolbox.measurements;
    ctx.show_probes      = &m_draw_watched_pixels;
    ctx.show_annotations = &m_draw_annotations;
    ctx.view             = viewport_transform();
    ctx.scroll_pans      = &m_toolbox.scroll_pans;
    ctx.hovered          = mouse_over_viewport() && !space_pans() && !m_pinching;
    ctx.pixel_at_app_pos = [this](float2 p) { return pixel_at_app_pos(p); };
    ctx.app_pos_at_pixel = [this](float2 p) { return app_pos_at_pixel(p); };
    ctx.tonemap          = [this](float4 v) { return tonemap_value(v); };
    ctx.preview          = [this](const EditPreview &p) { post_edit_preview(p); };
    ctx.zoom_by          = [this](float scale, float2 at)
    {
        scale_at_vp_pos(scale, vp_pos_at_app_pos(at));
        cancel_autofit();
    };
    ctx.zoom_step = [this](int direction, float2 at)
    {
        zoom_step(direction, vp_pos_at_app_pos(at));
        cancel_autofit();
    };
    ctx.zoom_to = [this](const Box2f &region)
    {
        fit_window(Box2f{pixel_at_app_pos(region.min), pixel_at_app_pos(region.max)}.make_valid());
        cancel_autofit();
    };
    ctx.zoom_to_100 = [this]
    {
        set_zoom_level(0.f);
        cancel_autofit();
    };
    ctx.fit_view = [this](ViewWindow window, bool fill)
    {
        fit_view(window, fill);
        cancel_autofit();
    };
    ctx.fit  = &m_fit;
    ctx.icon = [this](const char *icon)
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
    m_toolbox.tools.resize(MouseMode_COUNT);
    m_toolbox.scroll_pans = host_is_apple();

    m_toolbox.tools[MouseMode_PanZoom] = make_unique<LambdaTool>(
        Tool::Info{"Pan and zoom", ICON_MY_PAN_ZOOM_TOOL, ImGuiKey_P, "Pan around or zoom into the image."}, nullptr,
        nullptr);

    m_toolbox.tools[MouseMode_Zoom] = make_zoom_tool();

    m_toolbox.tools[MouseMode_RectangularSelection] = make_unique<LambdaTool>(
        Tool::Info{"Rectangular select", ICON_MY_SELECT, ImGuiKey_M, "Make a selection in the shape of a rectangle."},
        // A drag from a handle resizes the selection, and any other drag makes a new one. The handles are those of a
        // rectangle annotation with the selection's corners. handle is the one being dragged, or -1, and grab is
        // from the mouse to it when the drag began, in image pixels.
        [this, handle = -1, grab = float2{0.f}](ToolContext &ctx) mutable
        {
            if (!ctx.hovered)
                return;
            auto &io = ImGui::GetIO();

            Annotation box;
            box.points = {float2{m_roi.min}, float2{m_roi.max}};
            float2 handles[Annotation::MaxHandles];
            annotation_handles(box, handles, ctx.view);
            const float2 pixel    = ctx.pixel_at_app_pos(io.MousePos);
            const bool   dragging = ImGui::IsMouseDragging(ImGuiMouseButton_Left);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                handle = m_roi.has_volume() ? handle_at(box, io.MousePos, ctx.view, annotation_handle_radius()) : -1;
                if (handle >= 0)
                    grab = handles[handle] - pixel;
            }

            if (handle >= 0)
            {
                // the resize cursor for the direction from the selection's center to the handle, on screen
                const float2 out = ctx.view.to_screen(handles[handle]) - ctx.view.to_screen(box.bounds().center());
                ImGui::SetMouseCursor(handle >= 4 ? (handle % 2 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS)
                                      : out.x * out.y > 0 ? ImGuiMouseCursor_ResizeNWSE
                                                          : ImGuiMouseCursor_ResizeNESW);
            }

            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                if (handle < 0)
                    m_roi_live = Box2i{int2{0}};
            }
            else if (dragging && handle >= 0)
            {
                // from the selection as it was when the drag began, keeping at least one pixel
                move_annotation_handle(box, handle, pixel + grab, ctx.view);
                const Box2f to = box.bounds();
                m_roi_live.min = int2{la::round(to.min)};
                m_roi_live.max = la::max(int2{la::round(to.max)}, m_roi_live.min + 1);
            }
            else if (dragging)
            {
                m_roi_live.make_empty();
                m_roi_live.enclose(pixel_index_at_app_pos(io.MouseClickedPos[0]));
                m_roi_live.enclose(pixel_index_at_app_pos(io.MousePos));
            }
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                m_roi = m_roi_live;
        },
        nullptr);

    m_toolbox.tools[MouseMode_ColorInspector] = make_unique<LambdaTool>(
        Tool::Info{"Pixel/color inspector", ICON_MY_WATCHED_PIXEL, ImGuiKey_I,
                   "Inspect the pixel under the mouse; double-click to keep watching one."},
        // a drag moves the watched pixel where it began, or the newest one if it began on none
        [this, grabbed = size_t(0)](ToolContext &ctx) mutable
        {
            if (!ctx.hovered)
                return;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                m_watched_pixels.emplace_back(WatchedPixel{ctx.mouse_pixel()});
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                grabbed = m_watched_pixels.size() - 1;
                for (size_t i = 0; i < m_watched_pixels.size(); ++i)
                    if (ctx.mouse_near(m_watched_pixels[i].pixel))
                        grabbed = i;
            }
            else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && grabbed < m_watched_pixels.size())
                m_watched_pixels[grabbed].pixel = ctx.mouse_pixel();
        },
        [this](const ToolContext &)
        {
            ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
            ImGui::DrawCrosshairs(ImGui::GetBackgroundDrawList(), float2{ImGui::GetIO().MousePos} + int2{18}, " +");
            ImGui::PopFont();
        },
        // the controls come before the text, as in the ruler's options, since a narrow window clips the bar's end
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

    m_toolbox.tools[MouseMode_Annotate]   = make_unique<AnnotateTool>();
    m_toolbox.tools[MouseMode_Eyedropper] = make_eyedropper_tool();
    m_toolbox.tools[MouseMode_Brush]      = make_brush_tool();
    m_toolbox.tools[MouseMode_Eraser]     = make_eraser_tool();
    m_toolbox.tools[MouseMode_CloneStamp] = make_clone_stamp_tool();
    m_toolbox.tools[MouseMode_Line]       = make_line_tool();
    m_toolbox.tools[MouseMode_Gradient]   = make_gradient_tool();
    m_toolbox.tools[MouseMode_Ruler]      = make_ruler_tool();
}
