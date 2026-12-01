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
#include "shared/edits.h"

#include <hello_imgui/hello_imgui.h>
#include <limits>
#include <optional>

void draw_measurement(ImDrawList *draw_list, float2 start, float2 end, const std::string &label)
{
    draw_list->AddLine(start, end, IM_COL32_BLACK, 2.f);
    draw_list->AddLine(start, end, IM_COL32_WHITE, 1.f);
    ImGui::DrawCrosshairs(draw_list, start);
    ImGui::DrawCrosshairs(draw_list, end, label);
}

namespace
{

constexpr int k_invalid = std::numeric_limits<int>::lowest();

/// A drag from one pixel to another, which the tools below measure or draw along.
class Ruler : public Tool
{
public:
    explicit Ruler(Info info) : Tool(std::move(info)) {}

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
            finish();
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

    /// A drag under way is dropped, so that it cannot end as an edit once something else has had the image.
    void finish() override
    {
        if (m_dragging)
        {
            m_dragging    = false;
            m_end_pixel.x = k_invalid;
        }
    }

    void draw(const ToolContext &ctx) const override
    {
        if (!is_valid(m_start_pixel))
            return;

        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float2 start_pos = ctx.app_pos_at_pixel(float2(m_start_pixel) + 0.5f);
        if (is_valid(m_end_pixel))
            draw_measurement(draw_list, start_pos, ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f));
        else
            ImGui::DrawCrosshairs(draw_list, start_pos);
    }

protected:
    static bool is_valid(const int2 &p) { return p.x != k_invalid; }

    /// The context an edit along the ruler runs in: the visible group, within the selection and \p reach.
    /**
        Nothing when the two share no pixel: a rectangle without volume would mean "no selection" to the edit, which
        would then run over the whole image.
    */
    static std::optional<EditContext> edit_within(const ToolContext &ctx, Box2i reach)
    {
        EditContext edit            = ctx.edit;
        edit.subject.scope          = EditSubject::Scope_CurrentGroup;
        edit.subject.selection_only = true;
        // an empty selection means "no selection", not "select nothing"
        if (edit.roi.has_volume())
            reach.intersect(edit.roi);
        if (!reach.has_volume())
            return std::nullopt;
        edit.roi = reach;
        return edit;
    }

    int2 m_start_pixel{k_invalid}, m_end_pixel{k_invalid};
    bool m_dragging = false;
    bool m_released = false; ///< Whether this frame's update() ended a drag, with both ends valid

    std::weak_ptr<const Image> m_image; ///< The image the ends are on
};

/// Measure distances and angles: each drag adds a measurement to the list, and one begun on an end moves that end.
class RulerTool final : public Ruler
{
public:
    RulerTool() : Ruler({"Ruler", ICON_MY_RULER, ImGuiMod_Alt | ImGuiKey_R, "Measure distances and angles."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::AlignTextToFramePadding();
        const bool live = m_dragging && is_valid(m_end_pixel);
        if (!live && !m_readout)
        {
            ImGui::TextUnformatted("Drag over the image to measure, or drag an end of a measurement to move it. Shift "
                                   "keeps the line horizontal or vertical.");
            return true;
        }

        const Measurement m = live ? Measurement{m_start_pixel, m_end_pixel} : *m_readout;
        const int2        d = m.end - m.start;
        ImGui::TextUnformatted(fmt::format("Start: ({}, {})   End: ({}, {})   Δ: ({}, {})   Distance: {:.2f} px   "
                                           "Angle: {:.2f}°",
                                           m.start.x, m.start.y, m.end.x, m.end.y, d.x, d.y, m.length(), m.angle())
                                   .c_str());
        return true;
    }

    void update(ToolContext &ctx) override
    {
        const bool begins = !m_dragging && ctx.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        Ruler::update(ctx);
        if (!ctx.measurements)
            return;
        auto &list = *ctx.measurements;

        if (begins)
        {
            // a drag begun on an end of a measurement moves that end, the other staying where it is
            m_grab.reset();
            const float2 mouse{ImGui::GetIO().MousePos};
            for (size_t i = 0; i < list.size() && !m_grab; ++i)
                for (bool start : {false, true})
                    if (length(ctx.app_pos_at_pixel(float2(start ? list[i].start : list[i].end) + 0.5f) - mouse) <
                        k_grab_radius)
                    {
                        m_grab        = Grab{&list, i, start, list[i]};
                        m_start_pixel = start ? list[i].end : list[i].start;
                        break;
                    }
            return;
        }

        if (!is_valid(m_end_pixel) || (!m_dragging && !m_released))
            return;

        const bool grabbed = m_grab && m_grab->index < list.size();
        if (grabbed)
            list[m_grab->index] = m_grab->start ? Measurement{m_end_pixel, m_start_pixel}
                                                : Measurement{m_start_pixel, m_end_pixel};
        if (!m_released)
            return;

        // the measurement is the list's from here, and the ruler is put away for the next
        if (grabbed)
            m_readout = list[m_grab->index];
        else if (m_start_pixel != m_end_pixel)
            list.push_back(*(m_readout = Measurement{m_start_pixel, m_end_pixel}));
        m_grab.reset();
        m_start_pixel = m_end_pixel = int2{k_invalid};
    }

    /// An end being moved goes back to where it was.
    void finish() override
    {
        if (m_dragging && m_grab && m_grab->index < m_grab->list->size())
            (*m_grab->list)[m_grab->index] = m_grab->original;
        m_grab.reset();
        Ruler::finish();
    }

private:
    /// How near an end, in screen pixels, a drag has to begin to move it.
    static constexpr float k_grab_radius = 8.f;

    /// The end of a measurement that the drag under way moves.
    struct Grab
    {
        std::vector<Measurement> *list;
        size_t                    index;
        bool                      start; ///< Whether it is the measurement's start, not its end
        Measurement               original;
    };
    std::optional<Grab>        m_grab;
    std::optional<Measurement> m_readout; ///< The last measurement taken, which the options bar shows
};

class LineTool final : public Ruler
{
public:
    LineTool() : Ruler({"Line tool", ICON_MY_LINE, ImGuiKey_U, "Draw lines."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::SetNextItemWidth(HelloImGui::EmSize(7));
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

        // the line is drawn, or not, and the ruler is put away either way
        const int2 start = m_start_pixel, end = m_end_pixel;
        m_end_pixel.x = k_invalid;

        const Image &img = *ctx.edit.image;

        // every pixel the line may reach
        Box2i reach;
        reach.enclose(start);
        reach.enclose(end);
        const int margin = int(std::ceil(0.5f * m_width)) + 2;
        reach.min -= margin;
        reach.max += margin + 1;
        const auto edit = edit_within(ctx, reach);
        if (!edit)
            return;

        const float2 a{start}, b{end};
        const float  width      = m_width;
        const float4 color      = ctx.colors->exposed(m_background);
        const int    alpha_slot = premultiplying_alpha_slot(img);
        const int    g          = img.active_group_index(Target_Primary);
        const int    n          = img.is_valid_group(g) ? img.groups[size_t(g)].num_channels : 0;
        modify_group(*edit, m_info.name, [&](const float4 &c, int2 p)
                     { return paint_over(c, color, line_coverage(a, b, width, float2(p)), n, alpha_slot); });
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
            // half a pixel past each end, as line_coverage() lays it down
            const float2 u = normalize(end_pos - start_pos);
            const float2 v = float2{u.y, -u.x} * (0.5f * m_width * ctx.zoom), h = u * (0.5f * ctx.zoom);
            ImGui::GetBackgroundDrawList()->AddQuadFilled(start_pos - h - v, start_pos - h + v, end_pos + h + v,
                                                          end_pos + h - v,
                                                          ctx.shown_color(ctx.colors->exposed(m_background)));
        }
        Ruler::draw(ctx);
    }

    void save(json &j) const override { j["width"] = m_width; }
    void load(const json &j) override { m_width = std::clamp(j.value("width", m_width), 1.f, 50.f); }

private:
    float m_width      = 2.f;
    bool  m_background = false; ///< Whether Alt was down as the drag began, for the background color
};

/// Lay a gradient between the ends of a drag, which then waits, its ends and settings adjustable, to be applied.
class GradientTool final : public Ruler
{
public:
    GradientTool() : Ruler({"Gradient tool", ICON_MY_GRADIENT, ImGuiMod_Alt | ImGuiKey_G, "Draw gradients."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        ImGui::Combo("##GradientType", &m_type, "Linear gradient\0Radial gradient\0Angle gradient\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(8));
        ImGui::Combo("##GradientFalloff", &m_falloff, "Linear\0Smoothstep\0");
        ImGui::Tooltip("Set how the color values should interpolate between each other.");
        ImGui::SameLine();

        float percent = m_opacity * 100.f;
        ImGui::SetNextItemWidth(HelloImGui::EmSize(7));
        if (ImGui::SliderFloat("##GradientOpacity", &percent, 0.f, 100.f, "Opacity: %.0f%%",
                               ImGuiSliderFlags_AlwaysClamp))
            m_opacity = percent / 100.f;
        ImGui::SameLine();
        ImGui::Checkbox("Clamp to endpoints", &m_clamp);

        ImGui::SameLine();
        ImGui::BeginDisabled(!waiting());
        const bool apply_it = ImGui::Button("Apply");
        ImGui::Tooltip("Lay the gradient down (Enter). Until then its ends can be dragged, and its settings and the "
                       "two colors changed.");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        ImGui::Tooltip("Put the gradient away without laying it down (Escape).");
        ImGui::EndDisabled();
        if (apply_it)
            apply(ctx);
        else if (cancel)
            finish();
        return true;
    }

    void update(ToolContext &ctx) override
    {
        const bool was_waiting = waiting();
        const int2 from = m_start_pixel, to = m_end_pixel;
        const bool begins = !m_dragging && ctx.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (was_waiting && !ImGui::GetIO().WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
                return finish();
            if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
                return apply(ctx);
        }

        Ruler::update(ctx);

        // A drag begun on an end of the gradient waiting moves that end. The ruler drags its own end, so moving the
        // gradient's start turns the two around until the drag is over.
        if (begins)
        {
            m_moves_start = false;
            const float2 mouse{ImGui::GetIO().MousePos};
            for (bool start : {false, true})
                if (was_waiting &&
                    length(ctx.app_pos_at_pixel(float2(start ? from : to) + 0.5f) - mouse) < k_grab_radius)
                {
                    m_moves_start = start;
                    m_start_pixel = start ? to : from;
                    m_end_pixel   = start ? from : to;
                    break;
                }
        }
        if (m_released && m_moves_start)
        {
            std::swap(m_start_pixel, m_end_pixel);
            m_moves_start = false;
        }

        // the viewport shows the gradient through the code that lays it down, while it is dragged and while it waits
        if (const auto edit = editable(ctx); edit && ctx.preview)
            ctx.preview(make_gradient_preview(*edit, gradient(ctx)));
        else if (!edit && !m_dragging)
            finish();
    }

    /// A gradient that was not applied is put away.
    void finish() override
    {
        m_dragging    = false;
        m_moves_start = false;
        m_start_pixel = m_end_pixel = int2{k_invalid};
    }

    void draw(const ToolContext &ctx) const override
    {
        if (!is_valid(m_end_pixel))
            return;

        // the line the gradient runs along, with the colors it runs between at its ends
        auto        draw_list = ImGui::GetBackgroundDrawList();
        const float r         = 0.4f * HelloImGui::EmSize();
        Ruler::draw(ctx);
        for (int end = 0; end < 2; ++end)
        {
            const int2   pixel = (end != 0) == m_moves_start ? m_start_pixel : m_end_pixel;
            const float2 at    = ctx.app_pos_at_pixel(float2(pixel) + 0.5f);
            draw_list->AddCircleFilled(at, r, ctx.shown_color(ctx.colors->exposed(end != 0)));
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
        m_type    = std::clamp(j.value("type", 0), 0, shader::GRADIENT_ANGLE);
        m_opacity = std::clamp(j.value("opacity", 1.f), 0.f, 1.f);
        m_clamp   = j.value("clamp to endpoints", true);
    }

private:
    /// How near an end, in screen pixels, a drag has to begin to move it.
    static constexpr float k_grab_radius = 8.f;

    /// Whether a gradient has been dragged out and is waiting to be applied.
    bool waiting() const
    {
        return !m_dragging && is_valid(m_start_pixel) && is_valid(m_end_pixel) && m_start_pixel != m_end_pixel;
    }

    /// The context the gradient between the ruler's ends would be laid in, or nothing if there is none to lay.
    std::optional<EditContext> editable(const ToolContext &ctx) const
    {
        if (!is_valid(m_start_pixel) || !is_valid(m_end_pixel) || m_start_pixel == m_end_pixel ||
            !can_edit(ctx.edit.image))
            return std::nullopt;
        return edit_within(ctx, ctx.edit.image->data_window);
    }

    /// The gradient between the ruler's ends, with the current settings and colors.
    GradientEdit gradient(const ToolContext &ctx) const
    {
        GradientEdit g;
        g.type       = m_type;
        g.clamped    = m_clamp;
        g.smooth     = m_falloff != 0;
        g.start      = float2(m_moves_start ? m_end_pixel : m_start_pixel);
        g.end        = float2(m_moves_start ? m_start_pixel : m_end_pixel);
        g.from       = ctx.colors->exposed(false);
        g.to         = ctx.colors->exposed(true);
        g.opacity    = m_opacity;
        g.alpha_slot = premultiplying_alpha_slot(*ctx.edit.image);
        return g;
    }

    /// Lay the waiting gradient down, as one edit, and put the ruler away.
    void apply(const ToolContext &ctx)
    {
        if (const auto edit = editable(ctx); edit && waiting())
        {
            const GradientEdit g = gradient(ctx);
            modify_group(*edit, m_info.name,
                         [&g](const float4 &c, int2 p)
                         {
                             const float t =
                                 shader::gradient_factor(g.type, g.clamped, g.smooth, g.start, g.end, float2(p));
                             float4 out = c;
                             for (int k = 0; k < 4; ++k)
                                 out[k] =
                                     shader::gradient_sample(c[k], k, t, g.from, g.to, g.opacity, float(g.alpha_slot));
                             return out;
                         });
        }
        finish();
    }

    bool  m_moves_start = false; ///< Whether the drag under way moves the gradient's start, the ruler's ends turned
    int   m_type    = shader::GRADIENT_LINEAR; ///< One of the GRADIENT_ constants in src/shared/edits.h
    int   m_falloff = 0;
    float m_opacity = 1.f;
    bool  m_clamp   = true;
};

} // namespace

ToolPtr make_ruler_tool() { return std::make_unique<RulerTool>(); }
ToolPtr make_line_tool() { return std::make_unique<LineTool>(); }
ToolPtr make_gradient_tool() { return std::make_unique<GradientTool>(); }
