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
    // Each well is two thirds of the control wide, and they overlap by half a well, as in ImGui::StrokeFillSwatches().
    const float  sw  = std::floor(size * 2.f / 3.f);
    const float2 pos = ImGui::GetCursorScreenPos();

    auto well = [&tonemap, sw](const char *id, const char *name, float2 at, float4 &color, float &exposure)
    {
        // the color as the viewport would show it, with its exposure applied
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
    // the background first, so that the foreground is drawn over its corner and gets the clicks there
    ImGui::SetNextItemAllowOverlap();
    well("background", "Background color", pos + float2{size - sw}, colors.background, colors.background_exposure);
    well("foreground", "Foreground color", pos, colors.foreground, colors.foreground_exposure);

    // the swap button, in the corner the wells leave free
    if (swap_button)
    {
        const float corner = size - sw;
        ImGui::SetCursorScreenPos(pos + float2{sw, 0.f});
        if (ImGui::InvisibleButton("##swap", ImVec2(corner, corner)))
            colors.swap();

        // a quarter-circle arc from above the background well to beside the foreground one, an arrowhead at each end
        ImDrawList  *dl    = ImGui::GetWindowDrawList();
        const ImU32  col   = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        const float  head  = 0.13f * corner;
        const float  r     = 0.3f * corner;
        const float2 c     = pos + float2{sw + 0.4f * corner, 0.6f * corner};
        const float2 up    = c + float2{0.f, -r}, right = c + float2{r, 0.f};
        dl->PathArcTo(c, r, -1.5707963f, 0.f);
        dl->PathStroke(col, std::max(1.f, 0.08f * corner));
        dl->AddTriangleFilled(up + float2{-head, 0.f}, up + float2{0.f, -head}, up + float2{0.f, head}, col);
        // both triangles have the same winding, since the antialiased fill's size depends on it
        dl->AddTriangleFilled(right + float2{0.f, head}, right + float2{-head, 0.f}, right + float2{head, 0.f}, col);
        ImGui::Tooltip("Swap the foreground and background colors (X).");
    }

    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(size, size));
    ImGui::EndGroup();
}
