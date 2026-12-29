/** \file metal_capture.h
    \author Wojciech Jarosz

    Screen capture for Dear ImGui Test Engine on Metal, for which Hello ImGui installs none.
*/

#pragma once

#include "imgui.h"
#include "imgui_internal.h"

struct ImGuiTestEngineIO;

/// Install a screen capture function that reads the Metal layer's frames.
/**
    The frame holds HDRView's extended sRGB, so we clamp it to [0, 1] and quantize it, as the OpenGL capture in
    src/app-windows.cpp does. On a Retina display we average the pixels that each point covers.
*/
void install_metal_capture(ImGuiTestEngineIO &io);

/// Save `rect` of the last frame, given in points, as a PNG with every pixel of a Retina display.
/**
    Call it from the main thread. The test engine's own capture is limited to one pixel per point.
*/
bool save_metal_frame(const char *file, const ImRect &rect);
