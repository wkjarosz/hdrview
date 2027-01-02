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

/// The tools and their shared state: the selected tool, the paint colors, the measurements, and the tool palette.
/**
    HDRViewApp owns one Toolbox, creates its tools, and passes the selected tool a ToolContext each frame. Toolbox
    itself does not depend on the application.
*/
struct Toolbox
{
    /// Where and how the tool palette floats over the viewport.
    struct Palette
    {
        bool shown    = true;  ///< Whether the palette is drawn at all
        bool vertical = true;  ///< Whether it lists the tools top to bottom, rather than left to right
        /// The number of buttons across: 1, 2 with color wells twice the size, or 0 when only the title bar is shown.
        int  columns  = 1;
        int  corner   = 0;     ///< The viewport corner it is anchored to: 0=TL, 1=TR, 2=BL, 3=BR
        bool dragging = false; ///< Whether the user is dragging it, in which case we do not anchor it
    };

    std::vector<ToolPtr> tools;                    ///< Indexed by MouseMode_
    MouseMode            mode = MouseMode_PanZoom; ///< The selected tool; change it only through select()
    /// Whether each tool is selected, for the radio group of actions that select them.
    bool                     selected[MouseMode_COUNT] = {true};
    PaintColors              colors;       ///< The foreground and background colors the tools paint with
    std::vector<Measurement> measurements; ///< The ruler's measurements, listed after the watched pixels
    Palette                  palette;
    Palette                  settled_palette; ///< A copy of \ref palette from before any drag or resize in progress
    /// Whether scrolling pans the view and Shift+scrolling zooms it.
    /**
        Otherwise, scrolling zooms and Shift+scrolling pans. A pinch zooms either way.
    */
    bool scroll_pans = false;

    Tool &current() const { return *tools[size_t(mode)]; }
    Tool &operator[](MouseMode m) const { return *tools[size_t(m)]; }

    /// Select the tool \p m, after finishing what the previously selected tool had in progress.
    void select(MouseMode m);
    /// Call the selected tool's finish(), before something else changes the image.
    void finish();

    /// Save the colors, the palette's layout, and each tool's settings under its name, as user settings.
    void save(json &j) const;
    void load(const json &j);

    /// Draw the tool palette in a corner of the viewport, if it is shown.
    /**
        The palette contains the tools, the color wells and, in its title bar, a button that changes its size. The title
        bar runs down the left edge of a horizontal palette. The user can drag the palette to another corner.

        \param viewport_min   The viewport's top left corner, in window coordinates
        \param viewport_size  The viewport's size
        \param over_separator Whether the mouse could resize a panel, which then has priority over the palette's padding
        \param button         Draws the button that selects a tool
        \param tonemap        An image value as the viewport would show it, for the color wells
    */
    void draw_palette(float2 viewport_min, float2 viewport_size, bool over_separator,
                      const std::function<void(MouseMode)> &button, const std::function<float4(float4)> &tonemap);

    /// Return the part of \p viewport beside the palette, or all of it if the palette is hidden or collapsed.
    /**
        While the user drags or resizes the palette, this is the area beside it before the drag, so that what is drawn
        there does not move until the user releases the mouse.
    */
    Box2f area_beside_palette(Box2f viewport) const;
};

/// Whether Space is held for panning, which overrides the selected tool.
/**
    It is false if Space was pressed after the mouse button, so that a stroke or drag in progress continues.
*/
bool space_pans();
