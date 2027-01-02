//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file mipmap.cpp
    \author Wojciech Jarosz

    This command builds a mip pyramid from an image.
*/

#include "edit/commands.h"

#include "edit/filters.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
/// Shrink the image level by level, adding each level as a separate Image.
/**
    We use separate Images because all channels of one Image share a data window. This is unrelated to OpenEXR's
    mip levels, which we do not read.
*/
class GenerateMipmaps final : public EditCommand
{
public:
    GenerateMipmaps() :
        EditCommand({{"Generate mipmaps...", "Build a mip pyramid", "Halve repeatedly"},
                     ICON_MY_CHANNEL_GROUP,
                     ImGuiKey_None,
                     true,
                     "Generate"})
    {
        // builds the pyramid from the whole image, so the subject does not apply
        m_info.draws_subject_selector = false;
    }

    bool enabled(const EditContext &ctx) const override
    {
        auto img = ctx.image;
        return img && la::maxelem(img->size()) > 1;
    }

    void on_open(EditContext &ctx) override
    {
        // the whole chain by default, clamped to this image's level count
        if (auto img = ctx.image)
            m_levels = std::min(m_levels, int(mip_level_sizes(img->size(), m_per_octave).size()));
    }

    void draw(EditContext &ctx) override
    {
        auto img = ctx.image;
        if (!img)
            return;

        if (ImGui::BeginCombo("Filter", mip_filter_name(m_filter)))
        {
            for (int i = 0; i < MipFilter_COUNT; ++i)
                if (ImGui::Selectable(mip_filter_name(i), m_filter == i))
                    m_filter = i;
            ImGui::EndCombo();
        }
        ImGui::OptionsTooltip(
            "How we compute each level from the one before.",
            {{"Box", "average the samples that each new one covers"},
             {"Mitchell", "use a sharper cubic filter"},
             {"Gaussian", "blur by the width set below, as if we filtered the original image directly"}});

        if (m_filter == MipFilter_Gaussian)
        {
            ImGui::SliderFloat("Sigma", &m_sigma, 0.2f, 1.5f, "%.2f px");
            ImGui::Tooltip("Set the width of the Gaussian, in each level's pixels. Larger values blur more and alias "
                           "less.");
            // the range applies to dragging; we keep a larger typed value, but not a negative one
            m_sigma = std::max(m_sigma, 0.f);
        }

        const int per_octave = m_per_octave;
        ImGui::SliderInt("Levels per octave", &m_per_octave, 1, 4);
        ImGui::Tooltip("Set how many levels to make for each halving of the size. One halves the image each level; "
                       "two shrinks it by the square root of two, so every other level is half the resolution.");
        m_per_octave = std::clamp(m_per_octave, 1, 4);

        const auto sizes = mip_level_sizes(img->size(), m_per_octave);
        const int  most  = int(sizes.size());
        // keep the same depth in octaves by scaling the level count with the levels per octave
        if (m_per_octave != per_octave)
            m_levels = (m_levels * m_per_octave + per_octave - 1) / per_octave;

        ImGui::SliderInt("Levels", &m_levels, 1, most);
        ImGui::Tooltip("How many levels to make. Each is a separate image, so they can be compared, "
                       "inspected and saved like any other.");
        m_levels = std::clamp(m_levels, 1, most);

        // list the first sizes, since the count alone does not show how small the levels get
        for (int i = 0; i < m_levels && i < 4; ++i)
            ImGui::TextDisabled("mip %d: %d x %d", i + 1, sizes[i].x, sizes[i].y);
        if (m_levels > 4)
            ImGui::TextDisabled("... down to mip %d: %d x %d", m_levels, sizes[m_levels - 1].x, sizes[m_levels - 1].y);
    }

    void apply(const EditContext &ctx) override
    {
        auto img = ctx.image;
        if (!img)
            return;

        const auto sizes = mip_level_sizes(img->size(), m_per_octave);
        const int  want  = std::clamp(m_levels, 1, int(sizes.size()));

        // we shrink each level from the one before, not from the original, and track a Gaussian's accumulated blur
        // along the chain, starting at none for the image
        ImagePtr previous = img;
        float    blurred  = 0.f;
        for (int level = 1; level <= want; ++level)
        {
            const int2 size = sizes[size_t(level - 1)];
            auto       next = previous->duplicate();
            if (!next)
                return;

            for (auto &channel : next->channels)
            {
                const Array2Df out = mip_level(channel, size, m_filter, m_sigma, blurred);
                channel.resize(size);
                std::copy(out.data(), out.data() + out.num_elements(), channel.data());
                channel.texture_is_dirty = true;
            }
            next->data_window    = Box2i{next->data_window.min, next->data_window.min + size};
            next->display_window = next->data_window;
            next->rebuild_layers();

            ctx.add_image(next, fmt::format("mip {}", level));
            previous = next;
            blurred  = m_sigma;
        }
    }

private:
    int   m_levels     = 32; ///< Clamped to the image's level count when the dialog opens
    int   m_per_octave = 1;
    int   m_filter     = MipFilter_Mitchell;
    float m_sigma      = 0.5f; ///< The Gaussian's standard deviation, in each level's own samples
};

} // namespace

void add_mipmap_commands(std::vector<EditCommandPtr> &out) { out.push_back(std::make_unique<GenerateMipmaps>()); }
