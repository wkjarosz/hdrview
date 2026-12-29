//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "common.h"

#include "edit/edit_ops.h"
#include "edit/preview.h"
#include "edit/stroke.h"
#include "edit/tools.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"
#include "shared/edits.h"

#include <hello_imgui/hello_imgui.h>
#include <limits>
#include <optional>

namespace
{

constexpr int k_invalid = std::numeric_limits<int>::lowest();

/// How wide every slider in the options bar is, in ems.
constexpr float k_slider_width = 7.f;

class BrushTool : public Tool
{
public:
    explicit BrushTool(Info info = {"Brush tool", ICON_MY_BRUSH, ImGuiKey_B,
                                    "Paint with the foreground or background color."}) : Tool(std::move(info))
    {
    }

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());

        int radius = m_brush.radius();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(k_slider_width));
        if (ImGui::SliderInt("##BrushSize", &radius, 1, Brush::k_max_radius, ICON_MY_BRUSH_SIZE " %d px",
                             ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
            m_brush.set_radius(radius);
        ImGui::Tooltip("Size: decrease ([) or increase (]) the brush radius.");
        ImGui::SameLine();

        float v = m_brush.hardness();
        if (percent_slider("##BrushHardness", ICON_MY_BRUSH_HARDNESS, v,
                           "Hardness: how far from its center the brush stays opaque."))
            m_brush.set_hardness(v);
        v = m_brush.flow();
        if (percent_slider("##BrushFlow", ICON_MY_BRUSH_FLOW, v, "Flow: how much one pass of the brush covers."))
            m_brush.set_flow(v);
        percent_slider("##BrushOpacity", ICON_MY_BRUSH_OPACITY, m_opacity,
                       "Opacity: the most a stroke covers, however often it crosses itself.");

        float angle = m_brush.angle();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(k_slider_width));
        if (ImGui::SliderFloat("##BrushAngle", &angle, 0.f, 180.f, ICON_MY_BRUSH_ANGLE " %.0f°",
                               ImGuiSliderFlags_AlwaysClamp))
            m_brush.set_angle(angle);
        ImGui::Tooltip("Angle: how far the brush is turned.");
        ImGui::SameLine();
        v = m_brush.roundness();
        if (percent_slider("##BrushRoundness", "", v, "Roundness: how tall the brush is for its width.",
                           [](ImDrawList *dl, ImVec2 center, float size, ImU32 color)
                           { dl->AddEllipse(center, ImVec2(0.45f * size, 0.27f * size), color, 0.f, 0, 1.5f); }))
            m_brush.set_roundness(v);
        v = m_brush.spacing();
        if (percent_slider("##BrushSpacing", "Spacing:", v,
                           "How far apart the brush stamps along a stroke, as a fraction of its size."))
            m_brush.set_spacing(v);

        ImGui::CompactCheckbox("Smoothing", &m_smoothing);
        ImGui::Tooltip("Connect the mouse positions with a smooth curve rather than line segments.");
        return true;
    }

    void update(ToolContext &ctx) override
    {
        auto &io = ImGui::GetIO();

        // we finish, not cancel, a stroke whose image is no longer current
        if (m_stroke && m_stroke->image() != ctx.edit.image)
            finish();

        m_brush.set_radius(int(bracket_step(float(m_brush.radius()))));

        const int2 pixel = ctx.mouse_pixel();

        // a preview of one brush stamp under the mouse, until a stroke begins
        if (!m_stroke && ctx.hovered && can_edit(ctx.edit.image))
            if (const auto stamp = stamp_preview(ctx, pixel))
                if (const auto edit = edit_within(ctx, ctx.edit.image->data_window))
                    ctx.preview(make_brush_preview(*edit, *stamp));

        if (!m_stroke)
        {
            if (!ctx.hovered || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !can_edit(ctx.edit.image))
                return;

            const auto settings = stroke_settings(ctx, pixel);
            if (!settings)
                return;

            // Shift+click draws a straight line from where the last stroke ended
            const bool line = io.KeyShift && is_valid(m_last) && m_last_image.lock() == ctx.edit.image;
            m_stroke = std::make_unique<PaintStroke>(ctx.edit, m_brush, *settings, m_info.name, line ? m_last : pixel);
            if (line)
                m_stroke->add_line(m_last, pixel);
        }
        else if (tool_shortcut(ImGuiKey_Escape))
        {
            m_stroke->cancel();
            m_stroke.reset();
            return;
        }
        else
            m_stroke->add_point(pixel);

        m_last       = pixel;
        m_last_image = ctx.edit.image;

        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            m_stroke->flush();
        else
            finish();
    }

    void draw(const ToolContext &ctx) const override
    {
        if (ctx.hovered || m_stroke)
            draw_brush(ctx, ctx.mouse_pixel());
    }

    /// The stroke's destructor paints its last part and records the stroke as an undo entry.
    void finish() override { m_stroke.reset(); }

    /// Remove a stroke that has only just begun, and finish a longer one, which the user meant to paint.
    void cancel() override
    {
        constexpr float k_just_begun = 0.3f; // seconds
        if (m_stroke && ImGui::GetIO().MouseDownDuration[ImGuiMouseButton_Left] < k_just_begun)
            m_stroke->cancel();
        finish();
    }

    void save(json &j) const override
    {
        j["size"]      = m_brush.radius();
        j["hardness"]  = m_brush.hardness();
        j["flow"]      = m_brush.flow();
        j["angle"]     = m_brush.angle();
        j["roundness"] = m_brush.roundness();
        j["spacing"]   = m_brush.spacing();
        j["opacity"]   = m_opacity;
        j["smoothing"] = m_smoothing;
    }

    void load(const json &j) override
    {
        m_brush.set_radius(std::clamp(j.value("size", m_brush.radius()), 1, Brush::k_max_radius));
        m_brush.set_hardness(j.value("hardness", m_brush.hardness()));
        m_brush.set_flow(j.value("flow", m_brush.flow()));
        m_brush.set_angle(j.value("angle", m_brush.angle()));
        m_brush.set_roundness(j.value("roundness", m_brush.roundness()));
        m_brush.set_spacing(j.value("spacing", m_brush.spacing()));
        m_opacity   = std::clamp(j.value("opacity", m_opacity), 0.f, 1.f);
        m_smoothing = j.value("smoothing", m_smoothing);
    }

protected:
    static bool is_valid(const int2 &p) { return p.x != k_invalid; }

    /// The settings for a stroke begun at \p pixel, or nullopt if the click begins no stroke.
    virtual std::optional<StrokeSettings> stroke_settings(const ToolContext &ctx, int2 /*pixel*/)
    {
        StrokeSettings s = base_settings();
        s.color          = ctx.colors->exposed(ImGui::GetIO().KeyAlt);
        return s;
    }

    /// The stamp to preview at \p pixel, as a stroke begun there would paint it, or nullopt.
    virtual std::optional<BrushEdit> stamp_preview(const ToolContext &ctx, int2 pixel) const
    {
        BrushEdit b = base_stamp(ctx, pixel);
        b.color     = ctx.colors->exposed(ImGui::GetIO().KeyAlt);
        return b;
    }

    /// The brush's shape at \p pixel, with the opacity of one pass, for stamp_preview().
    BrushEdit base_stamp(const ToolContext &ctx, int2 pixel) const
    {
        BrushEdit b;
        b.center     = float2(pixel);
        b.size       = float(m_brush.radius() - 1);
        b.hardness   = m_brush.hardness();
        b.roundness  = m_brush.roundness();
        b.angle      = m_brush.radians();
        b.opacity    = m_opacity * m_brush.flow();
        b.alpha_slot = premultiplying_alpha_slot(*ctx.edit.image);
        return b;
    }

    StrokeSettings base_settings() const
    {
        StrokeSettings s;
        s.opacity   = m_opacity;
        s.smoothing = m_smoothing;
        return s;
    }

    void draw_brush(const ToolContext &ctx, int2 pixel) const
    {
        // the brush's footprint, in black and white so it is visible over any image
        const float  r      = m_brush.radius() * ctx.view.scale;
        const float2 center = ctx.app_pos_at_pixel(float2(pixel) + 0.5f), radii{r, r * m_brush.roundness()};
        const float  rot    = float(M_PI) * m_brush.angle() / 180.f;
        auto         dl     = ImGui::GetBackgroundDrawList();
        dl->AddEllipse(center, radii, IM_COL32_BLACK, rot, 0, 2.f, ImDrawFlags_StrokeCenter);
        dl->AddEllipse(center, radii, IM_COL32_WHITE, rot, 0, 1.f, ImDrawFlags_StrokeCenter);
    }

    Brush                        m_brush;
    float                        m_opacity   = 1.f;
    bool                         m_smoothing = true;
    std::unique_ptr<PaintStroke> m_stroke; ///< The stroke in progress, while the mouse is down

    int2                       m_last{k_invalid}; ///< Where the last stroke ended, the start of a Shift+click line
    std::weak_ptr<const Image> m_last_image;
};

class EraserTool final : public BrushTool
{
public:
    EraserTool() :
        BrushTool({"Eraser tool", ICON_MY_ERASER, ImGuiMod_Alt | ImGuiKey_E,
                   "Makes pixels transparent, or paints the background color where there is no alpha."})
    {
    }

protected:
    std::optional<StrokeSettings> stroke_settings(const ToolContext &ctx, int2) override
    {
        StrokeSettings s = base_settings();
        if (premultiplying_alpha_slot(*ctx.edit.image) < 0)
            s.color = ctx.colors->exposed(true);
        else
            s.mode = ImGui::GetIO().KeyAlt ? PaintMode_EraseAlpha : PaintMode_Erase;
        return s;
    }

    std::optional<BrushEdit> stamp_preview(const ToolContext &ctx, int2 pixel) const override
    {
        BrushEdit b = base_stamp(ctx, pixel);
        if (b.alpha_slot < 0)
            b.color = ctx.colors->exposed(true);
        else
            b.mode = ImGui::GetIO().KeyAlt ? shader::BRUSH_ERASE_ALPHA : shader::BRUSH_ERASE;
        return b;
    }
};

class CloneStampTool final : public BrushTool
{
public:
    CloneStampTool() :
        BrushTool({"Clone stamp", ICON_MY_CLONE_STAMP, ImGuiKey_S,
                   "Paints with pixels from another part of the image. Alt+click selects the source location."})
    {
    }

    void draw(const ToolContext &ctx) const override
    {
        auto       draw_list = ImGui::GetBackgroundDrawList();
        const int2 cur_pixel = ctx.mouse_pixel();
        const bool has_src   = is_valid(m_src_pixel) && m_src_image.lock() == ctx.edit.image;

        if (has_src && !m_stroke)
        {
            draw_brush(ctx, m_src_pixel);
            ImGui::DrawCrosshairs(draw_list, ctx.app_pos_at_pixel(float2(m_src_pixel) + 0.5f));
        }
        else if (has_src)
        {
            // during a stroke, the source follows the mouse at a fixed offset
            const int2 at = cur_pixel - m_dst_pixel + m_src_pixel;
            draw_brush(ctx, at);
            ImGui::DrawCrosshairs(draw_list, ctx.app_pos_at_pixel(float2(at) + 0.5f));
        }

        // the brush at the mouse, with crosshairs while Alt is held to set the source
        BrushTool::draw(ctx);
        if (ctx.hovered && ImGui::GetIO().KeyAlt)
            ImGui::DrawCrosshairs(draw_list, ctx.app_pos_at_pixel(float2(cur_pixel) + 0.5f));
    }

protected:
    std::optional<StrokeSettings> stroke_settings(const ToolContext &ctx, int2 pixel) override
    {
        if (ImGui::GetIO().KeyAlt)
        {
            m_src_pixel = pixel;
            m_src_image = ctx.edit.image;
            return std::nullopt;
        }
        if (!is_valid(m_src_pixel) || m_src_image.lock() != ctx.edit.image)
            return std::nullopt;

        m_dst_pixel      = pixel;
        StrokeSettings s = base_settings();
        s.mode           = PaintMode_Clone;
        s.clone_offset   = m_src_pixel - m_dst_pixel;
        return s;
    }

    /// The pixels around the source once it is set, and nullopt while Alt is held to set it.
    std::optional<BrushEdit> stamp_preview(const ToolContext &ctx, int2 pixel) const override
    {
        if (ImGui::GetIO().KeyAlt || !is_valid(m_src_pixel) || m_src_image.lock() != ctx.edit.image)
            return std::nullopt;
        BrushEdit b    = base_stamp(ctx, pixel);
        b.mode         = shader::BRUSH_CLONE;
        b.clone_offset = m_src_pixel - pixel;
        return b;
    }

private:
    int2                       m_src_pixel{k_invalid}; ///< Where Alt+click put the source
    int2                       m_dst_pixel{k_invalid}; ///< Where the stroke that copies from the source began
    std::weak_ptr<const Image> m_src_image;
};

} // namespace

bool percent_slider(const char *id, const char *label, float &value, const char *tooltip, DrawIcon icon)
{
    const std::string blanks(icon ? size_t(std::ceil(ImGui::GetFontSize() / ImGui::CalcTextSize(" ").x)) : 0, ' ');
    if (icon)
        label = blanks.c_str();

    float percent = value * 100.f;
    ImGui::SetNextItemWidth(HelloImGui::EmSize(k_slider_width));
    const bool changed = ImGui::SliderFloat(id, &percent, 0.f, 100.f, fmt::format("{} %.0f%%", label).c_str(),
                                            ImGuiSliderFlags_AlwaysClamp);
    if (changed)
        value = percent / 100.f;
    if (icon)
    {
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        const float  text = ImGui::CalcTextSize(fmt::format("{} {:.0f}%", blanks, percent).c_str()).x;
        icon(ImGui::GetWindowDrawList(),
             ImVec2(0.5f * (lo.x + hi.x - text + ImGui::CalcTextSize(blanks.c_str()).x), 0.5f * (lo.y + hi.y)),
             ImGui::GetFontSize(), ImGui::GetColorU32(ImGuiCol_Text));
    }
    ImGui::Tooltip(tooltip);
    ImGui::SameLine();
    return changed;
}

float bracket_step(float size)
{
    // we request both shortcuts every frame, since a route is granted only the frame after it is requested
    const bool smaller = tool_shortcut(ImGuiKey_LeftBracket, ImGuiInputFlags_Repeat);
    const bool larger  = tool_shortcut(ImGuiKey_RightBracket, ImGuiInputFlags_Repeat);
    if (smaller)
        size += std::min(-1.f, std::ceil(size / 1.1f - size));
    if (larger)
        size += std::max(1.f, std::ceil(size * 1.1f - size));
    return size;
}

ToolPtr make_brush_tool() { return std::make_unique<BrushTool>(); }
ToolPtr make_eraser_tool() { return std::make_unique<EraserTool>(); }
ToolPtr make_clone_stamp_tool() { return std::make_unique<CloneStampTool>(); }
