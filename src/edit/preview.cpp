//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/preview.h"

#include "edit/edit_ops.h"
#include "edit/subject.h"
#include "image.h"
#include "shared/edits.h"
#include "shared/envmap.h"

#include <algorithm>

namespace
{
/// Set the slots or the color flag of \p p, and its rectangle, to cover the subject within the shown group.
void cover_subject(EditPreview &p, const EditContext &ctx)
{
    // What applying would cover of the group the viewport shows: for a per-sample op or a shift (whose op is
    // EDIT_NONE), the subject's channels among those bound to the shader's slots; for a color op or a bump map, which
    // writes whole color groups, the group, if the subject includes it. Within the subject's rectangle, either way.
    const Image &img             = *ctx.image;
    const int    shown           = img.active_group_index(Target_Primary);
    const auto [subject, bounds] = resolve_subject(ctx.image, ctx.subject, ctx.roi);
    const auto *point            = std::get_if<PointEdit>(&p.edit);
    if (!std::holds_alternative<BumpEdit>(p.edit) && !(point && point->op >= shader::EDIT_FIRST_COLOR))
    {
        const int4 slots = img.shader_slots(Target_Primary);
        for (int k = 0; k < 4; ++k)
            if (slots[k] >= 0)
                if (auto it = std::find(subject.begin(), subject.end(), img.groups[shown].channels[slots[k]]);
                    it != subject.end())
                    p.slots[k] = int(it - subject.begin());
    }
    else
    {
        const auto groups = subject_color_groups(img, ctx.subject).first;
        p.color           = std::find(groups.begin(), groups.end(), shown) != groups.end();
    }

    // the rectangle in the uv the channel textures span
    const float2 size = float2(img.data_window.size());
    const float2 lo   = float2(bounds.min - img.data_window.min) / size,
                 hi   = float2(bounds.max - img.data_window.min) / size;
    p.rect            = float4{lo.x, lo.y, hi.x, hi.y};
}
} // namespace

std::optional<EditPreview> make_edit_preview(EditCommand &cmd, const EditContext &ctx)
{
    if (!ctx.image)
        return std::nullopt;

    EditPreview p;
    p.command = &cmd;
    p.image   = ctx.image;
    if (const auto remap = cmd.remap_preview(ctx))
        p.edit = *remap;
    else if (const auto irradiance = cmd.irradiance_preview(ctx))
        p.edit = *irradiance;
    else if (const auto shift = cmd.shift_preview(ctx))
        p.edit = *shift;
    else if (const auto bump = cmd.bump_preview(ctx))
        p.edit = *bump;
    else if (const auto point = cmd.point_edit(ctx))
        p.edit = *point;
    else
        return std::nullopt;
    p.M_to_sRGB = cmd.M_to_sRGB_after(ctx);

    cover_subject(p, ctx);
    return p;
}

std::optional<Box2i> EditPreview::window() const
{
    const auto img = image.lock();
    if (!img)
        return std::nullopt;
    // the result keeps the data window's corner, as resample_image_async() leaves it
    const int2 corner = img->data_window.min;
    if (const auto *remap = std::get_if<EnvmapRemap>(&edit))
        return Box2i{corner, corner + remap->size};
    if (const auto *irradiance = std::get_if<IrradianceEdit>(&edit))
        return Box2i{corner, corner + irradiance->size};
    return std::nullopt;
}

namespace
{
/// A preview of \p edit over the shown group of \p ctx's image, within its selection.
EditPreview over_shown_group(const EditPreview::Edit &edit, const EditContext &ctx)
{
    EditPreview p;
    p.edit                       = edit;
    p.image                      = ctx.image;
    EditContext shown            = ctx;
    shown.subject.scope          = EditSubject::Scope_CurrentGroup;
    shown.subject.selection_only = true;
    cover_subject(p, shown);
    return p;
}
} // namespace

// the shader measures gradients, lines and brushes in texture pixels, so we subtract the data window's corner

EditPreview make_gradient_preview(const EditContext &ctx, GradientEdit gradient)
{
    const float2 corner{ctx.image->data_window.min};
    gradient.start -= corner;
    gradient.end -= corner;
    return over_shown_group(gradient, ctx);
}

EditPreview make_line_preview(const EditContext &ctx, LineEdit line)
{
    const float2 corner{ctx.image->data_window.min};
    line.start -= corner;
    line.end -= corner;
    return over_shown_group(line, ctx);
}

EditPreview make_brush_preview(const EditContext &ctx, BrushEdit brush)
{
    brush.center -= float2{ctx.image->data_window.min};
    EditPreview p = over_shown_group(brush, ctx);
    p.cursor      = true;
    return p;
}

namespace
{
/// \p M in the upper left of a 4x4 matrix, as the shader's mat4 uniforms take a mat3.
float4x4 padded(const float3x3 &M) { return float4x4{{M[0], 0.f}, {M[1], 0.f}, {M[2], 0.f}, {0.f, 0.f, 0.f, 1.f}}; }

ShaderEdit packed(const PointEdit &e) { return ShaderEdit{e.op, e.p0, e.p1, padded(e.m0), padded(e.m1)}; }

ShaderEdit packed(const EnvmapRemap &r)
{
    // what spreads the supersampling set, worked out once here rather than at every pixel in the shader
    const float spread = r.sampling == shader::ENVMAP_SAMPLE_SUPERSAMPLE
                             ? shader::envmap_gaussian_scale(r.quality, std::max(r.sigma, 0.f))
                             : 0.f;
    ShaderEdit  s;
    s.op = shader::EDIT_REMAP;
    s.p0 = float4{float2(r.size), spread, 0.f};
    s.m0 = padded(r.rotation);
    s.i0 = int4{r.src, r.dst, r.sampling, r.quality};
    return s;
}

ShaderEdit packed(const IrradianceEdit &e)
{
    const auto &c = e.coefficients;
    ShaderEdit  s;
    s.op = shader::EDIT_IRRADIANCE;
    s.m0 = float4x4{c[0], c[1], c[2], c[3]};
    s.m1 = float4x4{c[4], c[5], c[6], c[7]};
    s.p0 = c[8];
    s.p1 = float4{float2(e.size), 0.f, 0.f};
    s.i0 = int4{e.mapping, e.shown, 0, 0};
    return s;
}

ShaderEdit packed(const ShiftEdit &e)
{
    ShaderEdit s;
    s.op = shader::EDIT_SHIFT;
    s.p0 = float4{e.offset, 0.f, 0.f};
    s.i0 = int4{e.sampler, e.borders.x, e.borders.y, 0};
    return s;
}

ShaderEdit packed(const BumpEdit &e)
{
    ShaderEdit s;
    s.op = shader::EDIT_BUMP_NORMAL;
    s.p0 = float4{e.scale, 0.f, 0.f};
    s.i0 = int4{e.borders, 0, 0};
    return s;
}

ShaderEdit packed(const GradientEdit &g)
{
    ShaderEdit s;
    s.op = shader::EDIT_GRADIENT;
    s.p0 = float4{g.start.x, g.start.y, g.end.x, g.end.y};
    s.p1 = float4{float(g.alpha_slot), g.opacity, 0.f, 0.f};
    s.m0 = float4x4{g.from, g.to, float4{0.f}, float4{0.f}};
    s.i0 = int4{g.type, g.clamped, g.smooth, 0};
    return s;
}

ShaderEdit packed(const BrushEdit &b)
{
    ShaderEdit s;
    s.op = shader::EDIT_BRUSH;
    s.p0 = float4{b.center.x, b.center.y, b.size, b.hardness};
    s.p1 = float4{float(b.alpha_slot), b.opacity, b.roundness, b.angle};
    s.m0 = float4x4{b.color, float4{0.f}, float4{0.f}, float4{0.f}};
    s.i0 = int4{b.mode, b.clone_offset.x, b.clone_offset.y, 0};
    return s;
}

ShaderEdit packed(const LineEdit &l)
{
    ShaderEdit s;
    s.op = shader::EDIT_LINE;
    s.p0 = float4{l.start.x, l.start.y, l.end.x, l.end.y};
    s.p1 = float4{float(l.alpha_slot), l.stroke, l.width, l.roundness};
    s.m0 = float4x4{l.color, l.stroke_color, float4{0.f}, float4{0.f}};
    return s;
}
} // namespace

ShaderEdit shader_edit(const EditPreview &preview)
{
    return std::visit([](const auto &e) { return packed(e); }, preview.edit);
}
