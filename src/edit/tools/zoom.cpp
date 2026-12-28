//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/tools.h"
#include "fonts.h"
#include "imgui_ext.h"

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
        ImGui::Checkbox("Scrubby zoom", &m_scrubby);
        ImGui::Tooltip("Drag right to zoom in and left to zoom out. Otherwise, a drag encloses the region to zoom to.");
        ImGui::SameLine();

        if (ImGui::RadioButton("Scroll to zoom", !*ctx.scroll_pans))
            *ctx.scroll_pans = false;
        ImGui::Tooltip("Under any tool, scrolling zooms the view, and Shift+scrolling pans it.");
        ImGui::SameLine();
        if (ImGui::RadioButton("Scroll to pan, pinch to zoom", *ctx.scroll_pans))
            *ctx.scroll_pans = true;
        ImGui::Tooltip(ImGui::GetIO().ConfigMacOSXBehaviors
                           ? "Under any tool, scrolling pans the view, and pinching or Cmd+scrolling zooms it."
                           : "Under any tool, scrolling pans the view, and pinching or Ctrl+scrolling zooms it.");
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
    /// How far a scrubby drag moves, in logical pixels, to double or halve the zoom.
    static constexpr float k_pixels_per_doubling = 100.f;

    bool                 m_scrubby  = true;
    bool                 m_pressed  = false; ///< Whether a press that began over the viewport is in progress
    bool                 m_dragging = false; ///< Whether that press has become a drag
    std::optional<Box2f> m_region;           ///< The region being dragged out, in window coordinates
};

} // namespace

ToolPtr make_zoom_tool() { return std::make_unique<ZoomTool>(); }
