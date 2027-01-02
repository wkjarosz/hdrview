//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

// Enough of an ImGui draw list to tessellate and emit geometry, shared by the tests that check what the
// overlay interpreter draws. ImDrawList works without an ImGui context, so these need no window and no
// graphics API. HeadlessFrame supplies a context for the tests that lay out text or widgets.

#include "vector_overlay.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace test_draw
{

/// A draw list with just enough shared state to tessellate and emit geometry.
struct TestDrawList
{
    ImDrawListSharedData shared;
    ImDrawList           list;

    TestDrawList() : list(&shared)
    {
        shared.ClipRectFullscreen   = ImVec4(-8192.f, -8192.f, 8192.f, 8192.f);
        shared.CurveTessellationMaxError = 1.12f;
        // no anti-aliasing, so a vertex count reflects the path and not the fringe around it
        shared.InitialDrawFlags = ImDrawFlags_None;
        shared.SetCircleTessellationMaxError(0.30f);

        // ImDrawList looks up anti-aliased lines in the atlas texture
        static ImFontAtlas atlas;
        if (!atlas.TexIsBuilt)
        {
            atlas.AddFontDefaultBitmap();
            ImFontAtlasBuildMain(&atlas);
        }
        shared.FontAtlas       = &atlas;
        shared.TexUvLines      = atlas.Builder->TexUvLines;
        shared.TexUvWhitePixel = atlas.TexUvWhitePixel;

        // what ImGui does at the top of each frame; without it the first PushClipRect has no command to amend
        list._ResetForNewFrame();
        list._SetPixelDensity(1.f); // ImDrawList skips every stroke at the initial density of zero
        list.PushClipRectFullScreen();
    }
};

/// A headless ImGui frame with the default font, enough to lay text out without a window or a renderer.
struct HeadlessFrame
{
    ImGuiContext *context = ImGui::CreateContext();

    HeadlessFrame()
    {
        ImGuiIO &io    = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        // the atlas then builds its glyphs on demand instead of waiting for a renderer to upload them
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
        ImGui::SetNextWindowSize(ImVec2(600.f, 100.f));
        ImGui::Begin("Headless", nullptr, ImGuiWindowFlags_NoDecoration);
    }
    ~HeadlessFrame()
    {
        ImGui::End();
        ImGui::EndFrame();
        ImGui::DestroyContext(context);
    }
};

/// Identity image-to-screen mapping, so expected coordinates are the ones the commands name.
inline VgTransform identity_transform()
{
    VgTransform x;
    x.to_screen = [](float2 p) { return p; };
    x.scale     = 1.f;
    return x;
}

/// Axis-aligned bounds of everything written into the vertex buffer.
struct Bounds
{
    float min_x = FLT_MAX, min_y = FLT_MAX, max_x = -FLT_MAX, max_y = -FLT_MAX;
    bool  empty() const { return min_x > max_x; }
};

inline Bounds vertex_bounds(const ImDrawList &list)
{
    Bounds b;
    for (int i = 0; i < list.VtxBuffer.Size; ++i)
    {
        const ImVec2 p = list.VtxBuffer[i].pos;
        b.min_x        = std::min(b.min_x, p.x);
        b.min_y        = std::min(b.min_y, p.y);
        b.max_x        = std::max(b.max_x, p.x);
        b.max_y        = std::max(b.max_y, p.y);
    }
    return b;
}

inline VgCommand cmd(VgCommand::Type type, std::vector<float> data = {}, std::string text = {})
{
    return VgCommand{type, std::move(data), std::move(text)};
}

} // namespace test_draw
