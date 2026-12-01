//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/tools.h"
#include "imgui_ext.h"

#include <cfloat>
#include <cmath>

void draw_paint_color_wells(PaintColors &colors, const std::function<float4(float4)> &tonemap)
{
    // Two thirds of a frame each, overlapping by half of that, so the pair is exactly one frame tall.
    const float  h   = ImGui::GetFrameHeight();
    const float  sw  = std::floor(h * 2.f / 3.f);
    const float2 pos = ImGui::GetCursorScreenPos();

    auto well = [&tonemap, sw](const char *id, const char *name, float2 at, float4 &color, float &exposure)
    {
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(at);
        const float4 shown = tonemap(float4{float3{color.x, color.y, color.z} * std::pow(2.f, exposure), 1.f});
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
    well("background", "Background color", pos + float2{h - sw}, colors.background, colors.background_exposure);
    well("foreground", "Foreground color", pos, colors.foreground, colors.foreground_exposure);
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(h, h));
    ImGui::EndGroup();
}
