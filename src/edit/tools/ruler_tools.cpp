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
#include "shared/edits.h"

#include <hello_imgui/hello_imgui.h>
#include <limits>
#include <optional>

std::optional<EditContext> edit_within(const ToolContext &ctx, Box2i reach)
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

void draw_measurement(ImDrawList *draw_list, const Measurement &m, float2 start, float2 end,
                      const std::string &label)
{
    draw_list->AddLine(start, end, IM_COL32_BLACK, 2.f);
    draw_list->AddLine(start, end, IM_COL32_WHITE, 1.f);
    ImGui::DrawCrosshairs(draw_list, start);
    ImGui::DrawCrosshairs(draw_list, end, label);

    // the readout on a white rounded rectangle at the line's middle, if the line leaves room for both ends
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

    // we draw the readout level, then rotate its vertices about the middle onto the line, keeping the text upright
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

/// The base of the tools below: a drag from one pixel to another, which they measure or draw along.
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

        if (tool_shortcut(ImGuiKey_Escape))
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

    /// Cancel a drag in progress, so that it cannot become an edit after something else has changed the image.
    void finish() override
    {
        if (m_dragging)
        {
            m_dragging    = false;
            m_start_pixel = m_end_pixel = int2{k_invalid};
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

    int2 m_start_pixel{k_invalid}, m_end_pixel{k_invalid};
    bool m_dragging = false;
    bool m_released = false; ///< Whether this frame's update() ended a drag, with both ends valid

    std::weak_ptr<const Image> m_image; ///< The image the ends are on
};

/// Measures distances and angles: each drag adds a measurement, and a drag begun on an end moves that end.
class RulerTool final : public Ruler
{
public:
    RulerTool() : Ruler({"Ruler", ICON_MY_RULER, ImGuiMod_Alt | ImGuiKey_R, "Measure distances and angles."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        // the controls go before the readout, since a narrow window clips the end of the bar
        ImGui::CompactCheckbox("Show in viewport", ctx.show_probes);
        ImGui::Tooltip("Draw the measurements and the watched pixels over the image.");
        ImGui::SameLine();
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

        ImGui::AlignTextToFramePadding();
        const bool live = m_dragging && is_valid(m_end_pixel);
        if (!live && !m_readout)
        {
            ImGui::TextUnformatted("Drag over the image to measure, or drag an end of a measurement to move it. Shift "
                                   "keeps the line horizontal or vertical.");
            return true;
        }

        // while an end is moved, we show the measurement from the list, whose ends are in the right order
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
        auto &list = *ctx.measurements;

        if (begins)
        {
            // a drag begun on an end of a measurement moves that end, so the ruler starts at the other end
            m_grab.reset();
            for (size_t i = 0; i < list.size() && !m_grab; ++i)
                for (bool start : {false, true})
                    if (ctx.mouse_near(start ? list[i].start : list[i].end))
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

        // the measurement is now in the list, and we reset the ruler for the next one
        if (grabbed)
            m_readout = list[m_grab->index];
        else if (m_start_pixel != m_end_pixel)
            list.push_back(*(m_readout = Measurement{m_start_pixel, m_end_pixel}));
        m_grab.reset();
        m_start_pixel = m_end_pixel = int2{k_invalid};
    }

    /// Draw nothing while an end is moved, since its measurement is drawn with the others in the list.
    void draw(const ToolContext &ctx) const override
    {
        if (!m_grab)
            Ruler::draw(ctx);
    }

    /// Return an end being moved to its original position.
    void finish() override
    {
        if (m_dragging && m_grab && m_grab->index < m_grab->list->size())
            (*m_grab->list)[m_grab->index] = m_grab->original;
        m_grab.reset();
        Ruler::finish();
    }

private:
    /// The measurement end that the drag in progress moves.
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

/// A tool that paints a shape between the ends of a drag, previewed by the image shader before it is applied.
/**
    After the drag, the shape stays pending: the user can drag its ends and change its settings, and the preview
    updates. Apply or Enter applies it as one edit. Cancel, Escape and finish() discard it. With Auto-apply on,
    releasing the mouse applies it at once.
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
        if (was_waiting)
        {
            // we request all three every frame, even if an earlier one was pressed, to keep their routes
            const bool cancel = tool_shortcut(ImGuiKey_Escape);
            const bool enter  = tool_shortcut(ImGuiKey_Enter), keypad = tool_shortcut(ImGuiKey_KeypadEnter);
            if (cancel)
                return finish();
            if (enter || keypad)
                return apply(ctx);
        }

        Ruler::update(ctx);

        // A drag begun on an end of the pending shape moves that end. Ruler::update() moves only m_end_pixel, so to
        // move the start we swap the two ends until the drag is over.
        m_began = false;
        if (begins)
        {
            m_moves_start = false;
            m_began       = true;
            m_before      = was_waiting ? Measurement{from, to} : Measurement{int2{k_invalid}, int2{k_invalid}};
            for (bool start : {false, true})
                if (was_waiting && ctx.mouse_near(start ? from : to))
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

        // we preview the shape with the code that applies it, during the drag and while it is pending
        if (const auto edit = editable(ctx); edit)
            ctx.preview(preview(*edit, ctx));
        else if (!edit && !m_dragging)
            finish();
    }

    /// Discard a shape that was not applied.
    void finish() override
    {
        m_dragging    = false;
        m_moves_start = false;
        m_start_pixel = m_end_pixel = int2{k_invalid};
    }

    /// Return to the shape that was pending before the drag, if there was one.
    void cancel() override
    {
        if (!m_dragging)
            return;
        finish();
        m_start_pixel = m_before.start;
        m_end_pixel   = m_before.end;
    }

    /// Draw a handle at each end, in the color painted there.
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
            draw_list->AddCircle(at, r, IM_COL32_BLACK, 0, 2.f, ImDrawFlags_StrokeCenter);
            draw_list->AddCircle(at, r, IM_COL32_WHITE, 0, 1.f, ImDrawFlags_StrokeCenter);
        }
    }

    void save(json &j) const override { j["auto apply"] = m_auto_apply; }
    void load(const json &j) override { m_auto_apply = j.value("auto apply", m_auto_apply); }

protected:
    /// The preview of what lay() would paint in \p edit.
    virtual EditPreview preview(const EditContext &edit, const ToolContext &ctx) const = 0;
    /// Paint the shape in \p edit, as one undo entry.
    virtual void lay(const EditContext &edit, const ToolContext &ctx) = 0;
    /// The bounds of every pixel the shape may change.
    virtual Box2i reach(const ToolContext &ctx) const = 0;
    /// The color painted at the start, or at the end.
    virtual float4 end_color(const ToolContext &ctx, bool end) const = 0;

    /// The shape's start and end, undoing the swap while a drag moves the start.
    int2 from_pixel() const { return m_moves_start ? m_end_pixel : m_start_pixel; }
    int2 to_pixel() const { return m_moves_start ? m_start_pixel : m_end_pixel; }

    /// Draw the Auto-apply checkbox, and the Apply and Cancel buttons it disables, at the end of the options bar.
    void draw_apply_options(ToolContext &ctx)
    {
        // turning Auto-apply on also applies a pending shape
        const bool turned_on = ImGui::CompactCheckbox("Auto-apply", &m_auto_apply) && m_auto_apply;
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

    bool m_began = false; ///< Whether this frame's update() began a new drag, not a drag of an end

private:
    /// Whether a shape has been dragged out and is pending.
    bool waiting() const
    {
        return !m_dragging && is_valid(m_start_pixel) && is_valid(m_end_pixel) && m_start_pixel != m_end_pixel;
    }

    /// The context to paint the shape in, or nullopt if there is nothing to paint.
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
    bool m_moves_start = false; ///< Whether the drag in progress moves the start, with the ruler's ends swapped
    Measurement m_before;              ///< The ends of the shape that was pending when the drag began, or invalid ends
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
        percent_slider("##LineCaps", "Round caps:", m_roundness,
                       "How round the line's ends are, from square, stopping where the line does, to a half circle "
                       "past it.");
        draw_apply_options(ctx);
        return true;
    }

    void update(ToolContext &ctx) override
    {
        m_width = std::clamp(bracket_step(m_width), 1.f, 50.f);

        LaidTool::update(ctx);
        if (m_began)
            m_background = ImGui::GetIO().KeyAlt;
    }

    void save(json &j) const override
    {
        LaidTool::save(j);
        j["width"]         = m_width;
        j["stroke"]        = m_stroke;
        j["cap roundness"] = m_roundness;
    }
    void load(const json &j) override
    {
        LaidTool::load(j);
        m_width     = std::clamp(j.value("width", m_width), 1.f, 50.f);
        m_stroke    = std::clamp(j.value("stroke", m_stroke), 0.f, 50.f);
        m_roundness = std::clamp(j.value("cap roundness", m_roundness), 0.f, 1.f);
    }

protected:
    LineEdit line(const ToolContext &ctx) const
    {
        LineEdit l;
        l.start        = float2(from_pixel());
        l.end          = float2(to_pixel());
        l.width        = m_width;
        l.stroke       = m_stroke;
        l.roundness    = m_roundness;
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
        const LineEdit l = line(ctx);
        // we compute every slot, as the gradient does; modify_group() stores only the group's channels
        modify_group(edit, m_info.name,
                     [&l](const float4 &c, int2 p)
                     {
                         const float2 cover =
                             shader::line_coverages(l.start, l.end, l.width, l.stroke, l.roundness, float2(p));
                         float4 out = c;
                         for (int k = 0; k < 4; ++k)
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
        // Along and across the line, each corner of a square end lies within d = width/2 + stroke + 0.5 of the
        // endpoint, where 0.5 is the half pixel line_coverage() adds. In x and y, the corner lies within sqrt(2) d.
        const int margin = int(std::ceil(1.4143f * (0.5f * m_width + m_stroke + 0.5f))) + 1;
        box.min -= margin;
        box.max += margin + 1;
        return box;
    }

    float4 end_color(const ToolContext &ctx, bool) const override { return ctx.colors->exposed(m_background); }

private:
    float m_width      = 2.f;
    float m_stroke     = 0.f;   ///< The width of the stroke around the line, or 0 for none
    float m_roundness  = 0.f;   ///< From 0 for square ends to 1 for round ones
    bool  m_background = false; ///< Whether Alt was down as the drag began, for the background color
};

/// A square whose opacity falls along a gradient of type \p type.
static ImGui::Choice::DrawIcon type_icon(int type)
{
    return [type](ImDrawList *draw_list, float2 lo, float2 hi, ImU32 color)
    {
        // The square spans [-1, 1]. We scale its coordinates up, because gradient_factor() blends over one pixel
        // where an angle gradient jumps.
        constexpr float scale = 1e3f;
        const float2    start = type == shader::GRADIENT_LINEAR ? float2{-scale, 0.f} : float2{0.f};
        const auto      shade = [&](float2 p)
        {
            const float t = shader::gradient_factor(type, shader::GRADIENT_CLAMP, start, float2{scale, 0.f}, scale * p);
            return ImGui::GetColorU32(color, 1.f - 0.9f * t);
        };

        // even, so that the jump in an angle gradient lies between two rows of cells
        constexpr int n = 12;
        draw_list->PrimReserve(6 * n * n, 4 * n * n);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                const auto first = (ImDrawIdx)draw_list->_VtxCurrentIdx;
                for (int k : {0, 1, 2, 0, 2, 3}) draw_list->PrimWriteIdx((ImDrawIdx)(first + k));
                for (float2 corner : {float2{0.f, 0.f}, float2{1.f, 0.f}, float2{1.f, 1.f}, float2{0.f, 1.f}})
                {
                    const float2 cell{float(x), float(y)};
                    // we take the color just inside the cell, on its own side of the jump
                    const float2 inside = cell + 0.5f + 0.98f * (corner - 0.5f);
                    draw_list->PrimWriteVtx(lo + (hi - lo) * (cell + corner) / float(n),
                                            ImGui::GetFontTexUvWhitePixel(), shade(2.f * inside / float(n) - 1.f));
                }
            }
        draw_list->AddRect(lo, hi, color);
    };
}

/// A plot of a gradient with the setting \p ends, from before its start to past its end.
static ImGui::Choice::DrawIcon ends_icon(int ends)
{
    // the blend takes up the middle half of the plot in both directions
    return ImGui::PlotIcon(
        [ends](float x)
        {
            return 0.25f + 0.5f * shader::gradient_factor(shader::GRADIENT_LINEAR, ends, float2{0.25f, 0.f},
                                                          float2{0.75f, 0.f}, float2{x, 0.f});
        });
}

class GradientTool final : public LaidTool
{
public:
    GradientTool() : LaidTool({"Gradient tool", ICON_MY_GRADIENT, ImGuiMod_Alt | ImGuiKey_G, "Draw gradients."}) {}

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        ImGui::ChoiceButtons(
            "##GradientType", m_type,
            {{"##Linear", "Linear gradient, along the line from the start to the end.", true,
              type_icon(shader::GRADIENT_LINEAR)},
             {"##Radial", "Radial gradient, in circles outward from the start.", true,
              type_icon(shader::GRADIENT_RADIAL)},
             {"##Angle", "Angle gradient, one counterclockwise turn around the start, beginning at the line.", true,
              type_icon(shader::GRADIENT_ANGLE)}});
        ImGui::SameLine();

        const BlendSpace space = blend_space(ctx.edit.image.get());
        if (int shown = space;
            ImGui::ChoiceButtons("##GradientBlendSpace", shown,
                                 {{"Linear", "Mix the colors as light does."},
                                  {"sRGB", "Blend the sRGB-encoded values, as most other apps do."},
                                  {"Perceptual", "Make the change in color look even. This is only for RGB channels.",
                                   is_color(ctx.edit.image.get())},
                                  {"Log", "Change the exposure by the same number of stops at every step."}}))
            m_blend_space = shown;
        ImGui::SameLine();

        percent_slider("##GradientOpacity", "Opacity:", m_opacity, "How much the gradient covers the image.");
        if (int shown = ends(space); ImGui::ChoiceButtons(
                "##GradientEnds", shown,
                {{"##Clamp", "Clamp: blend linearly, with constant colors past the ends.", true,
                  ends_icon(shader::GRADIENT_CLAMP)},
                 {"##Extend",
                  "Extend: continue the linear blend past the ends. This is only for linear and sRGB blends.",
                  can_extend(space), ends_icon(shader::GRADIENT_EXTEND)},
                 {"##Ease", "Ease in/out: start and stop the blend gradually, with constant colors past the ends.",
                  true, ends_icon(shader::GRADIENT_EASE)}}))
            m_ends = shown;
        ImGui::SameLine();
        draw_apply_options(ctx);
        return true;
    }

    /// Draw the gradient's line under the end handles.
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
        j["type"]        = m_type;
        j["blend space"] = m_blend_space;
        j["ends"]        = m_ends;
        j["opacity"]     = m_opacity;
    }

    void load(const json &j) override
    {
        LaidTool::load(j);
        m_type        = std::clamp(j.value("type", 0), 0, shader::GRADIENT_ANGLE);
        m_blend_space = std::clamp(j.value("blend space", 0), 0, BlendSpace_COUNT - 1);
        m_ends        = std::clamp(j.value("ends", 0), 0, shader::GRADIENT_EASE);
        m_opacity     = std::clamp(j.value("opacity", 1.f), 0.f, 1.f);
    }

protected:
    GradientEdit gradient(const ToolContext &ctx) const
    {
        const Image         &img = *ctx.edit.image;
        const BlendTransform blend(blend_space(&img), img.M_to_sRGB);

        GradientEdit g;
        g.type        = m_type;
        g.ends        = ends(blend.space);
        g.start       = float2(from_pixel());
        g.end         = float2(to_pixel());
        g.from        = blend.encode(ctx.colors->exposed(false));
        g.to          = blend.encode(ctx.colors->exposed(true));
        g.blend_space = blend.space;
        g.LMS_to_RGB  = blend.LMS_to_RGB;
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
                         using namespace shader;
                         const float  t     = gradient_factor(g.type, g.ends, g.start, g.end, float2(p));
                         const float4 color = gradient_color(t, g.from, g.to, g.blend_space, g.LMS_to_RGB, g.opacity);
                         const float4 params{float(g.alpha_slot), 0.f, 0.f, 0.f};
                         float4       out = c;
                         for (int k = 0; k < 4; ++k) out[k] = edit_sample(EDIT_FILL_BLEND, c[k], k, color, params);
                         return out;
                     });
    }

    Box2i reach(const ToolContext &ctx) const override { return ctx.edit.image->data_window; }

    float4 end_color(const ToolContext &ctx, bool end) const override { return ctx.colors->exposed(end); }

private:
    /// Whether \p img's selected group has RGB channels, so that we can blend it perceptually.
    static bool is_color(const Image *img)
    { return img && group_is_rgb(img->groups[img->active_group_index(Target_Primary)].type); }

    /// The space we blend in: linear light instead of a perceptual blend if \p img's selected group is not RGB.
    BlendSpace blend_space(const Image *img) const
    { return m_blend_space == BlendSpace_Perceptual && !is_color(img) ? int(BlendSpace_Linear) : m_blend_space; }

    /// Whether a blend in \p space gives usable colors past its ends. Perceptual and logarithmic blends diverge there.
    static bool can_extend(BlendSpace space) { return space == BlendSpace_Linear || space == BlendSpace_sRGB; }

    /// How the gradient continues past its ends when we blend in \p space.
    int ends(BlendSpace space) const
    { return m_ends == shader::GRADIENT_EXTEND && !can_extend(space) ? shader::GRADIENT_CLAMP : m_ends; }

    int        m_type        = shader::GRADIENT_LINEAR; ///< GRADIENT_LINEAR, GRADIENT_RADIAL or GRADIENT_ANGLE
    BlendSpace m_blend_space = BlendSpace_Linear;
    int        m_ends        = shader::GRADIENT_CLAMP; ///< GRADIENT_CLAMP, GRADIENT_EXTEND or GRADIENT_EASE
    float      m_opacity     = 1.f;
};

} // namespace

ToolPtr make_ruler_tool() { return std::make_unique<RulerTool>(); }
ToolPtr make_line_tool() { return std::make_unique<LineTool>(); }
ToolPtr make_gradient_tool() { return std::make_unique<GradientTool>(); }
