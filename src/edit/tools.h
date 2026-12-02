//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/tool.h"

#include <optional>

/** \name The tools that edit an image or measure it
    Each depends on the application only through the ToolContext passed to it.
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

/// The context for a tool's edit: the visible group, limited to the selection and \p reach.
/**
    Returns nullopt when the two share no pixel, since an empty rectangle means "no selection" and the edit would
    then cover the whole image.
*/
std::optional<EditContext> edit_within(const ToolContext &ctx, Box2i reach);

/// Draw \p m from \p start to \p end, the window positions of its ends, with \p label at the end.
/**
    The line is drawn in black and white so that it is visible over any image. Its length and angle are written at
    its middle when the line is long enough.
*/
void draw_measurement(ImDrawList *draw_list, const Measurement &m, float2 start, float2 end,
                      const std::string &label = "");
