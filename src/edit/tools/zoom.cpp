//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/tools.h"
#include "fonts.h"
#include "imgui_ext.h"
#include "platform_utils.h"

#include <cmath>
#include <optional>

namespace
{

/// Zooms the view: a click zooms by one step, and a drag zooms continuously or to the region it encloses.
class ZoomTool final : public Tool
{
public:
    ZoomTool() :
        Tool({"Zoom", ICON_MY_ZOOM_TOOL, ImGuiKey_Z, "Click to zoom in, Alt+click to zoom out, or drag to zoom."})
    {
    }

    bool draw_options(ToolContext &ctx) override
    {
        ctx.icon(m_info.icon.c_str());
        draw_fit_options(ctx);

        const float inner  = ImGui::GetStyle().ItemInnerSpacing.x;
        bool        region = !m_scrubby;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Drag");
        ImGui::SameLine(0.f, inner);
        ImGui::IconSwitch(
            "##Drag", region, {ICON_MY_SCRUB, ICON_MY_SELECT},
            {"Scrubby zoom: drag right to zoom in and left to zoom out.", "Drag a box around the region to zoom to."});
        m_scrubby = !region;

        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Scroll");
        ImGui::SameLine(0.f, inner);
        ImGui::IconSwitch("##Scroll", *ctx.scroll_pans, {ICON_MY_ZOOM_TOOL, ICON_MY_PAN_ZOOM_TOOL},
                          {"Under any tool, scrolling zooms the view, and Shift+scrolling pans it.",
                           k_reads_trackpad_pinch
                               ? "Under any tool, scrolling pans the view, and pinching or Shift+scrolling zooms it."
                               : "Under any tool, scrolling pans the view, and Shift+scrolling zooms it."});
        return true;
    }

    void update(ToolContext &ctx) override
    {
        const auto  &io = ImGui::GetIO();
        const float2 mouse{io.MousePos};

        if (ctx.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_pressed  = true;
            m_dragging = false;
        }
        if (!m_pressed)
            return;

        if (tool_shortcut(ImGuiKey_Escape))
            return finish();

        const float2 start{io.MouseClickedPos[ImGuiMouseButton_Left]};
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            // the view does not move until the drag passes Dear ImGui's threshold, since it may still be a click
            const bool dragged = m_dragging;
            m_dragging |= ImGui::IsMouseDragging(ImGuiMouseButton_Left);
            if (m_scrubby && dragged)
                ctx.zoom_by(std::exp2(io.MouseDelta.x / k_pixels_per_doubling), start);
            m_region = !m_scrubby && m_dragging ? std::optional<Box2f>{Box2f{start, mouse}.make_valid()} : std::nullopt;
            return;
        }

        if (m_region && m_region->has_volume())
            ctx.zoom_to(*m_region);
        else if (!m_dragging)
            ctx.zoom_step(io.KeyAlt ? -1 : 1, start);
        finish();
    }

    void draw(const ToolContext &) const override
    {
        if (!m_region)
            return;
        // black and white, so that the outline is visible over any image
        auto draw_list = ImGui::GetBackgroundDrawList();
        draw_list->AddRect(m_region->min, m_region->max, IM_COL32_BLACK, 0.f, 3.f, ImDrawFlags_StrokeCenter);
        draw_list->AddRect(m_region->min, m_region->max, IM_COL32_WHITE, 0.f, 1.f, ImDrawFlags_StrokeCenter);
    }

    /// Forget the press in progress, so that its release does not zoom.
    void finish() override
    {
        m_pressed = m_dragging = false;
        m_region.reset();
    }

    void save(json &j) const override { j["scrubby"] = m_scrubby; }
    void load(const json &j) override { m_scrubby = j.value("scrubby", m_scrubby); }

private:
    /// Draw the buttons for 100%, Fit and Fill, the window they apply to, and whether they repeat automatically.
    static void draw_fit_options(ToolContext &ctx)
    {
        ViewFit   &fit        = *ctx.fit;
        const bool is_auto    = fit.is_automatic();
        const bool has_window = ctx.edit.image && (fit.window != ViewWindow_Selection || ctx.edit.roi.has_volume());

        const float  inner = ImGui::GetStyle().ItemInnerSpacing.x;
        const ImVec2 to_label{0.f, -1.f}; // a button as wide as its label

        ImGui::BeginDisabled(!ctx.edit.image);
        if (ImGui::IconButton("100%", nullptr, to_label))
            ctx.zoom_to_100();
        ImGui::Tooltip("Show each image pixel as one screen pixel.");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!has_window);
        for (bool fill : {false, true})
        {
            ImGui::SameLine(0.f, inner);
            const bool was_on = is_auto && fit.fill == fill;
            bool       on     = was_on;
            if (ImGui::IconButton(fill ? "Fill" : "Fit", &on, to_label))
            {
                if (!ImGui::GetIO().KeyShift)
                    ctx.fit_view(fit.window, fill); // once, which turns off the automatic command
                else if (was_on)
                    fit.cancel();
                else
                    fit.set_automatic(fill, fit.window);
                fit.fill = fill;
            }
            ImGui::Tooltip(fill ? "Cover the whole viewport with the window at right, cropping what extends past it. "
                                  "Shift+click to turn this on or off as the automatic mode."
                                : "Show all of the window at right in the viewport. "
                                  "Shift+click to turn this on or off as the automatic mode.");
        }
        ImGui::EndDisabled();

        ImGui::SameLine(0.f, inner);
        // wide enough for the longest name and the arrow
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("Display window").x + 2.f * ImGui::GetStyle().FramePadding.x +
                                ImGui::GetFrameHeight());
        if (ImGui::Combo("##FitWindow", &fit.window, "Display window\0Data window\0Selection\0") && is_auto)
            fit.set_automatic(fit.fill, fit.window);
        ImGui::Tooltip("What Fit and Fill show.");

        ImGui::SameLine(0.f, inner);
        if (bool on = is_auto; ImGui::IconButton("Auto", &on, to_label))
        {
            if (on)
                fit.set_automatic(fit.fill, fit.window);
            else
                fit.cancel();
        }
        ImGui::Tooltip("Repeat the last Fit or Fill as the image or viewport changes, until you pan or zoom.");
    }

    /// How far a scrubby drag moves, in logical pixels, to double or halve the zoom.
    static constexpr float k_pixels_per_doubling = 100.f;

    bool                 m_scrubby  = true;
    bool                 m_pressed  = false; ///< Whether a press that began over the viewport is in progress
    bool                 m_dragging = false; ///< Whether that press has become a drag
    std::optional<Box2f> m_region;           ///< The region being dragged out, in window coordinates
};

} // namespace

ToolPtr make_zoom_tool() { return std::make_unique<ZoomTool>(); }
