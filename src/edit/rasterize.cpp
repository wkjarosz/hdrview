//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/rasterize.h"

#include "colorspace.h"
#include "common.h"
#include "edit/edit_ops.h"
#include "edit/undo.h"
#include "image.h"
#include "shared/edits.h"

#include <algorithm>
#include <cmath>

// Dear ImGui includes stb_truetype but compiles it out when it uses FreeType, so this file has its own copy.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "imstb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

using std::vector;

namespace
{

/// One run of points of a path, as NanoVG accumulates them between MoveTo calls.
struct SubPath
{
    vector<float2> points;
    bool           closed = false;
    bool           rect   = false; ///< Whether the points are a rectangle's corners, stroked with sharp corners
};

float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }

/// The pixels within \p pad of \p paths, inside \p clip.
Box2i reach_of(const vector<SubPath> &paths, float pad, const Box2i &clip)
{
    Box2f bounds;
    for (const auto &sp : paths)
        for (const auto &p : sp.points) bounds.enclose(p);
    if (bounds.is_empty())
        return Box2i{int2{0}, int2{0}};
    Box2i box{int2{int(std::floor(bounds.min.x - pad)), int(std::floor(bounds.min.y - pad))},
              int2{int(std::ceil(bounds.max.x + pad)) + 1, int(std::ceil(bounds.max.y + pad)) + 1}};
    box.intersect(clip);
    return box;
}

/// Lower each pixel of \p distance over \p box to its center's distance from \p sp, up to \p reach from \p sp.
/**
    Each segment sets the distance for the pixels beside it. Each joint sets it for the pixels in the wedge outside
    the turn between its two segments, which gives a round join. An open path has butt ends: beyond an end, we set
    the distance so that a stroke of \p half_width stops at the end, as the overlay's does, however short the end
    segment.
*/
void lower_distance(Array2Df &distance, const Box2i &box, const SubPath &sp, bool closed, float reach,
                    float half_width)
{
    // we drop repeated points, so that every segment has a direction
    vector<float2> points;
    for (const auto &p : sp.points)
        if (points.empty() || p != points.back())
            points.push_back(p);
    if (closed && points.size() > 1 && points.back() == points.front())
        points.pop_back();
    const int n = int(points.size()), segments = closed ? n : n - 1;
    if (n < 2)
        return;

    const auto direction = [&](int s) { return normalize(points[size_t((s + 1) % n)] - points[size_t(s)]); };
    const auto around    = [&](float2 lo, float2 hi)
    {
        Box2i b{int2{int(std::floor(lo.x - reach)), int(std::floor(lo.y - reach))},
                int2{int(std::ceil(hi.x + reach)) + 1, int(std::ceil(hi.y + reach)) + 1}};
        b.intersect(box);
        return b;
    };
    const auto lower = [&](int x, int y, float d)
    {
        float &least = distance(x - box.min.x, y - box.min.y);
        least        = std::min(least, d);
    };

    for (int s = 0; s < segments; ++s)
    {
        const float2 a = points[size_t(s)], b = points[size_t((s + 1) % n)];
        const float2 dir = direction(s);
        const float  len = length(b - a);
        const bool   begins = !closed && s == 0, ends = !closed && s == segments - 1;
        const Box2i  near = around(min(a, b), max(a, b));
        for (int y = near.min.y; y < near.max.y; ++y)
            for (int x = near.min.x; x < near.max.x; ++x)
            {
                const float2 p      = float2{x + 0.5f, y + 0.5f} - a;
                const float  along  = dot(p, dir);
                const float  across = std::abs(p.x * dir.y - p.y * dir.x);
                if (along >= 0.f && along <= len)
                    lower(x, y, across);
                else if (along < 0.f && begins)
                    lower(x, y, std::max(across, half_width - along));
                else if (along > len && ends)
                    lower(x, y, std::max(across, half_width + along - len));
            }
    }

    for (int j = closed ? 0 : 1; j < (closed ? n : n - 1); ++j)
    {
        const float2 at = points[size_t(j)], before = direction((j + n - 1) % n), after = direction(j);
        const Box2i  near = around(at, at);
        for (int y = near.min.y; y < near.max.y; ++y)
            for (int x = near.min.x; x < near.max.x; ++x)
                if (const float2 p = float2{x + 0.5f, y + 0.5f} - at; dot(p, before) > 0.f && dot(p, after) < 0.f)
                    lower(x, y, length(p));
    }
}

/// How far \p p lies outside the bounding rectangle of \p sp's points, negative inside it.
float outside_rect(const SubPath &sp, float2 p)
{
    Box2f r;
    for (const auto &q : sp.points) r.enclose(q);
    const float2 d = abs(p - 0.5f * (r.min + r.max)) - 0.5f * (r.max - r.min);
    return std::max(d.x, d.y);
}

/// The coat of a stroke \p width wide along \p paths.
PaintCoat stroke_coat(const vector<SubPath> &paths, float width, const float4 &color, const Box2i &clip)
{
    const float half = 0.5f * width;
    PaintCoat   coat{reach_of(paths, half + 1.f, clip), {}, color};
    if (!coat.box.has_volume())
        return coat;

    Array2Df distance{coat.box.size(), 1e30f};
    for (const auto &sp : paths)
        if (!sp.rect)
            lower_distance(distance, coat.box, sp, sp.closed, half + 1.f, half);

    coat.coverage = Array2Df{coat.box.size(), 0.f};
    for (int y = 0; y < coat.box.size().y; ++y)
        for (int x = 0; x < coat.box.size().x; ++x)
        {
            float c = clamp01(0.5f + half - distance(x, y));
            for (const auto &sp : paths)
                if (sp.rect)
                    c = std::max(c, clamp01(0.5f + half - std::abs(outside_rect(sp, float2{coat.box.min} +
                                                                                        float2{x + 0.5f, y + 0.5f}))));
            coat.coverage(x, y) = c;
        }
    return coat;
}

/// The coat from filling each of \p paths separately, as the overlay fills them.
PaintCoat fill_coat(const vector<SubPath> &paths, const float4 &color, const Box2i &clip)
{
    PaintCoat coat{reach_of(paths, 1.f, clip), {}, color};
    if (!coat.box.has_volume())
        return coat;

    const int2 size = coat.box.size();
    coat.coverage   = Array2Df{size, 0.f};
    struct Crossing
    {
        float x;
        int   turn;
    };
    vector<Crossing> crossings;

    for (const auto &sp : paths)
    {
        const int n = int(sp.points.size());
        if (n < 3)
            continue;
        if (sp.rect)
        {
            for (int y = 0; y < size.y; ++y)
                for (int x = 0; x < size.x; ++x)
                    coat.coverage(x, y) =
                        std::max(coat.coverage(x, y),
                                 clamp01(0.5f - outside_rect(sp, float2{coat.box.min} + float2{x + 0.5f, y + 0.5f})));
            continue;
        }

        // nonzero winding rule, one row at a time, antialiased over the pixel the outline crosses
        Array2Df distance{size, 1e30f};
        lower_distance(distance, coat.box, sp, true, 1.f, 0.f);
        for (int y = 0; y < size.y; ++y)
        {
            const float cy = coat.box.min.y + y + 0.5f;
            crossings.clear();
            for (int i = 0; i < n; ++i)
            {
                const float2 a = sp.points[size_t(i)], b = sp.points[size_t((i + 1) % n)];
                if ((a.y <= cy) != (b.y <= cy))
                    crossings.push_back({a.x + (cy - a.y) / (b.y - a.y) * (b.x - a.x), b.y > a.y ? 1 : -1});
            }
            std::sort(crossings.begin(), crossings.end(),
                      [](const Crossing &l, const Crossing &r) { return l.x < r.x; });

            size_t next    = 0;
            int    winding = 0;
            for (int x = 0; x < size.x; ++x)
            {
                const float cx = coat.box.min.x + x + 0.5f;
                while (next < crossings.size() && crossings[next].x < cx) winding += crossings[next++].turn;
                const float d       = distance(x, y);
                coat.coverage(x, y) = std::max(coat.coverage(x, y), clamp01(winding != 0 ? 0.5f + d : 0.5f - d));
            }
        }
    }
    return coat;
}

/// A face's files, opened.
struct Face
{
    vector<stbtt_fontinfo> fonts;

    Face(const vector<FontFile> &files)
    {
        for (const auto &f : files)
        {
            stbtt_fontinfo info;
            if (f.data && stbtt_InitFont(&info, f.data, stbtt_GetFontOffsetForIndex(f.data, f.index)))
                fonts.push_back(info);
        }
    }

    /// The first font with a glyph for \p codepoint, and the glyph in \p index; else the first font's missing glyph.
    const stbtt_fontinfo &glyph(int codepoint, int &index) const
    {
        for (const auto &f : fonts)
            if ((index = stbtt_FindGlyphIndex(&f, codepoint)) != 0)
                return f;
        index = 0;
        return fonts.front();
    }
};

/// Decode the UTF-8 codepoint in \p s at \p i, and advance \p i past it.
int next_codepoint(const std::string &s, size_t &i)
{
    const auto byte = [&s](size_t k) { return k < s.size() ? (unsigned char)s[k] : 0; };
    const int  c    = byte(i);
    const int  more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    int        code = more == 3 ? c & 0x07 : more == 2 ? c & 0x0F : more == 1 ? c & 0x1F : c;
    for (int k = 1; k <= more; ++k) code = (code << 6) | (byte(i + size_t(k)) & 0x3F);
    i += size_t(more) + 1;
    return code;
}

/// The width of \p line set in \p face at \p size pixels.
float line_width(const Face &face, const std::string &line, float size)
{
    float width = 0.f;
    for (size_t i = 0; i < line.size();)
    {
        int         g;
        const auto &font = face.glyph(next_codepoint(line, i), g);
        int         advance, bearing;
        stbtt_GetGlyphHMetrics(&font, g, &advance, &bearing);
        width += advance * stbtt_ScaleForPixelHeight(&font, size);
    }
    return width;
}

/// The coat of \p text set in \p face at \p size pixels, placed at \p anchor by \p align.
/**
    We lay out the text as Dear ImGui does for the overlay. Each line is \p size tall, glyphs advance without
    kerning, and \p align positions the bounding box of all the lines.
*/
PaintCoat text_coat(const Face &face, const std::string &text, float size, float2 anchor, VgCommand::TextAlign align,
                    const float4 &color, const Box2i &clip)
{
    vector<std::string> lines{""};
    for (char c : text)
        if (c == '\n')
            lines.emplace_back();
        else
            lines.back() += c;

    float2 extent{0.f, size * float(lines.size())};
    for (const auto &line : lines) extent.x = std::max(extent.x, line_width(face, line, size));
    const float2 at = aligned_text_pos(anchor, extent, align);

    // glyphs with a slant or a swash extend past their box by a fraction of their size
    const float pad = std::ceil(0.25f * size) + 1.f;
    PaintCoat   coat{Box2i{int2{int(std::floor(at.x - pad)), int(std::floor(at.y - pad))},
                           int2{int(std::ceil(at.x + extent.x + pad)), int(std::ceil(at.y + extent.y + pad))}},
                     {},
                     color};
    coat.box.intersect(clip);
    if (!coat.box.has_volume())
        return coat;
    coat.coverage = Array2Df{coat.box.size(), 0.f};

    vector<unsigned char> bitmap;
    for (size_t l = 0; l < lines.size(); ++l)
    {
        float pen = at.x;
        for (size_t i = 0; i < lines[l].size();)
        {
            int         g;
            const auto &font  = face.glyph(next_codepoint(lines[l], i), g);
            const float scale = stbtt_ScaleForPixelHeight(&font, size);
            int         ascent, descent, gap, advance, bearing;
            stbtt_GetFontVMetrics(&font, &ascent, &descent, &gap);
            stbtt_GetGlyphHMetrics(&font, g, &advance, &bearing);

            // we rasterize at the glyph's subpixel offset to avoid resampling
            const float baseline = at.y + float(l) * size + ascent * scale;
            const float fx = std::floor(pen), fy = std::floor(baseline);
            int         x0, y0, x1, y1;
            stbtt_GetGlyphBitmapBoxSubpixel(&font, g, scale, scale, pen - fx, baseline - fy, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0)
            {
                bitmap.assign(size_t(w) * size_t(h), 0);
                stbtt_MakeGlyphBitmapSubpixel(&font, bitmap.data(), w, h, w, scale, scale, pen - fx, baseline - fy, g);
                const int2 corner = int2{int(fx) + x0, int(fy) + y0} - coat.box.min;
                for (int y = std::max(0, -corner.y); y < h && corner.y + y < coat.box.size().y; ++y)
                    for (int x = std::max(0, -corner.x); x < w && corner.x + x < coat.box.size().x; ++x)
                    {
                        float &c = coat.coverage(corner.x + x, corner.y + y);
                        c        = std::max(c, bitmap[size_t(y) * size_t(w) + size_t(x)] / 255.f);
                    }
            }
            pen += advance * scale;
        }
    }
    return coat;
}

/// An ellipse as a closed polygon with edges about two pixels long.
SubPath ellipse_path(float2 center, float2 radii)
{
    SubPath   sp;
    const int n = std::clamp(int(std::ceil(3.14159265f * std::max(radii.x, radii.y))), 16, 4096);
    for (int k = 0; k < n; ++k)
    {
        const float t = 6.283185307f * float(k) / float(n);
        sp.points.push_back(center + radii * float2{std::cos(t), std::sin(t)});
    }
    sp.closed = true;
    return sp;
}

} // namespace

vector<PaintCoat> rasterize_vg(const vector<VgCommand> &commands, float scale, const Box2i &clip,
                               const FontLookup &fonts)
{
    // NanoVG's state with tev's defaults, as in draw_vector_overlay()
    struct State
    {
        float4               fill{1.f}, stroke{1.f};
        float                stroke_width          = 3.f;
        bool                 stroke_width_relative = false;
        float                font_size             = 20.f;
        bool                 font_size_relative    = false;
        VgCommand::TextAlign align                 = VgCommand::TextAlign_Left | VgCommand::TextAlign_Baseline;
        std::string          face                  = "sans";
    };
    State         state;
    vector<State> stack;

    vector<SubPath> paths;
    SubPath         current;
    auto            flush = [&](bool closed)
    {
        if (current.points.size() >= 2)
        {
            current.closed = closed;
            paths.push_back(std::move(current));
        }
        current = SubPath{};
    };

    scale = std::max(scale, 1e-6f);
    vector<PaintCoat> coats;
    auto              add = [&coats](PaintCoat coat)
    {
        if (coat.box.has_volume() && coat.color.w > 0.f)
            coats.push_back(std::move(coat));
    };

    for (const auto &cmd : commands)
    {
        const float *f = cmd.data.data();
        if (const int expected = VgCommand::num_floats(cmd.type); expected < 0 || int(cmd.data.size()) != expected)
            continue;

        switch (cmd.type)
        {
        case VgCommand::Type::Save: stack.push_back(state); break;
        case VgCommand::Type::Restore:
            if (!stack.empty())
            {
                state = stack.back();
                stack.pop_back();
            }
            break;

        case VgCommand::Type::FillColor: state.fill = float4{f[0], f[1], f[2], f[3]}; break;
        case VgCommand::Type::StrokeColor: state.stroke = float4{f[0], f[1], f[2], f[3]}; break;
        case VgCommand::Type::StrokeWidth:
            state.stroke_width          = f[0];
            state.stroke_width_relative = int(f[1]) == VgCommand::ScaleKind_Relative;
            break;

        case VgCommand::Type::BeginPath:
            paths.clear();
            current = SubPath{};
            break;
        case VgCommand::Type::ClosePath: flush(true); break;
        case VgCommand::Type::MoveTo:
            flush(false);
            current.points.push_back(float2{f[0], f[1]});
            break;
        case VgCommand::Type::LineTo: current.points.push_back(float2{f[0], f[1]}); break;

        case VgCommand::Type::BezierTo:
        case VgCommand::Type::QuadTo:
        {
            const bool   cubic = cmd.type == VgCommand::Type::BezierTo;
            const float2 c1{f[0], f[1]}, c2{f[2], f[3]};
            if (current.points.empty())
                current.points.push_back(c1);
            const float2 from = current.points.back();
            if (cubic)
                flatten_cubic(current.points, from, c1, c2, float2{f[4], f[5]});
            else // the quadratic as a cubic, with control points two thirds of the way from each end to c1
                flatten_cubic(current.points, from, from + (c1 - from) * (2.f / 3.f), c2 + (c1 - c2) * (2.f / 3.f), c2);
        }
        break;

        case VgCommand::Type::Rect:
        {
            flush(false);
            const float2 lo{f[0], f[1]}, hi{f[0] + f[2], f[1] + f[3]};
            paths.push_back({{lo, float2{hi.x, lo.y}, hi, float2{lo.x, hi.y}}, true, true});
        }
        break;

        case VgCommand::Type::Circle:
            flush(false);
            paths.push_back(ellipse_path(float2{f[0], f[1]}, float2{f[2]}));
            break;
        case VgCommand::Type::Ellipse:
            flush(false);
            paths.push_back(ellipse_path(float2{f[0], f[1]}, float2{f[2], f[3]}));
            break;

        case VgCommand::Type::Stroke:
            flush(false);
            if (const float width = state.stroke_width * (state.stroke_width_relative ? scale : 1.f) / scale;
                width > 0.f)
                add(stroke_coat(paths, width, state.stroke, clip));
            break;
        case VgCommand::Type::Fill:
            flush(false);
            add(fill_coat(paths, state.fill, clip));
            break;

        case VgCommand::Type::FontSize:
            state.font_size          = f[0];
            state.font_size_relative = int(f[1]) == VgCommand::ScaleKind_Relative;
            break;
        case VgCommand::Type::TextAlign: state.align = int(f[0]); break;
        case VgCommand::Type::FontFace: state.face = cmd.text; break;

        case VgCommand::Type::Text:
            if (const Face face{fonts ? fonts(state.face) : vector<FontFile>{}}; !face.fonts.empty())
                add(text_coat(face, cmd.text,
                              std::max(1.f, state.font_size * (state.font_size_relative ? scale : 1.f)) / scale,
                              float2{f[0], f[1]}, state.align, state.fill, clip));
            break;

        default: break;
        }
    }
    return coats;
}

int rasterize_annotations(const EditContext &ctx, const vector<int> &which, float scale, const FontLookup &fonts)
{
    const ImagePtr &img = ctx.image;
    if (!can_edit(img) || !img->is_valid_group(img->selected_group))
        return 0;

    // earlier edits to the annotations get an undo entry of their own
    record_annotation_edit(*img);

    const ChannelGroup &group = img->groups[size_t(img->selected_group)];
    vector<int>         channels;
    for (int c = 0; c < group.num_channels; ++c) channels.push_back(group.channels[c]);
    const int           alpha_slot = premultiplying_alpha_slot(*img);

    // an empty selection means "no selection", not "select nothing"
    Box2i clip = img->data_window;
    if (ctx.roi.has_volume())
        clip.intersect(ctx.roi);

    vector<int> sorted = which;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    // Annotation colors are sRGB-encoded display values. The image holds linear values in its own primaries, and
    // a gray group holds a single luminance value.
    const float3x3 from_sRGB = inverse(img->M_to_sRGB);
    const bool     gray      = group_is_gray(group.type);

    vector<PaintCoat>                  coats;
    vector<std::pair<int, Annotation>> laid;
    Box2i                              bounds;
    for (int i : sorted)
    {
        if (i < 0 || i >= int(img->annotations.size()) || !img->annotations[size_t(i)].visible)
            continue;
        bool any = false;
        for (auto &coat : rasterize_vg(to_vg_commands({img->annotations[size_t(i)]}, scale), scale, clip, fonts))
        {
            float3 rgb = mul(from_sRGB, float3{sRGB_to_linear(coat.color.x), sRGB_to_linear(coat.color.y),
                                               sRGB_to_linear(coat.color.z)});
            if (gray)
                rgb = float3{dot(img->luminance_weights, rgb)};
            coat.color = float4{rgb.x, rgb.y, rgb.z, coat.color.w}; // now in the image's own values
            bounds.enclose(coat.box);
            coats.push_back(std::move(coat));
            any = true;
        }
        if (any)
            laid.emplace_back(i, img->annotations[size_t(i)]);
    }
    if (laid.empty())
        return 0;

    const int count = int(laid.size());
    modify_image(
        ctx, count == 1 ? "Rasterize annotation" : "Rasterize annotations",
        [&](Image &image)
        {
            const int2 offset = bounds.min - image.data_window.min;
            write_rect(image, channels, bounds,
                       [&](int y0, int y1, vector<Array2Df> &staging)
                       {
                           for (int y = y0; y < y1; ++y)
                               for (int x = 0; x < bounds.size().x; ++x)
                               {
                                   const int2 p = bounds.min + int2{x, y};
                                   for (size_t k = 0; k < channels.size(); ++k)
                                   {
                                       float v = image.channels[size_t(channels[k])](offset.x + x, offset.y + y);
                                       for (const auto &coat : coats)
                                           if (coat.box.contains(p))
                                               v = shader::brush_sample(shader::BRUSH_PAINT, v, int(k),
                                                                        coat.coverage(p - coat.box.min), coat.color,
                                                                        float(alpha_slot));
                                       staging[k](x, y) = v;
                                   }
                               }
                       });
            for (auto it = laid.rbegin(); it != laid.rend(); ++it)
                image.annotations.erase(image.annotations.begin() + it->first);
            image.annotations_recorded = image.annotations;
        },
        [&](const Image &image, const std::string &name) -> UndoPtr
        {
            // the list without the rasterized annotations, as the op above leaves it
            std::vector<Annotation> after = image.annotations;
            for (auto it = laid.rbegin(); it != laid.rend(); ++it) after.erase(after.begin() + it->first);
            return std::make_unique<AnnotationsUndo>(
                name, image.annotations, std::move(after),
                std::make_unique<ChannelRectsUndo>(image, channels, bounds, name));
        });
    return count;
}
