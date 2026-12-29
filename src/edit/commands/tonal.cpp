//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file tonal.cpp
    \author Wojciech Jarosz

    These edits map each sample to a new value, independent of its position and neighbors.
*/

#include "edit/commands.h"

#include "colorspace.h"
#include "common.h"
#include "edit/edit_ops.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"
#include "shared/edits.h"

#include <hello_imgui/hello_imgui.h>

#include <cmath>

namespace
{

class Invert final : public EditCommand
{
public:
    Invert() : EditCommand({{"Invert", "Negative"}, ICON_MY_INVERT, ImGuiMod_Ctrl | ImGuiKey_I}) {}

    std::optional<PointEdit> point_edit(const EditContext &) const override { return PointEdit{shader::EDIT_INVERT}; }

    void apply(const EditContext &ctx) override { apply_point_edit(ctx, "Invert", *point_edit(ctx)); }
};

class Clamp final : public EditCommand
{
public:
    Clamp() : EditCommand({{"Clamp to [0,1]", "Clip to LDR range"}, ICON_MY_CLAMP}) {}

    std::optional<PointEdit> point_edit(const EditContext &) const override { return PointEdit{shader::EDIT_CLAMP}; }

    void apply(const EditContext &ctx) override { apply_point_edit(ctx, "Clamp to [0,1]", *point_edit(ctx)); }
};

class ExposureGamma final : public EditCommand
{
public:
    ExposureGamma() : EditCommand({{"Exposure/gamma..."}, ICON_MY_EXPOSURE, ImGuiKey_None, true}) {}

    void draw(EditContext &) override
    {
        draw_curve();

        ImGui::SliderFloat("Exposure", &m_exposure, -10.f, 10.f, "%.2f");
        ImGui::Tooltip("Scale every sample by two to this power, which is what a stop of exposure is.");

        ImGui::SliderFloat("Offset", &m_offset, -1.f, 1.f, "%.3f");
        ImGui::Tooltip("Added after the exposure and before the gamma, so it lifts the black point.");

        ImGui::SliderFloat("Gamma", &m_gamma, MIN_GAMMA, 10.f, "%.3f");
        ImGui::Tooltip("The power the result is raised to, mirrored through the origin so that a negative "
                       "sample keeps its sign.");
    }

    /// Draw the curve the three sliders define, a little past [0,1]; the operation itself is unbounded.
    void draw_curve()
    {
        const float scale = std::pow(2.f, m_exposure);
        const float inv_g = 1.f / std::max(MIN_GAMMA, m_gamma);

        float ys[ImGui::ToneCurveSamples];
        for (int i = 0; i < ImGui::ToneCurveSamples; ++i) ys[i] = spow(scale * ImGui::ToneCurveX(i) + m_offset, inv_g);

        if (!ImGui::BeginToneCurvePlot("##Curve"))
            return;

        ImGui::ToneCurve("exposure/gamma", ys, ImVec4(1.f, 1.f, 1.f, 0.85f));

        // mark the mid-gray input
        ImGui::ToneCurveMarkerX("mid", 0.5f, ImVec4(1.f, 1.f, 1.f, 0.25f));

        ImGui::EndToneCurvePlot();
    }

    std::optional<PointEdit> point_edit(const EditContext &) const override
    {
        PointEdit e{shader::EDIT_EXPOSURE_GAMMA};
        e.p0 = float4{std::pow(2.f, m_exposure), m_offset, 1.f / std::max(MIN_GAMMA, m_gamma), 0.f};
        return e;
    }

    void apply(const EditContext &ctx) override { apply_point_edit(ctx, "Exposure/gamma", *point_edit(ctx)); }

private:
    float m_exposure = 0.f, m_offset = 0.f, m_gamma = 1.f;
};

class Fill final : public EditCommand
{
public:
    Fill() : EditCommand({{"Fill..."}, ICON_MY_FILL, ImGuiKey_None, true, "Fill"}) {}

    void draw(EditContext &ctx) override
    {
        ImGui::ColorEdit4("Color", &m_color.x,
                          ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_AlphaBar);

        ImGui::CompactRadioButton("Blend over", &m_mode, Mode_Blend);
        ImGui::Tooltip("The color's alpha is how much of it to lay over what is already there. At 1 it "
                       "covers completely; at 0 it changes nothing. Works on any image, with or without an "
                       "alpha channel of its own.");
        ImGui::SameLine();
        ImGui::CompactRadioButton("Replace", &m_mode, Mode_Replace);
        ImGui::Tooltip("Write the color as given, including its alpha, so the filled region takes on that "
                       "transparency. Needs the image to have an alpha channel for the alpha to land "
                       "anywhere.");

        if (m_mode == Mode_Replace)
            if (auto img = ctx.image; img && img->is_valid_group(img->active_group_index(Target_Primary)))
                if (!group_has_alpha(img->groups[size_t(img->active_group_index(Target_Primary))].type))
                    ImGui::TextWrappedToWidth("This channel group has no alpha, so the color's alpha has nowhere "
                                              "to go. Blend over instead to use it as coverage.");
    }

    std::optional<PointEdit> point_edit(const EditContext &ctx) const override
    {
        const float4 c = m_color;

        // finalize() stores the samples premultiplied whenever alpha means transparency. Both modes must account
        // for this, or the result is off by a factor of alpha.
        const int  alpha_slot    = ctx.image ? premultiplying_alpha_slot(*ctx.image) : -1;
        const bool premultiplied = alpha_slot >= 0;

        // Replace scales the color by its alpha for premultiplied storage and stores the alpha as given. Blend uses
        // source-over, which is the same expression for color and alpha in premultiplied storage.
        if (m_mode == Mode_Replace)
        {
            PointEdit e{shader::EDIT_FILL_REPLACE};
            e.p0 = premultiplied ? float4{c.x * c.w, c.y * c.w, c.z * c.w, c.w} : c;
            return e;
        }
        PointEdit e{shader::EDIT_FILL_BLEND};
        e.p0 = c;
        e.p1 = float4{float(alpha_slot), 0.f, 0.f, 0.f};
        return e;
    }

    void apply(const EditContext &ctx) override { apply_point_edit(ctx, "Fill", *point_edit(ctx)); }

private:
    /// How we interpret the color's alpha.
    using Mode = int;
    enum Mode_ : Mode
    {
        Mode_Blend = 0, ///< Alpha is coverage: composite the color over the pixel
        Mode_Replace    ///< Write the color, alpha included
    };

    float4 m_color{0.f, 0.f, 0.f, 1.f};
    Mode   m_mode = Mode_Blend;
};

} // namespace

void add_tonal_commands(std::vector<EditCommandPtr> &out)
{
    out.push_back(std::make_unique<Invert>());
    out.push_back(std::make_unique<Clamp>());
    out.push_back(std::make_unique<ExposureGamma>());
    out.push_back(std::make_unique<Fill>());
}
