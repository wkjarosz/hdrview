//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct ImDrawList;

/// One command of a retained drawing program drawn over an image, in that image's pixel coordinates.
/**
    tev's `VectorGraphics` IPC packet carries these commands. The model is NanoVG's: a mutable graphics state
    (colors, widths, font) with a save/restore stack, and a path built from subpaths that is then stroked,
    filled, or both. The arguments are a flat array of floats whose length is fixed per type, plus a string for
    the two types that have one.
*/
struct VgCommand
{
    /// Numbered as in the wire protocol; see tev's VectorGraphics.h.
    enum class Type : int8_t
    {
        Invalid            = 127,
        Save               = 0,
        Restore            = 1,
        FillColor          = 2,
        Fill               = 3,
        StrokeColor        = 4,
        Stroke             = 5,
        BeginPath          = 6,
        ClosePath          = 7,
        PathWinding        = 8,
        DebugDumpPathCache = 9,
        MoveTo             = 10,
        LineTo             = 11,
        ArcTo              = 12,
        Arc                = 13,
        BezierTo           = 14,
        Circle             = 15,
        Ellipse            = 16,
        QuadTo             = 17,
        Rect               = 18,
        RoundedRect        = 19,
        RoundedRectVarying = 20,
        Text               = 21,
        TextAlign          = 22,
        FontFace           = 23,
        FontSize           = 24,
        StrokeWidth        = 25,
    };

    /// Whether a size is in image pixels (and so scales with zoom) or in screen pixels.
    using ScaleKind = int;
    enum ScaleKind_ : ScaleKind
    {
        ScaleKind_Relative = 0,
        ScaleKind_Absolute = 1,
    };

    /// Bit flags, matching NanoVG's NVG_ALIGN_*.
    using TextAlign = int;
    enum TextAlign_ : TextAlign
    {
        TextAlign_Left     = 1 << 0,
        TextAlign_Center   = 1 << 1,
        TextAlign_Right    = 1 << 2,
        TextAlign_Top      = 1 << 3,
        TextAlign_Middle   = 1 << 4,
        TextAlign_Bottom   = 1 << 5,
        TextAlign_Baseline = 1 << 6,
    };

    Type               type = Type::Invalid;
    std::vector<float> data;
    std::string        text; ///< only Text and FontFace carry one

    /// The number of floats in `data` for \p type, or -1 for an unknown type.
    /**
        The wire format has no per-command length, so we can parse a command stream only through this
        function.
    */
    static int num_floats(Type type);

    static bool has_text(Type type) { return type == Type::Text || type == Type::FontFace; }
};

/// The image's placement on screen, for draw_vector_overlay().
struct VgTransform
{
    /// Maps image pixel coordinates to ImGui screen coordinates, usually through HDRViewApp::app_pos_at_pixel().
    std::function<float2(float2)> to_screen;
    /// Screen pixels per image pixel, for sizes flagged Relative; positive even when the image is flipped.
    float scale = 1.f;
    /// Resolves a NanoVG font-face name ("sans", "sans-bold", "mono") to a font; may return nullptr.
    std::function<void *(const std::string &)> font_for;
    /// The overlay's initial font, also used when a face name is unknown.
    void *default_font = nullptr;
    /// Screen size of \p text in \p face at \p size; null when there is no font to measure with.
    std::function<float2(const std::string &face, float size, const std::string &text)> measure_text;
};

/// The size glyphs are rasterized at to draw text of nominal size \p size.
/**
    Dear ImGui bakes a font into its atlas at each requested size, and a large size is expensive to rasterize.
    We bake at powers of two up to a cap, which gives a few sizes to reuse, and scale the glyph quads by the
    remaining factor.

    \p size excludes the zoom. Otherwise, zooming would request an unbaked size every frame, and the text would
    shift as it crossed from one baked size to the next. Measuring also uses this, since measuring a size bakes
    it.
*/
float text_baked_size(float size);

/// Where a string of \p size is drawn when anchored at \p anchor under \p align (VgCommand's TextAlign).
/**
    Drawing and hit testing both use this, so they agree on the position of a string.
*/
float2 aligned_text_pos(float2 anchor, float2 size, VgCommand::TextAlign align);

/**
    Execute \p commands into \p draw_list. Unsupported commands are skipped, not approximated.

    \param draw_list      Where to draw; its path state is unchanged on return
    \param commands       The program, executed in order
    \param xform          Where the image is on screen, and how big
    \param default_color  Stroke and fill color before the program sets one
    \param on_unsupported Called once per distinct skipped command, with a stable name to rate-limit on
*/
void draw_vector_overlay(ImDrawList *draw_list, const std::vector<VgCommand> &commands, const VgTransform &xform,
                         uint32_t default_color, const std::function<void(const char *)> &on_unsupported = {});
