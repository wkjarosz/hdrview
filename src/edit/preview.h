//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "edit/command.h"
#include "fwd.h"

#include <memory>
#include <optional>
#include <variant>

/// What an edit dialog's preview has the viewport show of the image it would edit.
/**
    The image shader applies it to the image's samples as they are drawn; see edit_preview() in
    assets/shaders/image-shader.sglsl. We build one with make_edit_preview() for a command's dialog, or with
    make_gradient_preview(), make_brush_preview() or make_line_preview() for a tool.
*/
struct EditPreview
{
    using Edit = std::variant<PointEdit, EnvmapRemap, IrradianceEdit, ShiftEdit, BumpEdit, GradientEdit, BrushEdit,
                              LineEdit>;

    Edit   edit;          ///< A point-wise edit (EDIT_NONE for none), or one the shader applies in its place
    int4   slots{-1};     ///< For each shader slot, which of the subject's channels it shows, or -1 for none
    bool   color = false; ///< Whether the group shown is one a color op reaches
    float4 rect{0.f};     ///< The subject's rectangle in the shown textures' uv: min, then max

    std::optional<float3x3> M_to_sRGB; ///< What the image shows its samples through once the edit retags them
    /// Whether this is a tool's cursor, which moves with the mouse and leaves the pixel readouts visible.
    bool                       cursor = false;
    EditCommand               *command = nullptr; ///< The command previewed, which a drag may modify
    std::weak_ptr<const Image> image;             ///< The image previewed, which the preview shows over alone

    /// The display window of a remap's or an irradiance map's result, which the view shows instead of the image.
    std::optional<Box2i> window() const;
};

/// The preview of \p cmd as applying it in \p ctx would change its image, or none for a command that has none.
/**
    A point-wise edit, a shift or a bump map covers what applying it would: within the subject's rectangle, the
    subject's channels among those the shader shows, or for a color op or a bump map the shown group, if the subject
    includes it.
*/
std::optional<EditPreview> make_edit_preview(EditCommand &cmd, const EditContext &ctx);

/// The preview of \p gradient over the shown group of \p ctx's image, within its selection.
/**
    The preview has no command; the gradient tool shows it during a drag.
*/
EditPreview make_gradient_preview(const EditContext &ctx, GradientEdit gradient);

/// The preview of one stamp of \p brush over the shown group of \p ctx's image, within its selection.
EditPreview make_brush_preview(const EditContext &ctx, BrushEdit brush);

/// The preview of \p line over the shown group of \p ctx's image, within its selection.
EditPreview make_line_preview(const EditContext &ctx, LineEdit line);

/// A preview's edit as the image shader's edit_ uniforms hold it: one op, and the slots edits.h lists for it.
struct ShaderEdit
{
    int      op = 0; ///< An EDIT_ op, or EDIT_NONE
    float4   p0{0.f}, p1{0.f};
    float4x4 m0{la::identity}, m1{la::identity};
    int4     i0{0}; ///< The op's integer parameters, for an op that has any
};

/// The edit the image shader dispatches on for \p preview, with the edit's parameters packed in.
ShaderEdit shader_edit(const EditPreview &preview);
