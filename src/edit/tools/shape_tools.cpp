//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "common.h"

#include "edit/edit_ops.h"
#include "edit/rasterdraw.h"
#include "edit/stroke.h"
#include "edit/tools.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include <hello_imgui/hello_imgui.h>
#include <limits>

using std::string;

namespace
{

constexpr int k_invalid = std::numeric_limits<int>::lowest();

/// \p color as a Dear ImGui color the viewport would show it in, opaque.
ImU32 shown_color(const ToolContext &ctx, const float4 &color, float alpha = 1.f)
{
    const float4 c = ctx.tonemap(float4{color.x, color.y, color.z, 1.f});
    return ImGui::ColorConvertFloat4ToU32(ImVec4(saturate(c.x), saturate(c.y), saturate(c.z), alpha));
}

/// Measure distances and angles: a drag from one pixel to another, which the tools below also draw along.
class Ruler : public Tool
{
public:
    explicit Ruler(Info info = {"Ruler", ICON_MY_RULER, ImGuiMod_Alt | ImGuiKey_R, "Measure distances and angles."}) :
        Tool(std::move(info))
    {
    }

    float distance() const
    {
        if (!is_valid(m_start_pixel) || !is_valid(m_end_pixel))
            return std::numeric_limits<float>::quiet_NaN();
        return length(float2(m_end_pixel - m_start_pixel));
    }

    float angle() const
    {
        if (!is_valid(m_start_pixel) || !is_valid(m_end_pixel))
            return std::numeric_limits<float>::quiet_NaN();
        auto to = float2(m_end_pixel - m_start_pixel);
        return fabs(mod(-atan2(to.y, to.x) * 180.f / float(M_PI), 360.0f));
    }

    bool draw_options(ToolContext &) override
    {
        ImGui::AlignTextToFramePadding();
        if (is_valid(m_start_pixel) && is_valid(m_end_pixel))
        {
            const int2 d = m_end_pixel - m_start_pixel;
            ImGui::TextUnformatted(fmt::format("Start: ({}, {})   End: ({}, {})   Δ: ({}, {})   Distance: {:.2f} px   "
                                               "Angle: {:.2f}°",
                                               m_start_pixel.x, m_start_pixel.y, m_end_pixel.x, m_end_pixel.y, d.x, d.y,
                                               distance(), angle())
                                       .c_str());
        }
        else
            ImGui::TextUnformatted("Drag over the image to measure. Shift keeps the line horizontal or vertical.");
        return true;
    }

    void update(ToolContext &ctx) override
    {
        m_released = false;
        if (m_image.lock() != ctx.edit.image)
        {
            m_dragging    = false;
            m_start_pixel = m_end_pixel = int2{k_invalid};
            m_image                     = ctx.edit.image;
        }

        if (!m_dragging)
        {
            if (!ctx.hovered || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                return;
            m_dragging    = true;
            m_start_pixel = ctx.mouse_pixel();
            m_end_pixel.x = k_invalid;
            return;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            m_dragging    = false;
            m_end_pixel.x = k_invalid;
            return;
        }

        m_end_pixel = ctx.mouse_pixel();
        if (ImGui::GetIO().KeyShift)
        {
            auto to           = m_end_pixel - m_start_pixel;
            int  axis         = abs(to.y) < abs(to.x);
            m_end_pixel[axis] = m_start_pixel[axis];
        }

        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            m_dragging = false;
            m_released = true;
        }
    }

    void draw(const ToolContext &ctx) const override
    {
        if (!is_valid(m_start_pixel))
            return;

        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float2 start_pos = ctx.app_pos_at_pixel(float2(m_start_pixel) + 0.5f);
        if (is_valid(m_end_pixel))
        {
            const float2 end_pos = ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f);
            draw_list->AddLine(start_pos, end_pos, IM_COL32_BLACK, 2.f);
            draw_list->AddLine(start_pos, end_pos, IM_COL32_WHITE, 1.f);
            ImGui::DrawCrosshairs(draw_list, end_pos);
        }
        ImGui::DrawCrosshairs(draw_list, start_pos);
    }

protected:
    static bool is_valid(const int2 &p) { return p.x != k_invalid; }

    /// The context an edit along the ruler runs in: the visible group, within the selection and \p reach.
    static EditContext edit_within(const ToolContext &ctx, Box2i reach)
    {
        EditContext edit            = ctx.edit;
        edit.subject.scope          = EditSubject::Scope_CurrentGroup;
        edit.subject.selection_only = true;
        // an empty selection means "no selection", not "select nothing"
        if (edit.roi.has_volume())
            reach.intersect(edit.roi);
        edit.roi = reach;
        return edit;
    }

    int2 m_start_pixel{k_invalid}, m_end_pixel{k_invalid};
    bool m_dragging = false;
    bool m_released = false; ///< Whether this frame's update() ended a drag, with both ends valid

    std::weak_ptr<const Image> m_image; ///< The image the ends are on
};

class LineTool final : public Ruler
{
public:
    LineTool() : Ruler({"Line tool", ICON_MY_LINE, ImGuiKey_U, "Draw lines."}) {}

    bool draw_options(ToolContext &) override
    {
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        ImGui::SliderFloat("##LineWidth", &m_width, 1.f, 50.f, "Width: %.1f px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Tooltip("Decrease ([) or increase (]) the line width.");
        return true;
    }

    void update(ToolContext &ctx) override
    {
        if (!ImGui::GetIO().WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket))
                m_width = std::clamp(m_width + std::min(-1.f, std::ceil(m_width / 1.1f - m_width)), 1.f, 50.f);
            if (ImGui::IsKeyPressed(ImGuiKey_RightBracket))
                m_width = std::clamp(m_width + std::max(1.f, std::ceil(m_width * 1.1f - m_width)), 1.f, 50.f);
        }

        if (!m_dragging)
            m_background = ImGui::GetIO().KeyAlt;

        Ruler::update(ctx);
        if (!m_released || !can_edit(ctx.edit.image))
            return;

        const Image &img = *ctx.edit.image;

        // how much the line covers each pixel around it
        Box2i reach;
        reach.enclose(m_start_pixel);
        reach.enclose(m_end_pixel);
        const int margin = int(std::ceil(m_width)) + 2;
        reach.min -= margin;
        reach.max += margin + 1;
        Array2Df coverage{reach.size(), 0.f};
        ::draw_line(m_start_pixel.x, m_start_pixel.y, m_end_pixel.x, m_end_pixel.y, m_width,
                    [&](int x, int y, float alpha)
                    {
                        if (reach.contains(int2{x, y}))
                        {
                            float &c = coverage(int2{x, y} - reach.min);
                            c        = std::max(c, 1.f - saturate(alpha));
                        }
                    });

        const float4 color      = ctx.colors->exposed(m_background);
        const int    alpha_slot = premultiplying_alpha_slot(img);
        const int    g          = img.active_group_index(Target_Primary);
        const int    n          = img.is_valid_group(g) ? img.groups[size_t(g)].num_channels : 0;
        modify_group(edit_within(ctx, reach), m_info.name, [&](const float4 &c, int2 p)
                     { return paint_over(c, color, coverage(p - reach.min), n, alpha_slot); });
        m_end_pixel.x = k_invalid;
    }

    void draw(const ToolContext &ctx) const override
    {
        if (!m_dragging || !is_valid(m_end_pixel))
            return;

        // draw a rectangle for the line
        const float2 start_pos = ctx.app_pos_at_pixel(float2(m_start_pixel) + 0.5f);
        const float2 end_pos   = ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f);
        if (start_pos != end_pos)
        {
            const float2 u = normalize(end_pos - start_pos);
            const float2 v = float2{u.y, -u.x} * (0.5f * m_width * ctx.zoom);
            ImGui::GetBackgroundDrawList()->AddQuadFilled(start_pos - v, start_pos + v, end_pos + v, end_pos - v,
                                                          shown_color(ctx, ctx.colors->exposed(m_background)));
        }
        Ruler::draw(ctx);
    }

    void save(json &j) const override { j["width"] = m_width; }
    void load(const json &j) override { m_width = std::clamp(j.value("width", m_width), 1.f, 50.f); }

private:
    float m_width      = 2.f;
    bool  m_background = false; ///< Whether Alt was down as the drag began, for the background color
};

class GradientTool final : public Ruler
{
public:
    GradientTool() : Ruler({"Gradient tool", ICON_MY_GRADIENT, ImGuiMod_Alt | ImGuiKey_G, "Draw gradients."}) {}

    bool draw_options(ToolContext &) override
    {
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        ImGui::Combo("##GradientType", &m_type, "Linear gradient\0Radial gradient\0Angle gradient\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        ImGui::Combo("##GradientFalloff", &m_falloff, "Linear\0Smoothstep\0");
        ImGui::Tooltip("Set how the color values should interpolate between each other.");
        ImGui::SameLine();

        float percent = m_opacity * 100.f;
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        if (ImGui::SliderFloat("##GradientOpacity", &percent, 0.f, 100.f, "Opacity: %.0f%%",
                               ImGuiSliderFlags_AlwaysClamp))
            m_opacity = percent / 100.f;
        ImGui::SameLine();
        ImGui::Checkbox("Clamp to endpoints", &m_clamp);
        return true;
    }

    /// How far along the gradient from \p start to \p end the position \p pixel is.
    static float factor(int type, bool clamp, bool smooth, float2 start, float2 end, float2 pixel)
    {
        float2 start_to_end{end - start};
        float2 start_to_pixel{pixel - start};
        float  inv_d = 1.f / length(start_to_end);

        float factor;
        if (type == Gradient_Linear)
            factor = dot(start_to_pixel, start_to_end) * inv_d * inv_d;
        else if (type == Gradient_Radial)
            factor = length(start_to_pixel) * inv_d;
        else
            factor = mod(-atan2(start_to_pixel.y, start_to_pixel.x) + atan2(start_to_end.y, start_to_end.x),
                         float(2 * M_PI)) /
                     float(2 * M_PI);

        factor = clamp ? saturate(factor) : factor;
        return smooth ? smootherstep(0.f, 1.f, factor) : factor;
    }

    void update(ToolContext &ctx) override
    {
        Ruler::update(ctx);

        // draw a gradient from the previously clicked point
        if (!m_released || m_start_pixel == m_end_pixel || !can_edit(ctx.edit.image))
            return;

        const Image &img        = *ctx.edit.image;
        const float4 fg         = ctx.colors->exposed(false);
        const float4 bg         = ctx.colors->exposed(true);
        const int    alpha_slot = premultiplying_alpha_slot(img);
        const int    g          = img.active_group_index(Target_Primary);
        const int    n          = img.is_valid_group(g) ? img.groups[size_t(g)].num_channels : 0;
        const float2 start{m_start_pixel}, end{m_end_pixel};

        modify_group(edit_within(ctx, img.data_window), m_info.name,
                     [&](const float4 &c, int2 p)
                     {
                         const float t = factor(m_type, m_clamp, m_falloff != 0, start, end, float2(p));
                         return paint_over(c, lerp(fg, bg, t), m_opacity, n, alpha_slot);
                     });
        m_end_pixel.x = k_invalid;
    }

    void draw(const ToolContext &ctx) const override
    {
        if (!m_dragging || !is_valid(m_end_pixel))
            return;

        // the colors at the two ends, which is all the overlay can show of the gradient before it lands
        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float2 start_pos = ctx.app_pos_at_pixel(float2(m_start_pixel) + 0.5f);
        const float2 end_pos   = ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f);
        const float  r         = 0.4f * HelloImGui::EmSize();
        Ruler::draw(ctx);
        for (int end = 0; end < 2; ++end)
        {
            const float2 at = end ? end_pos : start_pos;
            draw_list->AddCircleFilled(at, r, shown_color(ctx, ctx.colors->exposed(end != 0)));
            draw_list->AddCircle(at, r, IM_COL32_BLACK, 0, 2.f);
            draw_list->AddCircle(at, r, IM_COL32_WHITE, 0, 1.f);
        }
    }

    void save(json &j) const override
    {
        j["falloff"]            = m_falloff;
        j["type"]               = m_type;
        j["opacity"]            = m_opacity;
        j["clamp to endpoints"] = m_clamp;
    }

    void load(const json &j) override
    {
        m_falloff = std::clamp(j.value("falloff", 0), 0, 1);
        m_type    = std::clamp(j.value("type", 0), 0, int(Gradient_COUNT) - 1);
        m_opacity = std::clamp(j.value("opacity", 1.f), 0.f, 1.f);
        m_clamp   = j.value("clamp to endpoints", true);
    }

private:
    using Gradient = int;
    enum Gradient_ : Gradient
    {
        Gradient_Linear = 0,
        Gradient_Radial,
        Gradient_Angle,
        Gradient_COUNT
    };

    Gradient m_type    = Gradient_Linear;
    int      m_falloff = 0;
    float    m_opacity = 1.f;
    bool     m_clamp   = true;
};

/// Sample colors from the image.
class Eyedropper final : public Tool
{
public:
    Eyedropper() :
        Tool({"Eyedropper", ICON_MY_EYEDROPPER, ImGuiMod_Alt | ImGuiKey_I,
              "Sample colors from the image. Alt+click sets the background color."})
    {
    }

    bool draw_options(ToolContext &) override
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Sample size:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(9));
        ImGui::Combo("##EyedropperSize", &m_size, "Point sample\0003 × 3 average\0005 × 5 average\0007 × 7 average\0");
        ImGui::Tooltip("The number of pixels sampled by the eyedropper.");
        return true;
    }

    /// The average of the visible group's pixels around \p center, as a straight color; false off the image.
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
        // a color well holds a straight color, and the samples are premultiplied where alpha means transparency
        if (alpha_slot >= 0)
        {
            const float a = color[alpha_slot];
            for (int k = 0; k < alpha_slot; ++k) color[k] = a > 0.f ? color[k] / a : 0.f;
        }
        // a single channel is a gray
        if (group.num_channels == 1)
            color.y = color.z = color.x;
        color.w = 1.f;
        return true;
    }

    void update(ToolContext &ctx) override
    {
        if (!ctx.hovered || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || !ctx.edit.image)
            return;

        float4 color;
        if (!sample(*ctx.edit.image, ctx.mouse_pixel(), color))
            return;

        // keep the well's color within [0, 1], and what is beyond that in its exposure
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

        // a swatch of the color under the mouse, beside it
        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float  r         = 1.3f * HelloImGui::EmSize();
        const float2 center    = float2{ImGui::GetIO().MousePos} + float2{r, -r} * 1.2f;
        draw_list->AddCircleFilled(center, r, shown_color(ctx, color));
        draw_list->AddCircle(center, r, IM_COL32_BLACK, 0, 3.f);
        draw_list->AddCircle(center, r, IM_COL32(192, 192, 192, 255), 0, 2.f);
    }

    void save(json &j) const override { j["size"] = m_size; }
    void load(const json &j) override { m_size = std::clamp(j.value("size", 0), 0, 3); }

private:
    int m_size = 0; ///< How many pixels to each side of the one under the mouse are averaged
};

} // namespace

ToolPtr make_ruler_tool() { return std::make_unique<Ruler>(); }
ToolPtr make_line_tool() { return std::make_unique<LineTool>(); }
ToolPtr make_gradient_tool() { return std::make_unique<GradientTool>(); }
ToolPtr make_eyedropper_tool() { return std::make_unique<Eyedropper>(); }
