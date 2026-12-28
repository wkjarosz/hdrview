//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "common.h"

#include "edit/edit_ops.h"
#include "edit/tools.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include <hello_imgui/hello_imgui.h>
#include <limits>

namespace
{

/// A tool that samples colors from the image into the paint colors.
class Eyedropper final : public Tool
{
public:
    Eyedropper() :
        Tool({"Eyedropper", ICON_MY_EYEDROPPER, ImGuiMod_Alt | ImGuiKey_I,
              "Sample colors from the image. Alt+click sets the background color."})
    {
    }

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Sample size:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(9));
        ImGui::Combo("##EyedropperSize", &m_size,
                     "Point sample\0"
                     "3 × 3 average\0"
                     "5 × 5 average\0"
                     "7 × 7 average\0");
        ImGui::Tooltip("The number of pixels sampled by the eyedropper.");
        return true;
    }

    /// Average the visible group's pixels around \p center into \p color, unpremultiplied; false off the image.
    bool sample(const Image &img, int2 center, float4 &color) const
    {
        const int g = img.active_group_index(Target_Primary);
        if (!img.is_valid_group(g))
            return false;
        const ChannelGroup &group      = img.groups[size_t(g)];
        const int           alpha_slot = premultiplying_alpha_slot(img);

        float4 c_sum(0.f);
        int    w_sum = 0;
        for (int dx = -m_size; dx <= m_size; ++dx)
            for (int dy = -m_size; dy <= m_size; ++dy)
            {
                int2 pixel = center + int2(dx, dy);
                if (!img.data_window.contains(pixel))
                    continue;
                float4 c{0.f, 0.f, 0.f, 1.f};
                for (int k = 0; k < group.num_channels; ++k)
                    c[k] = img.channels[size_t(group.channels[k])](pixel - img.data_window.min);
                c_sum += c;
                w_sum++;
            }
        if (w_sum == 0)
            return false;

        color = c_sum / float(w_sum);
        // the color wells hold straight colors, but samples are premultiplied where alpha means transparency
        if (alpha_slot >= 0)
        {
            const float a = color[alpha_slot];
            for (int k = 0; k < alpha_slot; ++k) color[k] = a > 0.f ? color[k] / a : 0.f;
        }
        // a single channel, or Y with alpha, is a gray
        if (group_is_gray(group.type))
            color.y = color.z = color.x;
        color.w = 1.f;
        return true;
    }

    void update(ToolContext &ctx) override
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            m_colors = nullptr;
        else if (!m_colors)
        {
            m_colors = ctx.colors;
            m_before = *ctx.colors;
        }
        if (!ctx.hovered || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || !ctx.edit.image)
            return;

        float4 color;
        if (!sample(*ctx.edit.image, ctx.mouse_pixel(), color))
            return;

        // we keep the well's color within [0, 1] and move the excess into its exposure
        const float most     = std::max({color.x, color.y, color.z});
        const float exposure = most > 1.f ? std::log2(most) : 0.f;
        const float scale    = std::pow(2.f, -exposure);
        color                = float4{color.x * scale, color.y * scale, color.z * scale, 1.f};

        if (ImGui::GetIO().KeyAlt)
        {
            ctx.colors->background          = color;
            ctx.colors->background_exposure = exposure;
        }
        else
        {
            ctx.colors->foreground          = color;
            ctx.colors->foreground_exposure = exposure;
        }
    }

    void draw(const ToolContext &ctx) const override
    {
        float4 color;
        if (!ctx.hovered || !ctx.edit.image || !sample(*ctx.edit.image, ctx.mouse_pixel(), color))
            return;

        // a swatch of the sampled color beside the mouse
        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float  r         = 1.3f * HelloImGui::EmSize();
        const float2 center    = float2{ImGui::GetIO().MousePos} + float2{r, -r} * 1.2f;
        draw_list->AddCircleFilled(center, r, ctx.shown_color(color));
        draw_list->AddCircle(center, r, IM_COL32_BLACK, 0, 3.f, ImDrawFlags_StrokeCenter);
        draw_list->AddCircle(center, r, IM_COL32(192, 192, 192, 255), 0, 2.f, ImDrawFlags_StrokeCenter);
    }

    /// Restore the colors from before the press.
    void cancel() override
    {
        if (m_colors)
            *m_colors = m_before;
    }

    void save(json &j) const override { j["size"] = m_size; }
    void load(const json &j) override { m_size = std::clamp(j.value("size", 0), 0, 3); }

private:
    int          m_size   = 0;       ///< The radius, in pixels, of the square averaged around the mouse
    PaintColors *m_colors = nullptr; ///< The colors the press in progress changes, or null
    PaintColors  m_before;           ///< Those colors before the press
};

} // namespace

ToolPtr make_eyedropper_tool() { return std::make_unique<Eyedropper>(); }
