//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/tool.h"

#include <optional>

/** \name The tools that edit an image or measure it
    Each is free of the application, which it sees through the ToolContext it is handed.
*/
///@{
ToolPtr make_eyedropper_tool();
ToolPtr make_brush_tool();
ToolPtr make_eraser_tool();
ToolPtr make_clone_stamp_tool();
ToolPtr make_line_tool();
ToolPtr make_gradient_tool();
ToolPtr make_ruler_tool();
///@}

/// The context a tool's edit runs in: the visible group, within the selection and \p reach.
/**
    Nothing when the two share no pixel: a rectangle without volume would mean "no selection" to the edit, which
    would then run over the whole image.
*/
std::optional<EditContext> edit_within(const ToolContext &ctx, Box2i reach);

/// Draw the foreground and background color wells as one control \p size across, each opening an HDR color picker.
/**
    \p tonemap gives a color as the viewport would show it, which is how a well shows its own. \p swap_button adds a
    button that swaps the two, in the corner neither well reaches.
*/
void draw_paint_color_wells(PaintColors &colors, const std::function<float4(float4)> &tonemap, float size,
                            bool swap_button);

/// Draw \p m between the two positions in the window its ends are shown at, with \p label at its end.
/**
    In black and white, which reads over any image, with its length and angle at its middle where the line has room.
*/
void draw_measurement(ImDrawList *draw_list, const Measurement &m, float2 start, float2 end,
                      const std::string &label = "");

/// Draw the outline of a tool's footprint, an ellipse, in black and white, which reads over any image.
void draw_tool_outline(ImDrawList *draw_list, float2 center, float2 radii, float degrees);
