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

void draw_measurement(ImDrawList *draw_list, const Measurement &m, float2 start, float2 end,
                      const std::string &label)
{
    draw_list->AddLine(start, end, IM_COL32_BLACK, 2.f);
    draw_list->AddLine(start, end, IM_COL32_WHITE, 1.f);
    ImGui::DrawCrosshairs(draw_list, start);
    ImGui::DrawCrosshairs(draw_list, end, label);

    // the readout along the line, on a white plate over it, where it leaves both ends clear
    const std::string text = fmt::format("{:.1f} px, {:.1f}°", m.length(), m.angle());
    const float2      size{ImGui::CalcTextSize(text.c_str())};
    const float       pad = 0.3f * ImGui::GetFontSize();
    const float       len = length(end - start);
    if (len < size.x + 2.f * pad + 3.f * ImGui::GetFontSize())
        return;
    const float2 mid = 0.5f * (start + end), corner = mid - 0.5f * size;
    const int    first = draw_list->VtxBuffer.Size;
    draw_list->AddRectFilled(corner - pad, corner + size + pad, IM_COL32_WHITE, 2.f * pad);
    draw_list->AddText(corner, IM_COL32_BLACK, text.c_str());

    // drawn level, then turned about the middle onto the line, whichever way keeps the text upright
    float2 u = (end - start) / len;
    if (u.x < 0.f)
        u = -u;
    for (int i = first; i < draw_list->VtxBuffer.Size; ++i)
    {
        const float2 p{float2{draw_list->VtxBuffer[i].pos} - mid};
        draw_list->VtxBuffer[i].pos = mid + float2{p.x * u.x - p.y * u.y, p.x * u.y + p.y * u.x};
    }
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
            draw_measurement(draw_list, {m_start_pixel, m_end_pixel}, start_pos,
                             ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f));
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
        // ahead of the readout, which a narrow window cuts short
        if (ctx.show_probes)
        {
            ImGui::Checkbox("Show in viewport", ctx.show_probes);
            ImGui::Tooltip("Draw the measurements and the watched pixels over the image.");
            ImGui::SameLine();
        }
        if (ctx.measurements)
        {
            ImGui::BeginDisabled(ctx.measurements->empty());
            if (ImGui::Button("Clear"))
            {
                finish();
                ctx.measurements->clear();
                m_readout.reset();
            }
            ImGui::EndDisabled();
            ImGui::Tooltip("Remove every measurement.");
            ImGui::SameLine();
        }

        ImGui::AlignTextToFramePadding();
        const bool live = m_dragging && is_valid(m_end_pixel);
        if (!live && !m_readout)
        {
            ImGui::TextUnformatted("Drag over the image to measure, or drag an end of a measurement to move it. Shift "
                                   "keeps the line horizontal or vertical.");
            return true;
        }

        // an end being moved belongs to a measurement in the list, which has its ends the right way around
        const bool        moving = live && m_grab && m_grab->index < m_grab->list->size();
        const Measurement m      = moving ? (*m_grab->list)[m_grab->index]
                                   : live ? Measurement{m_start_pixel, m_end_pixel}
                                          : *m_readout;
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

    /// Nothing while an end is moved: the measurement it belongs to is drawn with the others.
    void draw(const ToolContext &ctx) const override
    {
        if (!m_grab)
            Ruler::draw(ctx);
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

/// A tool that lays something between the ends of a drag, shown through the image shader before it is laid.
/**
    Once dragged out it waits: its ends can be dragged and its settings changed, the preview following, until Apply
    or Enter lays it down as one edit. Cancel, Escape and whatever finishes the tool put it away. With auto-apply
    the drag's release lays it at once.
*/
class LaidTool : public Ruler
{
public:
    using Ruler::Ruler;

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

        // A drag begun on an end of what is waiting moves that end. The ruler drags its own end, so moving the
        // start turns the two around until the drag is over.
        m_began = false;
        if (begins)
        {
            m_moves_start = false;
            m_began       = true;
            const float2 mouse{ImGui::GetIO().MousePos};
            for (bool start : {false, true})
                if (was_waiting &&
                    length(ctx.app_pos_at_pixel(float2(start ? from : to) + 0.5f) - mouse) < k_grab_radius)
                {
                    m_moves_start = start;
                    m_began       = false;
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
        if (m_released && m_auto_apply)
            return apply(ctx);

        // the viewport shows it through the code that lays it down, while it is dragged and while it waits
        if (const auto edit = editable(ctx); edit && ctx.preview)
            ctx.preview(preview(*edit, ctx));
        else if (!edit && !m_dragging)
            finish();
    }

    /// What was not applied is put away.
    void finish() override
    {
        m_dragging    = false;
        m_moves_start = false;
        m_start_pixel = m_end_pixel = int2{k_invalid};
    }

    /// A handle at each end, in the color laid there.
    void draw(const ToolContext &ctx) const override
    {
        if (!is_valid(m_end_pixel))
            return;

        auto        draw_list = ImGui::GetBackgroundDrawList();
        const float r         = 0.4f * HelloImGui::EmSize();
        for (bool end : {false, true})
        {
            const float2 at = ctx.app_pos_at_pixel(float2(end ? to_pixel() : from_pixel()) + 0.5f);
            draw_list->AddCircleFilled(at, r, ctx.shown_color(end_color(ctx, end)));
            draw_list->AddCircle(at, r, IM_COL32_BLACK, 0, 2.f);
            draw_list->AddCircle(at, r, IM_COL32_WHITE, 0, 1.f);
        }
    }

    void save(json &j) const override { j["auto apply"] = m_auto_apply; }
    void load(const json &j) override { m_auto_apply = j.value("auto apply", m_auto_apply); }

protected:
    /// The preview of what would be laid in \p edit.
    virtual EditPreview preview(const EditContext &edit, const ToolContext &ctx) const = 0;
    /// Lay it down in \p edit, as one entry in the history.
    virtual void lay(const EditContext &edit, const ToolContext &ctx) = 0;
    /// Every pixel it may reach.
    virtual Box2i reach(const ToolContext &ctx) const = 0;
    /// The color laid at the start, or at the end.
    virtual float4 end_color(const ToolContext &ctx, bool end) const = 0;

    /// The ends as what is laid has them, whichever the drag under way moves.
    int2 from_pixel() const { return m_moves_start ? m_end_pixel : m_start_pixel; }
    int2 to_pixel() const { return m_moves_start ? m_start_pixel : m_end_pixel; }

    /// The Auto-apply checkbox, and the Apply and Cancel buttons it makes redundant, at the end of the options bar.
    void draw_apply_options(ToolContext &ctx)
    {
        // turned on over something waiting, it lays that down too
        const bool turned_on = ImGui::Checkbox("Auto-apply", &m_auto_apply) && m_auto_apply;
        ImGui::Tooltip("Lay it down as the mouse is released. Otherwise it waits, its ends draggable and its settings "
                       "and colors adjustable, until it is applied.");
        ImGui::SameLine();
        ImGui::BeginDisabled(m_auto_apply || !waiting());
        const bool apply_it = ImGui::Button("Apply");
        ImGui::Tooltip("Lay it down (Enter).");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        ImGui::Tooltip("Put it away without laying it down (Escape).");
        ImGui::EndDisabled();
        if (apply_it || turned_on)
            apply(ctx);
        else if (cancel)
            finish();
    }

    bool m_began = false; ///< Whether this frame's update() began a drag that is not of an end

private:
    /// How near an end, in screen pixels, a drag has to begin to move it.
    static constexpr float k_grab_radius = 8.f;

    /// Whether something has been dragged out and is waiting to be applied.
    bool waiting() const
    {
        return !m_dragging && is_valid(m_start_pixel) && is_valid(m_end_pixel) && m_start_pixel != m_end_pixel;
    }

    /// The context it would be laid in, or nothing if there is nothing to lay.
    std::optional<EditContext> editable(const ToolContext &ctx) const
    {
        if (!is_valid(m_start_pixel) || !is_valid(m_end_pixel) || m_start_pixel == m_end_pixel ||
            !can_edit(ctx.edit.image))
            return std::nullopt;
        return edit_within(ctx, reach(ctx));
    }

    void apply(const ToolContext &ctx)
    {
        if (const auto edit = editable(ctx); edit && waiting())
            lay(*edit, ctx);
        finish();
    }

    bool m_auto_apply  = false;
    bool m_moves_start = false; ///< Whether the drag under way moves the start, the ruler's ends turned around
};

class LineTool final : public LaidTool
{
public:
    LineTool() : LaidTool({"Line tool", ICON_MY_LINE, ImGuiKey_U, "Draw lines."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::SetNextItemWidth(HelloImGui::EmSize(7));
        ImGui::SliderFloat("##LineWidth", &m_width, 1.f, 50.f, "Width: %.1f px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Tooltip("Decrease ([) or increase (]) the line width. The line takes the foreground color, or the "
                       "background color when Alt is held as it is begun.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(HelloImGui::EmSize(7));
        ImGui::SliderFloat("##LineStroke", &m_stroke, 0.f, 50.f, m_stroke > 0.f ? "Stroke: %.1f px" : "No stroke",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::Tooltip("How wide a stroke runs around the line, in the other of the two colors.");
        ImGui::SameLine();
        // one button for the two caps, showing the end of a line with the cap it has now
        {
            const ImVec2 size = ImGui::IconButtonSize();
            if (ImGui::Button("##LineCaps", size))
                m_round_caps = !m_round_caps;
            ImGui::Tooltip(m_round_caps ? "The line's ends are round. Click to square them."
                                        : "The line's ends are square. Click to round them.");

            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            const float  pad = 0.25f * size.y, t = size.y - 2.f * pad, cy = 0.5f * (lo.y + hi.y), tip = hi.x - pad;
            const ImU32  color = ImGui::GetColorU32(ImGuiCol_Text);
            auto        *dl    = ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(lo.x + pad, cy - 0.5f * t),
                              ImVec2(tip - (m_round_caps ? 0.5f * t : 0.f), cy + 0.5f * t), color);
            if (m_round_caps)
                dl->AddCircleFilled(ImVec2(tip - 0.5f * t, cy), 0.5f * t, color);
            ImGui::SameLine();
        }
        draw_apply_options(ctx);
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

        LaidTool::update(ctx);
        if (m_began)
            m_background = ImGui::GetIO().KeyAlt;
    }

    void save(json &j) const override
    {
        LaidTool::save(j);
        j["width"]      = m_width;
        j["stroke"]     = m_stroke;
        j["round caps"] = m_round_caps;
    }
    void load(const json &j) override
    {
        LaidTool::load(j);
        m_width      = std::clamp(j.value("width", m_width), 1.f, 50.f);
        m_stroke     = std::clamp(j.value("stroke", m_stroke), 0.f, 50.f);
        m_round_caps = j.value("round caps", m_round_caps);
    }

protected:
    LineEdit line(const ToolContext &ctx) const
    {
        LineEdit l;
        l.start        = float2(from_pixel());
        l.end          = float2(to_pixel());
        l.width        = m_width;
        l.stroke       = m_stroke;
        l.round_caps   = m_round_caps;
        l.color        = ctx.colors->exposed(m_background);
        l.stroke_color = ctx.colors->exposed(!m_background);
        l.alpha_slot   = premultiplying_alpha_slot(*ctx.edit.image);
        return l;
    }

    EditPreview preview(const EditContext &edit, const ToolContext &ctx) const override
    {
        return make_line_preview(edit, line(ctx));
    }

    void lay(const EditContext &edit, const ToolContext &ctx) override
    {
        const LineEdit l   = line(ctx);
        const Image   &img = *ctx.edit.image;
        const int      g   = img.active_group_index(Target_Primary);
        const int      n   = img.is_valid_group(g) ? img.groups[size_t(g)].num_channels : 0;
        modify_group(edit, m_info.name,
                     [&](const float4 &c, int2 p)
                     {
                         const float2 cover = l.coverage(float2(p));
                         float4       out   = c;
                         for (int k = 0; k < n; ++k)
                             out[k] = shader::line_sample(c[k], k, cover.x, cover.y, l.stroke_color, l.color,
                                                          float(l.alpha_slot));
                         return out;
                     });
    }

    Box2i reach(const ToolContext &) const override
    {
        Box2i box;
        box.enclose(m_start_pixel);
        box.enclose(m_end_pixel);
        // A square end's corners lie half the width to the side and as far past the end as the stroke and the half
        // pixel line_coverage() adds, so on a diagonal they reach the square root of two times that from the end.
        const int margin = int(std::ceil(1.4143f * (0.5f * m_width + m_stroke + 0.5f))) + 1;
        box.min -= margin;
        box.max += margin + 1;
        return box;
    }

    float4 end_color(const ToolContext &ctx, bool) const override { return ctx.colors->exposed(m_background); }

private:
    float m_width      = 2.f;
    float m_stroke     = 0.f;   ///< How wide a stroke runs around the line, or 0 for none
    bool  m_round_caps = false; ///< Whether the line's ends are rounded, not square
    bool  m_background = false; ///< Whether Alt was down as the drag began, for the background color
};

class GradientTool final : public LaidTool
{
public:
    GradientTool() : LaidTool({"Gradient tool", ICON_MY_GRADIENT, ImGuiMod_Alt | ImGuiKey_G, "Draw gradients."}) {}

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
        draw_apply_options(ctx);
        return true;
    }

    /// The line the gradient runs along, under the handles.
    void draw(const ToolContext &ctx) const override
    {
        if (!is_valid(m_end_pixel))
            return;
        auto         draw_list = ImGui::GetBackgroundDrawList();
        const float2 a         = ctx.app_pos_at_pixel(float2(m_start_pixel) + 0.5f),
                     b         = ctx.app_pos_at_pixel(float2(m_end_pixel) + 0.5f);
        draw_list->AddLine(a, b, IM_COL32_BLACK, 2.f);
        draw_list->AddLine(a, b, IM_COL32_WHITE, 1.f);
        LaidTool::draw(ctx);
    }

    void save(json &j) const override
    {
        LaidTool::save(j);
        j["falloff"]            = m_falloff;
        j["type"]               = m_type;
        j["opacity"]            = m_opacity;
        j["clamp to endpoints"] = m_clamp;
    }

    void load(const json &j) override
    {
        LaidTool::load(j);
        m_falloff = std::clamp(j.value("falloff", 0), 0, 1);
        m_type    = std::clamp(j.value("type", 0), 0, shader::GRADIENT_ANGLE);
        m_opacity = std::clamp(j.value("opacity", 1.f), 0.f, 1.f);
        m_clamp   = j.value("clamp to endpoints", true);
    }

protected:
    GradientEdit gradient(const ToolContext &ctx) const
    {
        GradientEdit g;
        g.type       = m_type;
        g.clamped    = m_clamp;
        g.smooth     = m_falloff != 0;
        g.start      = float2(from_pixel());
        g.end        = float2(to_pixel());
        g.from       = ctx.colors->exposed(false);
        g.to         = ctx.colors->exposed(true);
        g.opacity    = m_opacity;
        g.alpha_slot = premultiplying_alpha_slot(*ctx.edit.image);
        return g;
    }

    EditPreview preview(const EditContext &edit, const ToolContext &ctx) const override
    {
        return make_gradient_preview(edit, gradient(ctx));
    }

    void lay(const EditContext &edit, const ToolContext &ctx) override
    {
        const GradientEdit g = gradient(ctx);
        modify_group(edit, m_info.name,
                     [&g](const float4 &c, int2 p)
                     {
                         const float t =
                             shader::gradient_factor(g.type, g.clamped, g.smooth, g.start, g.end, float2(p));
                         float4 out = c;
                         for (int k = 0; k < 4; ++k)
                             out[k] = shader::gradient_sample(c[k], k, t, g.from, g.to, g.opacity, float(g.alpha_slot));
                         return out;
                     });
    }

    Box2i reach(const ToolContext &ctx) const override { return ctx.edit.image->data_window; }

    float4 end_color(const ToolContext &ctx, bool end) const override { return ctx.colors->exposed(end); }

private:
    int   m_type    = shader::GRADIENT_LINEAR; ///< One of the GRADIENT_ constants in src/shared/edits.h
    int   m_falloff = 0;
    float m_opacity = 1.f;
    bool  m_clamp   = true;
};

} // namespace

ToolPtr make_ruler_tool() { return std::make_unique<RulerTool>(); }
ToolPtr make_line_tool() { return std::make_unique<LineTool>(); }
ToolPtr make_gradient_tool() { return std::make_unique<GradientTool>(); }
