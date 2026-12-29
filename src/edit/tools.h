//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/tool.h"

#include <optional>

/** \name The tools that edit an image, select part of it, measure it or zoom the view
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
ToolPtr make_select_tool();
ToolPtr make_zoom_tool();
///@}

/// The context for a tool's edit: the visible group, limited to the selection and \p reach.
/**
    Returns nullopt when the two share no pixel, because an empty rectangle means "no selection", and the edit would
    then cover the whole image.
*/
std::optional<EditContext> edit_within(const ToolContext &ctx, Box2i reach);

/// A function that draws an icon of \p size centered at \p center, for an icon that no icon font has.
using DrawIcon = void (*)(ImDrawList *draw_list, ImVec2 center, float size, ImU32 color);

/// An options-bar slider that shows a setting between 0 and 1 as a percentage.
/**
    \p label precedes the value, and ends with a colon if it is a word. An \p icon replaces \p label: we put blanks
    before the value and draw the icon over them, so that the icon and the value are centered together.
*/
bool percent_slider(const char *id, const char *label, float &value, const char *tooltip, DrawIcon icon = nullptr);

/// \p size after the [ and ] keys of this frame, which shrink and grow it by about 10%, and by at least 1.
float bracket_step(float size);

/// Draw \p m from \p start to \p end, the window positions of its ends, with \p label at the end.
/**
    We draw the line in black and white so that it is visible over any image, and write its length and angle at its
    middle if it is long enough.
*/
void draw_measurement(ImDrawList *draw_list, const Measurement &m, float2 start, float2 end,
                      const std::string &label = "");
