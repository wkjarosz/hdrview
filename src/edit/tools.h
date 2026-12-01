//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/tool.h"

/** \name The tools that edit an image or measure it
    Each is free of the application, so the tests drive them through a ToolContext of their own.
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

/// Draw the foreground and background color wells as one control a frame tall, each opening an HDR color picker.
/**
    \p tonemap gives a color as the viewport would show it, which is how a well shows its own.
*/
void draw_paint_color_wells(PaintColors &colors, const std::function<float4(float4)> &tonemap);

/// Draw the outline of a tool's footprint, an ellipse, in black and white, which reads over any image.
void draw_tool_outline(ImDrawList *draw_list, float2 center, float2 radii, float degrees);
