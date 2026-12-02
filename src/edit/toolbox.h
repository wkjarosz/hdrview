//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/tool.h"
#include "fwd.h"
#include "json.h"

#include <functional>
#include <vector>

/// The tools and what they share: which one is selected, the paint colors, and the measurements kept.
/**
    The application owns one, fills in its tools, and hands the selected one a ToolContext each frame; nothing here
    knows the application.
*/
struct Toolbox
{
    std::vector<ToolPtr> tools;                    ///< Indexed by MouseMode_
    MouseMode            mode = MouseMode_PanZoom; ///< The selected tool, which only select() changes
    /// Whether each tool is the selected one, for the radio group of actions that choose them.
    bool                     selected[MouseMode_COUNT] = {true};
    PaintColors              colors;       ///< The foreground and background colors the tools paint with
    std::vector<Measurement> measurements; ///< What the ruler measured, listed after the watched pixels
    bool                     wide = false; ///< Whether the palette is two buttons across, and its wells twice the size

    Tool &current() const { return *tools[size_t(mode)]; }
    Tool &operator[](MouseMode m) const { return *tools[size_t(m)]; }

    /// Select the tool \p m, finishing what the one selected before had under way.
    void select(MouseMode m);
    /// Have the selected tool finish what spans frames, before something else changes the image.
    void finish();

    /// The colors, the palette's width and each tool's own settings, under the tool's name, as user settings.
    void save(json &j) const;
    void load(const json &j);
};

/// Whether Space is held, which lends the mouse to panning whatever tool is selected.
/**
    Not when Space went down after the mouse button did: a stroke or a drag under way keeps the mouse.
*/
bool space_pans();

/// Draw the tool palette's contents into the window just begun: its title bar's widen button, the tools, the wells.
/**
    \param vertical Whether the tools run down the palette, not across it
    \param open     Whether the window shows its contents, as ImGui::Begin() reported
    \param button   Draws the button that chooses a tool
    \param tonemap  An image value as the viewport would show it, for the color wells
*/
void draw_tool_palette_contents(Toolbox &box, bool vertical, bool open,
                                const std::function<void(MouseMode)> &button,
                                const std::function<float4(float4)> &tonemap);
