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

/// What an edit dialog's preview has the viewport show of the image it would edit.
/**
    The image shader applies it to the image's samples as they are drawn; see edit_preview() in
    assets/shaders/image-shader.sglsl. Built by make_edit_preview(), so that it covers what applying the command would.
*/
struct EditPreview
{
    PointEdit edit;          ///< A point-wise edit, or EDIT_NONE
    int4      slots{-1};     ///< For each shader slot, which of the subject's channels it shows, or -1 for none
    bool      color = false; ///< Whether the group shown is one a color op reaches
    float4    rect{0.f};     ///< The subject's rectangle in the shown textures' uv: min, then max

    std::optional<float3x3>       M_to_sRGB; ///< What the image shows its samples through once the edit retags them
    std::optional<EnvmapRemap>    remap;     ///< A remap of the whole image, in place of a point-wise edit
    std::optional<ShiftEdit>      shift;     ///< A shift of the subject's channels, in place of a point-wise edit
    /// A bump map's normals in place of the shown group, if the subject has it
    std::optional<BumpEdit>       bump;
    std::optional<IrradianceEdit> irradiance; ///< An irradiance map of the whole image, in place of a point-wise edit
    std::optional<GradientEdit>   gradient;   ///< A gradient over the shown group, in place of a point-wise edit
    std::optional<BrushEdit>      brush;      ///< A brush's stamp over the shown group, in place of a point-wise edit
    std::optional<LineEdit>       line;       ///< A line over the shown group, in place of a point-wise edit
    /// Whether this is a tool's cursor, which comes and goes with the mouse and leaves the pixel readouts up.
    bool                          cursor = false;
    std::optional<Box2i>          window; ///< The display window of the image shown in place of this one, if reshaped
    EditCommand                  *command = nullptr; ///< The command previewed, which a drag over the preview may steer
    std::weak_ptr<const Image>    image;             ///< The image previewed, which the preview shows over alone
};

/// The preview of \p cmd as applying it in \p ctx would change its image, or none for a command that has none.
/**
    A point-wise edit, a shift or a bump map covers what applying it would: within the subject's rectangle, the
    subject's channels among those the shader shows, or for a color op or a bump map the shown group, if the subject
    includes it.
*/
std::optional<EditPreview> make_edit_preview(EditCommand &cmd, const EditContext &ctx);

/// The preview of \p gradient laid over the group \p ctx's image shows, within its selection.
/**
    No command stands behind it: the gradient tool shows one while it is dragged.
*/
EditPreview make_gradient_preview(const EditContext &ctx, const GradientEdit &gradient);

/// The preview of one stamp of \p brush over the group \p ctx's image shows, within its selection.
EditPreview make_brush_preview(const EditContext &ctx, const BrushEdit &brush);

/// The preview of \p line laid over the group \p ctx's image shows, within its selection.
EditPreview make_line_preview(const EditContext &ctx, const LineEdit &line);

/// A preview's edit as the image shader's edit_ uniforms hold it: one op, and the slots edits.h lists for it.
struct ShaderEdit
{
    int      op = 0; ///< An EDIT_ op, or EDIT_NONE
    float4   p0{0.f}, p1{0.f};
    float4x4 m0{la::identity}, m1{la::identity};
    int4     i0{0}; ///< The op's integer parameters, for an op that has any
};

/// The edit the image shader dispatches on for \p preview, with a shift, bump map, remap or irradiance map packed in.
ShaderEdit shader_edit(const EditPreview &preview);
