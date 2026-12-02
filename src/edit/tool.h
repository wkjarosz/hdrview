//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/command.h"
#include "edit/preview.h"
#include "fwd.h"
#include "json.h"
#include "vector_overlay.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <imgui.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/// The foreground and background colors the tools paint with.
/**
    Linear values in the primaries of whichever image they land on, each with an exposure in stops so a color can
    reach past 1 while its well still shows a hue.
*/
struct PaintColors
{
    float4 foreground{0.f, 0.f, 0.f, 1.f}, background{1.f, 1.f, 1.f, 1.f};
    float  foreground_exposure = 0.f, background_exposure = 0.f;

    /// The foreground color, or the background one, with its exposure applied.
    float4 exposed(bool background_color = false) const
    {
        const float4 &c = background_color ? background : foreground;
        const float   s = std::pow(2.f, background_color ? background_exposure : foreground_exposure);
        return float4{c.x * s, c.y * s, c.z * s, c.w};
    }

    /// Exchange the foreground and the background, exposures and all.
    void swap()
    {
        std::swap(foreground, background);
        std::swap(foreground_exposure, background_exposure);
    }
};

/// A distance measured between two pixels, which the ruler takes and the pixel inspector lists.
struct Measurement
{
    int2 start, end;

    /// In pixels, between the two pixels' centers.
    float length() const { return la::length(float2(end - start)); }
    /// In degrees, counterclockwise on screen from pointing right, within [0, 360).
    float angle() const
    {
        const float2 to(end - start);
        const float  degrees = std::atan2(-to.y, to.x) * 180.f / 3.14159265358979f;
        return degrees < 0.f ? degrees + 360.f : degrees;
    }
};

/// What a tool sees of the application for one frame: the image under the mouse, and the view it is shown through.
/**
    Filled in by HDRViewApp::tool_context(). A tool reads the mouse and the keyboard from Dear ImGui itself, as any
    widget does.
*/
struct ToolContext
{
    EditContext  edit;             ///< The current image and the selection; see EditContext.
    PaintColors *colors = nullptr; ///< The foreground and background colors, shared by every tool.
    /// The measurements kept, which the pixel inspector lists beside its watched pixels.
    std::vector<Measurement> *measurements = nullptr;
    bool       *show_probes      = nullptr; ///< Whether the viewport draws the watched pixels and the measurements
    bool       *show_annotations = nullptr; ///< Whether the viewport draws the annotations
    VgTransform view; ///< Where the image is on screen, and the fonts its vector overlay is set in
    /// Whether the mouse is the viewport's this frame: over it, and over no window or dialog.
    bool  hovered = false;
    float zoom    = 1.f; ///< How many screen pixels one image pixel covers.

    std::function<float2(float2)> pixel_at_app_pos; ///< Where in the image a position in the window falls.
    std::function<float2(float2)> app_pos_at_pixel; ///< Where in the window a position in the image is drawn.
    std::function<float4(float4)> tonemap;          ///< An image value as the viewport would show it.
    /// Have the viewport show an edit over the image this frame, before it is made; see EditPreview.
    std::function<void(const EditPreview &)> preview;
    /// Draw an icon in the options bar, on a line with the widget that follows: the tool's own, or a setting's.
    std::function<void(const char *)> icon;

    /// \p color as the Dear ImGui color the viewport would show it in, opaque.
    ImU32 shown_color(const float4 &color) const
    {
        const float4 c = tonemap(float4{color.x, color.y, color.z, 1.f});
        return ImGui::ColorConvertFloat4ToU32(
            ImVec4(std::clamp(c.x, 0.f, 1.f), std::clamp(c.y, 0.f, 1.f), std::clamp(c.z, 0.f, 1.f), 1.f));
    }

    /// Whether the mouse is near enough to \p pixel's center on screen for a drag begun there to take hold of it.
    bool mouse_near(int2 pixel) const
    {
        const float2 at = app_pos_at_pixel(float2(pixel) + 0.5f) - float2{ImGui::GetIO().MousePos};
        return la::length(at) < 8.f;
    }

    /// The image pixel under the mouse.
    int2 mouse_pixel() const
    {
        const float2 p = pixel_at_app_pos(float2{ImGui::GetIO().MousePos});
        return int2{int(std::floor(p.x)), int(std::floor(p.y))};
    }
};

/// Whether \p chord was pressed for the selected tool, by Dear ImGui's shortcut routing.
/**
    A global route, the lowest: a focused window's use of the chord outranks it, as does an item taking text or
    every key. A route is granted the frame after it is first asked for, so a tool asks every frame it wants the
    chord, not only once it expects it. The winner owns the key, which keeps keyboard navigation from acting on it
    too; so none is asked for while a popup is open, whose Escape then closes the popup and nothing else.
*/
bool tool_shortcut(ImGuiKeyChord chord, ImGuiInputFlags flags = 0);

/// One of the things the mouse can do over the viewport: what it is called, what it draws, and what it does.
/**
    Add one by writing a subclass and handing it out from a make_*_tool() (edit/tools.h). Settings live as members,
    so they persist while the application runs, and through save() and load() between runs. update(), draw() and
    draw_options() are called once a frame, for the selected tool only: there are no widgets to build or keep in
    step.
*/
class Tool
{
public:
    /// Everything the action registry, the Tools menu and the tool palette need to address this tool.
    struct Info
    {
        std::string   name; ///< Shown in the menu; also the key the action registry and the tests address it by.
        std::string   icon;
        ImGuiKeyChord chord = ImGuiKey_None;
        std::string   tooltip;
    };

    /// Something the tool can do apart from the mouse, which the application offers as an action of that name.
    struct Command
    {
        std::string name, icon;
        /// Whether it can be done to this image now; the command palette lists it only while it can.
        std::function<bool(const ConstImagePtr &)> applies;
        std::function<void(ToolContext &)>         run;
    };

    explicit Tool(Info info) : m_info(std::move(info)) {}
    virtual ~Tool() = default;

    const Info &info() const { return m_info; }

    /// Whether a drag over the viewport pans the view, as it does for the tools that take no drags themselves.
    virtual bool pans() const { return false; }

    /// Draw the tool's settings into the options bar, or return false to leave the bar to the view's controls.
    virtual bool draw_options(ToolContext &) { return false; }

    /// Respond to the mouse and the keyboard; called every frame there is an image, whether or not ctx.hovered.
    virtual void update(ToolContext &) {}

    /// Draw the tool's decorations over the viewport, such as the outline of a brush.
    virtual void draw(const ToolContext &) const {}

    /// The tool's commands, which stay where they are for as long as the tool does.
    virtual const std::vector<Command> &commands() const
    {
        static const std::vector<Command> none;
        return none;
    }

    /// Draw what the tool keeps behind its palette button, the item just drawn; true once a choice there is made.
    /**
        \p vertical says whether the palette's tools run down it. The palette selects the tool on a choice.
    */
    virtual bool draw_flyout(bool /*vertical*/) { return false; }

    /// Called when the tool is chosen while it is already the selected one.
    virtual void reselect() {}

    /// Finish whatever spans frames, such as a stroke, before something else changes the image or the tool.
    virtual void finish() {}

    /// Write the tool's settings into \p j, and read them back.
    virtual void save(json &) const {}
    virtual void load(const json &) {}

protected:
    Info m_info;
};

using ToolPtr = std::unique_ptr<Tool>;

/// A tool given as functions, for the ones whose state the application already keeps.
class LambdaTool final : public Tool
{
public:
    LambdaTool(Info info, bool pans, std::function<void(ToolContext &)> update,
               std::function<void(const ToolContext &)> draw, std::function<void()> reselect = {},
               std::function<void(ToolContext &)> options = {}) :
        Tool(std::move(info)), m_pans(pans), m_update(std::move(update)), m_draw(std::move(draw)),
        m_reselect(std::move(reselect)), m_options(std::move(options))
    {
    }

    bool pans() const override { return m_pans; }
    bool draw_options(ToolContext &ctx) override
    {
        if (m_options)
            m_options(ctx);
        return bool(m_options);
    }
    void update(ToolContext &ctx) override
    {
        if (m_update)
            m_update(ctx);
    }
    void draw(const ToolContext &ctx) const override
    {
        if (m_draw)
            m_draw(ctx);
    }
    void reselect() override
    {
        if (m_reselect)
            m_reselect();
    }

private:
    bool                                     m_pans;
    std::function<void(ToolContext &)>       m_update;
    std::function<void(const ToolContext &)> m_draw;
    std::function<void()>                    m_reselect;
    std::function<void(ToolContext &)>       m_options;
};
