//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/tools.h"
#include "fonts.h"
#include "imgui_ext.h"

#include <cfloat>
#include <cmath>

void draw_paint_color_wells(PaintColors &colors, const std::function<float4(float4)> &tonemap, float size,
                            bool swap_button)
{
    // Two thirds of the control each, overlapping by half of that, as ImGui::StrokeFillSwatches() pairs its own.
    const float  sw  = std::floor(size * 2.f / 3.f);
    const float2 pos = ImGui::GetCursorScreenPos();

    auto well = [&tonemap, sw](const char *id, const char *name, float2 at, float4 &color, float &exposure)
    {
        // as the viewport would show the color, exposure and all
        const float4 t = tonemap(float4{float3{color.x, color.y, color.z} * std::pow(2.f, exposure), 1.f});
        const ImVec4 shown(t.x, t.y, t.z, color.w);

        ImGui::ColorSwatchOptions options;
        options.picker_flags =
            ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoSidePreview;
        options.shown       = &shown;
        options.tooltip     = name;
        options.popup_extra = [&exposure]
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderFloat("##exposure", &exposure, -9.f, 9.f, "Exposure: %+5.2f");
            ImGui::Tooltip("The color is multiplied by 2^exposure, so that it can be brighter than 1.");
        };
        ImGui::SetCursorScreenPos(at);
        ImGui::ColorSwatch(id, color, sw, options);
    };

    ImGui::BeginGroup();
    // the background first, so the foreground draws over its corner and takes the click there
    ImGui::SetNextItemAllowOverlap();
    well("background", "Background color", pos + float2{size - sw}, colors.background, colors.background_exposure);
    well("foreground", "Foreground color", pos, colors.foreground, colors.foreground_exposure);

    // in the corner neither well reaches
    if (swap_button)
    {
        const float corner = size - sw;
        ImGui::SetCursorScreenPos(pos + float2{sw, 0.f});
        if (ImGui::InvisibleButton("##swap", ImVec2(corner, corner)))
            colors.swap();
        ImGui::PushFont(nullptr, 0.9f * corner);
        ImGui::AddTextAligned(ImGui::GetWindowDrawList(), pos + float2{sw + 0.5f * corner, 0.5f * corner},
                              ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled),
                              ICON_MY_SWAP, {0.5f, 0.5f});
        ImGui::PopFont();
        ImGui::Tooltip("Swap the foreground and background colors (X).");
    }

    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(size, size));
    ImGui::EndGroup();
}
