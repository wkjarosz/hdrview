/** \file welcome.h
    \author Wojciech Jarosz
*/

#pragma once

#include "box.h"

/// Draw HDRView's icon, name and version with a few common commands, centered in \p area.
/**
    A click on a command runs it. We put the commands below the icon or to its right, whichever fits \p area better.
    If neither fits, we draw only the commands. In a narrow area we leave out their shortcuts, and if the commands do
    not fit either, we draw nothing.
*/
void draw_welcome_screen(const Box2f &area, bool has_recent_files);
