//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "colorspace.h"
#include "edit/command.h"
#include "edit/preview.h"
#include "fwd.h"
#include "json.h"
#include "vector_overlay.h"
#include "view_fit.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <imgui.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/// Scale \p color into [0, 1] if a component exceeds 1, and return the exposure in stops that reverses the scaling.
inline float extract_exposure(float4 &color)
{
    const float most     = std::max({color.x, color.y, color.z});
    const float exposure = most > 1.f ? std::log2(most) : 0.f;
    color                = float4{color.xyz() * std::pow(2.f, -exposure), color.w};
    return exposure;
}

/// The foreground and background colors the tools paint with.
/**
    Each color is linear, in the primaries of the image it is painted on. Each also has an exposure in stops, so a
    color can exceed 1 while its color well still shows a hue.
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

    /// Swap the foreground and background colors, with their exposures.
    void swap()
    {
        std::swap(foreground, background);
        std::swap(foreground_exposure, background_exposure);
    }

    /// Return to the defaults: opaque black over opaque white, without exposure.
    void reset() { *this = PaintColors{}; }
};

/// A distance between two pixels, measured with the ruler and listed in the pixel inspector.
struct Measurement
{
    int2 start, end;

    /// The distance in pixels between the two pixels' centers.
    float length() const { return la::length(float2(end - start)); }
    /// The angle in degrees, counterclockwise on screen from the +x axis, in [0, 360).
    float angle() const
    {
        const float2 to(end - start);
        const float  degrees = std::atan2(-to.y, to.x) * 180.f / 3.14159265358979f;
        return degrees < 0.f ? degrees + 360.f : degrees;
    }
};

/// The application state a tool can access for one frame: the current image, and the view that shows it.
/**
    HDRViewApp::tool_context() fills it in. A tool reads the mouse and the keyboard from Dear ImGui directly, as any
    widget does.
*/
struct ToolContext
{
    EditContext  edit;             ///< The current image and the selection; see EditContext.
    Box2i       *selection = nullptr; ///< The selection, which edit.roi copies
    Box2i       *selection_live = nullptr; ///< The selection as drawn, including a drag in progress
    PaintColors *colors = nullptr; ///< The foreground and background colors, shared by every tool.
    /// The ruler's measurements, which the pixel inspector lists beside its watched pixels.
    std::vector<Measurement> *measurements = nullptr;
    bool       *show_probes      = nullptr; ///< Whether the viewport draws the watched pixels and the measurements
    bool       *show_annotations = nullptr; ///< Whether the viewport draws the annotations
    VgTransform view; ///< The image's placement on screen, and the fonts for its vector overlay
    bool       *scroll_pans = nullptr; ///< Whether scrolling pans the view; see Toolbox::scroll_pans
    /// Whether the mouse is over the viewport this frame, not over a window or dialog, and not panning with Space.
    bool hovered = false;

    std::function<float2(float2)> pixel_at_app_pos; ///< The image position at a window position.
    std::function<float2(float2)> app_pos_at_pixel; ///< The window position where an image position is drawn.
    std::function<float4(float4)> tonemap;          ///< An image value as the viewport would show it, in linear light.
    /// Preview an edit in the viewport this frame, before the edit is applied; see EditPreview.
    std::function<void(const EditPreview &)> preview;
    /** \name Functions that zoom the view, with positions in window coordinates */
    ///@{
    std::function<void(float, float2)> zoom_by; ///< Scale the view about a position.
    std::function<void(int, float2)> zoom_step; ///< Zoom in (1) or out (-1) to the next power of two, about a position.
    std::function<void(const Box2f &)> zoom_to; ///< Fit a region to the viewport.
    std::function<void()>                 zoom_to_100; ///< Show each image pixel as one screen pixel.
    std::function<void(ViewWindow, bool)> fit_view; ///< Fit one of the image's windows, or fill the viewport with it.
    ViewFit *fit = nullptr; ///< The automatic fit or fill command, and the options bar's settings
    ///@}
    /// Draw an icon (the tool's or a setting's) in the options bar, on the same line as the next widget.
    std::function<void(const char *)> icon;

    /// The opaque Dear ImGui color in which the viewport would show \p color.
    ImU32 shown_color(const float4 &color) const
    {
        const float4 c = linear_to_sRGB(tonemap(float4{color.x, color.y, color.z, 1.f}));
        return ImGui::ColorConvertFloat4ToU32(
            ImVec4(std::clamp(c.x, 0.f, 1.f), std::clamp(c.y, 0.f, 1.f), std::clamp(c.z, 0.f, 1.f), 1.f));
    }

    /// Whether the mouse is close enough to \p pixel's center on screen for a drag begun there to grab it.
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

/// Whether \p chord was pressed for the selected tool, according to Dear ImGui's shortcut routing.
/**
    The route is global, the lowest priority: a focused window that uses the chord takes precedence, as does an item
    that takes text input or every key. Dear ImGui grants a route the frame after the first request, so a tool must
    call this every frame in which it may use the chord. The route's owner also takes the key from keyboard
    navigation. We therefore request no route while a popup is open, so that Escape closes only the popup.
*/
bool tool_shortcut(ImGuiKeyChord chord, ImGuiInputFlags flags = 0);

/// A mode of the mouse over the viewport: its name, what it draws, and what it does.
/**
    To add a tool, write a subclass and return it from a make_*_tool() function (edit/tools.h). Settings are
    members, so they persist while the application runs, and save() and load() persist them between runs. The
    application calls update(), draw() and draw_options() once per frame, for the selected tool only, so there are no
    widgets to build or keep in sync.
*/
class Tool
{
public:
    /// The tool's name, icon, shortcut and tooltip, for the action registry, the Tools menu and the tool palette.
    struct Info
    {
        std::string   name; ///< Shown in the menu; also the tool's key in the action registry and the tests.
        std::string   icon;
        ImGuiKeyChord chord = ImGuiKey_None;
        std::string   tooltip;
    };

    /// An operation of the tool that does not use the mouse, registered by the application as an action.
    struct Command
    {
        std::string name, icon;
        /// Whether the command applies to this image now; the command palette lists it only while it does.
        std::function<bool(const ConstImagePtr &)> applies;
        std::function<void(ToolContext &)>         run;
    };

    /// A form of the tool, such as a shape the annotate tool draws, which the palette offers behind its button.
    struct Variant
    {
        std::string icon, name;
    };

    explicit Tool(Info info) : m_info(std::move(info)) {}
    virtual ~Tool() = default;

    /// The tool's name, shortcut and tooltip, and the icon of its selected variant.
    const Info &info() const { return m_info; }

    /// The tool's variants, or none for a tool with one form.
    const std::vector<Variant> &variants() const { return m_variants; }
    int                         variant() const { return m_variant; }
    /// Select the variant \p v, whose icon the tool's button then shows.
    void set_variant(int v)
    {
        m_variant   = v;
        m_info.icon = m_variants[size_t(v)].icon;
    }
    /// Select the next variant, wrapping around; pressing the selected tool's key does this.
    void next_variant()
    {
        if (!m_variants.empty())
            set_variant((m_variant + 1) % int(m_variants.size()));
    }

    /// Draw the tool's settings into the options bar, or return false to show the view's controls there instead.
    virtual bool draw_options(ToolContext &) { return false; }

    /// Respond to the mouse and the keyboard; called every frame while there is an image, even if !ctx.hovered.
    virtual void update(ToolContext &) {}

    /// Draw the tool's decorations over the viewport, such as the outline of a brush.
    virtual void draw(const ToolContext &) const {}

    /// The tool's commands, at addresses that stay valid for the tool's lifetime.
    virtual const std::vector<Command> &commands() const
    {
        static const std::vector<Command> none;
        return none;
    }

    /// Finish whatever spans frames, such as a stroke, before something else changes the image or the tool.
    virtual void finish() {}

    /// Undo what the press in progress has done, because a second finger landed and made it a pinch or a pan.
    virtual void cancel() { finish(); }

    /// Write the tool's settings into \p j, and read them back.
    virtual void save(json &) const {}
    virtual void load(const json &) {}

protected:
    Info                 m_info;
    std::vector<Variant> m_variants;
    int                  m_variant = 0;
};

using ToolPtr = std::unique_ptr<Tool>;

/// A tool defined by functions, for tools whose state is in HDRViewApp.
class LambdaTool final : public Tool
{
public:
    LambdaTool(Info info, std::function<void(ToolContext &)> update, std::function<void(const ToolContext &)> draw,
               std::function<void(ToolContext &)> options = {}) :
        Tool(std::move(info)), m_update(std::move(update)), m_draw(std::move(draw)), m_options(std::move(options))
    {
    }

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

private:
    std::function<void(ToolContext &)>       m_update;
    std::function<void(const ToolContext &)> m_draw;
    std::function<void(ToolContext &)>       m_options;
};
