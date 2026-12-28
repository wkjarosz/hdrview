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

/// An edit that the viewport previews over the image it would change.
/**
    The image shader applies the edit to the samples as it draws them (edit_preview() in
    assets/shaders/image-shader.sglsl). We build a preview with make_edit_preview() for a command's dialog, and
    with make_gradient_preview(), make_brush_preview() or make_line_preview() for a tool.
*/
struct EditPreview
{
    using Edit = std::variant<PointEdit, EnvmapRemap, IrradianceEdit, ShiftEdit, BumpEdit, GradientEdit, BrushEdit,
                              LineEdit>;

    Edit   edit;          ///< The edit, or a PointEdit with EDIT_NONE for none
    int4   slots{-1};     ///< For each shader slot, which of the subject's channels it shows, or -1 for none
    bool   color = false; ///< Whether a color op would change the group shown
    float4 rect{0.f};     ///< The subject's rectangle in the shown textures' uv: min, then max

    std::optional<float3x3> M_to_sRGB; ///< The image's matrix to sRGB after the edit, if the edit changes it
    /// Whether this is a tool's cursor, which moves with the mouse; the pixel readouts stay visible under it.
    bool                       cursor = false;
    EditCommand               *command = nullptr; ///< The command, whose settings a drag may change; null for a tool
    std::weak_ptr<const Image> image;             ///< The image the edit would change, the only one it is shown over

    /// The display window of a remap's or an irradiance map's result, which the view shows instead of the image.
    std::optional<Box2i> window() const;
};

/// The preview of \p cmd in \p ctx, or none if \p cmd has no preview.
/**
    The preview covers what applying the command would change: within the subject's rectangle, the subject's
    channels among those the shader shows, or, for a color op or a bump map, the shown group if the subject
    includes it.
*/
std::optional<EditPreview> make_edit_preview(EditCommand &cmd, const EditContext &ctx);

/// The preview of \p gradient over the shown group of \p ctx's image, within its selection.
EditPreview make_gradient_preview(const EditContext &ctx, GradientEdit gradient);

/// The preview of one stamp of \p brush over the shown group of \p ctx's image, within its selection.
EditPreview make_brush_preview(const EditContext &ctx, BrushEdit brush);

/// The preview of \p line over the shown group of \p ctx's image, within its selection.
EditPreview make_line_preview(const EditContext &ctx, LineEdit line);

/// A preview's edit packed into the image shader's edit_ uniforms, as src/shared/edits.h lists them for each op.
struct ShaderEdit
{
    int      op = 0; ///< An EDIT_ op, or EDIT_NONE
    float4   p0{0.f}, p1{0.f};
    float4x4 m0{la::identity}, m1{la::identity};
    int4     i0{0}; ///< The op's integer parameters, for an op that has any
};

/// The edit the image shader dispatches on for \p preview, with the edit's parameters packed in.
ShaderEdit shader_edit(const EditPreview &preview);
