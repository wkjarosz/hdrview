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
#include "imgui_ext.h"

using namespace std;

ToolContext HDRViewApp::tool_context()
{
    auto &io = ImGui::GetIO();

    ToolContext ctx;
    ctx.edit             = edit_context(current_image());
    ctx.colors           = &m_paint_colors;
    ctx.zoom             = m_zoom;
    ctx.hovered          = !io.WantCaptureMouse && app_pos_in_viewport(io.MousePos);
    ctx.pixel_at_app_pos = [this](float2 p) { return pixel_at_app_pos(p); };
    ctx.app_pos_at_pixel = [this](float2 p) { return app_pos_at_pixel(p); };
    ctx.tonemap          = [this](float4 v) { return tonemap_value(v); };
    ctx.preview          = [this](const EditPreview &p) { post_edit_preview(p); };
    return ctx;
}

void HDRViewApp::finish_tool()
{
    if (!m_tools.empty())
        m_tools[size_t(m_mouse_mode)]->finish();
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

    m_tools.resize(MouseMode_COUNT);

    m_tools[MouseMode_PanZoom] = make_unique<LambdaTool>(
        Tool::Info{"Pan and zoom", ICON_MY_PAN_ZOOM_TOOL, ImGuiKey_P, "Pan around or zoom into the image."}, true,
        nullptr, nullptr);

    m_tools[MouseMode_RectangularSelection] = make_unique<LambdaTool>(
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
                m_roi_live.enclose(int2{pixel_at_app_pos(io.MouseClickedPos[0])});
                m_roi_live.enclose(int2{pixel_at_app_pos(io.MousePos)});
            }
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                m_roi = m_roi_live;
        },
        indicator(ICON_MY_SELECT));

    m_tools[MouseMode_ColorInspector] = make_unique<LambdaTool>(
        Tool::Info{"Pixel/color inspector", ICON_MY_WATCHED_PIXEL, ImGuiKey_I,
                   "Inspect the pixel under the mouse; double-click to keep watching one."},
        false,
        [this](ToolContext &ctx)
        {
            if (!ctx.hovered)
                return;
            auto &io = ImGui::GetIO();
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                // add watched pixel
                m_watched_pixels.emplace_back(WatchedPixel{int2{pixel_at_app_pos(io.MousePos)}});
            else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                if (m_watched_pixels.size())
                    m_watched_pixels.back().pixel = int2{pixel_at_app_pos(io.MousePos)};
            }
        },
        [this](const ToolContext &)
        {
            // draw pixel watcher indicator
            ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
            ImGui::DrawCrosshairs(ImGui::GetBackgroundDrawList(), float2{ImGui::GetIO().MousePos} + int2{18}, " +");
            ImGui::PopFont();
        });

    m_tools[MouseMode_Annotate] = make_unique<LambdaTool>(
        Tool::Info{"Annotate", ICON_MY_ANNOTATE, ImGuiKey_A, "Draw shapes and text over the image."}, false,
        [this](ToolContext &ctx)
        {
            if (ctx.hovered)
                handle_annotate_tool();
        },
        indicator(ICON_MY_ANNOTATE),
        // The tool's own key cycles what it draws once it is the tool in hand.
        [this]
        { set_annotation_shape(Annotation::Shape((int(m_annotation_shape) + 1) % int(Annotation::Shape::COUNT))); });

    m_tools[MouseMode_Eyedropper] = make_eyedropper_tool();
    m_tools[MouseMode_Brush]      = make_brush_tool();
    m_tools[MouseMode_Eraser]     = make_eraser_tool();
    m_tools[MouseMode_CloneStamp] = make_clone_stamp_tool();
    m_tools[MouseMode_Line]       = make_line_tool();
    m_tools[MouseMode_Gradient]   = make_gradient_tool();
    m_tools[MouseMode_Ruler]      = make_ruler_tool();
}

void HDRViewApp::draw_paint_color_wells()
{
    // Two thirds of a frame each, overlapping by half of that, so the pair is exactly one frame tall.
    const float  h   = ImGui::GetFrameHeight();
    const float  sw  = std::floor(h * 2.f / 3.f);
    const float2 pos = ImGui::GetCursorScreenPos();

    auto well = [this, sw](const char *id, const char *name, float2 at, float4 &color, float &exposure)
    {
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(at);
        const float4 shown = tonemap_value(float4{float3{color.x, color.y, color.z} * std::pow(2.f, exposure), 1.f});
        if (ImGui::ColorButton(name, ImVec4(shown.x, shown.y, shown.z, color.w),
                               ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_NoTooltip, ImVec2(sw, sw)))
            ImGui::OpenPopup("##picker");
        ImGui::Tooltip(name);
        if (ImGui::BeginPopup("##picker"))
        {
            ImGui::TextUnformatted(name);
            ImGui::ColorPicker4("##color", &color.x,
                                ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar |
                                    ImGuiColorEditFlags_NoSidePreview);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderFloat("##exposure", &exposure, -9.f, 9.f, "Exposure: %+5.2f");
            ImGui::Tooltip("The color is multiplied by 2^exposure, so that it can be brighter than 1.");
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };

    ImGui::BeginGroup();
    // the background first, so the foreground draws over its corner and takes the click there
    ImGui::SetNextItemAllowOverlap();
    well("background", "Background color", pos + float2{h - sw}, m_paint_colors.background,
         m_paint_colors.background_exposure);
    well("foreground", "Foreground color", pos, m_paint_colors.foreground, m_paint_colors.foreground_exposure);
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(h, h));
    ImGui::EndGroup();
}
