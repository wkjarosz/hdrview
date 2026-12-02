//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/undo.h"

#include "image.h"

#include <algorithm>
#include <cctype>

ChannelRectsUndo::ChannelRectsUndo(const Image &img, std::vector<int> channels, const Box2i &bounds,
                                   std::string name) : m_name(std::move(name)), m_channels(std::move(channels))
{
    // boxes here are half-open, so clipping to nothing collapses a dimension to zero extent
    Box2i clipped = bounds;
    clipped.intersect(img.data_window);
    const int2 extent = clipped.size();
    if (extent.x <= 0 || extent.y <= 0)
        return;

    // channels are indexed from their own top-left corner, not from the image's origin
    const int2 offset = clipped.min - img.data_window.min;

    Rect rect{Box2i{offset, offset + extent}, {}};
    rect.pixels.reserve(m_channels.size());
    for (int c : m_channels)
    {
        const Channel &channel = img.channels[size_t(c)];

        Array2Df saved{extent};
        for (int y = 0; y < extent.y; ++y)
            for (int x = 0; x < extent.x; ++x) saved(x, y) = channel(offset.x + x, offset.y + y);

        rect.pixels.push_back(std::move(saved));
    }
    m_rects.push_back(std::move(rect));
}

void ChannelRectsUndo::swap(Image &img)
{
    for (Rect &rect : m_rects)
    {
        const int2 extent = rect.box.size();
        for (size_t i = 0; i < m_channels.size(); ++i)
        {
            Channel &channel = img.channels[size_t(m_channels[i])];

            // we save the current pixels before overwriting them, so this entry then stores the reverse edit
            Array2Df displaced{extent};
            for (int y = 0; y < extent.y; ++y)
                for (int x = 0; x < extent.x; ++x) displaced(x, y) = channel(rect.box.min.x + x, rect.box.min.y + y);

            channel.upload_tile(rect.box, rect.pixels[i].data());
            rect.pixels[i] = std::move(displaced);
        }
    }

    // statistics and histograms are cached against this; see Image::content_version
    ++img.content_version;
}

size_t ChannelRectsUndo::memory_usage() const
{
    size_t total = 0;
    for (const auto &r : m_rects)
        for (const auto &p : r.pixels) total += size_t(p.num_elements()) * sizeof(float);
    return total;
}

ColorMetadata ColorMetadata::of(const Image &img)
{
    return {img.chromaticities,    img.adopted_neutral,
            img.M_RGB_to_XYZ,      img.M_XYZ_to_RGB,
            img.M_to_sRGB,         img.luminance_weights,
            img.adaptation_method, img.color_space,
            img.white_point,       img.metadata.value<std::string>("color profile", "")};
}

void ColorMetadata::apply_to(Image &img) const
{
    img.chromaticities    = chromaticities;
    img.adopted_neutral   = adopted_neutral;
    img.M_RGB_to_XYZ      = RGB_to_XYZ;
    img.M_XYZ_to_RGB      = XYZ_to_RGB;
    img.M_to_sRGB         = to_sRGB;
    img.luminance_weights = luminance_weights;
    img.adaptation_method = adaptation_method;
    img.color_space       = color_space;
    img.white_point       = white_point;
    // an image whose profile was never named has no entry, not an empty one, so the panel falls back
    if (color_profile.empty())
        img.metadata.erase("color profile");
    else
        img.metadata["color profile"] = color_profile;
}

bool ColorMetadata::operator==(const ColorMetadata &o) const
{
    return chromaticities == o.chromaticities && adopted_neutral == o.adopted_neutral && RGB_to_XYZ == o.RGB_to_XYZ &&
           XYZ_to_RGB == o.XYZ_to_RGB && to_sRGB == o.to_sRGB && luminance_weights == o.luminance_weights &&
           adaptation_method == o.adaptation_method && color_space == o.color_space && white_point == o.white_point &&
           color_profile == o.color_profile;
}

ColorMetadataUndo::ColorMetadataUndo(const Image &img, std::vector<int> channels, const Box2i &bounds,
                                     std::string name) :
    m_pixels(img, std::move(channels), bounds, std::move(name)), m_metadata(ColorMetadata::of(img))
{
}

void ColorMetadataUndo::swap(Image &img)
{
    m_pixels.undo(img); // swaps, whichever direction this is
    ColorMetadata current = ColorMetadata::of(img);
    m_metadata.apply_to(img);
    m_metadata = std::move(current);
}

void ColorMetadataEdit::begin(const Image &img)
{
    // an edit left unfinished on another image is that image's, and ends with it
    if (m_image != &img)
        m_edit_start.reset();
    m_image       = &img;
    m_frame_start = ColorMetadata::of(img);
}

void ColorMetadataEdit::end(Image &img, bool editing)
{
    if (m_image != &img)
        return;
    const ColorMetadata now = ColorMetadata::of(img);
    if (!m_edit_start && now != m_frame_start)
        m_edit_start = m_frame_start;
    if (!m_edit_start || editing)
        return;

    // a drag that ends where it began changes nothing to undo
    if (now != *m_edit_start)
        img.history.add(std::make_unique<LambdaUndo>(
            "Color space", [before = *m_edit_start](Image &i) { before.apply_to(i); },
            [after = now](Image &i) { after.apply_to(i); }));
    m_edit_start.reset();
}

void AnnotationsUndo::undo(Image &img)
{
    if (m_pixels)
        m_pixels->undo(img);
    img.annotations = img.annotations_recorded.emplace(m_before);
}

void AnnotationsUndo::redo(Image &img)
{
    if (m_pixels)
        m_pixels->redo(img);
    img.annotations = img.annotations_recorded.emplace(m_after);
}

size_t AnnotationsUndo::memory_usage() const
{
    size_t total = m_pixels ? m_pixels->memory_usage() : 0;
    for (const auto *list : {&m_before, &m_after})
        for (const auto &a : *list) total += sizeof(Annotation) + a.points.size() * sizeof(float2) + a.text.size();
    return total;
}

/// The undo name for the edit that changed the annotations from \p before to \p after.
static std::string describe_annotation_edit(const std::vector<Annotation> &before,
                                            const std::vector<Annotation> &after)
{
    if (after.size() != before.size())
        return after.size() > before.size() ? "Add annotation" : "Delete annotation";
    if (std::is_permutation(before.begin(), before.end(), after.begin()))
        return "Reorder annotations";

    const int changed = changed_annotation(before, after);
    if (changed < 0)
        return "Edit annotations";
    const Annotation &was = before[size_t(changed)], &is = after[size_t(changed)];
    if (was.shape != is.shape)
        return "Convert annotation to path";
    // the shape's display name, lowercased for use mid-phrase
    std::string shape = annotation_shape_name(is.shape);
    shape[0]          = char(std::tolower(static_cast<unsigned char>(shape[0])));
    return "Edit " + shape;
}

int changed_annotation(const std::vector<Annotation> &before, const std::vector<Annotation> &after)
{
    // an addition: the first index where the lists differ, if they match after it
    if (after.size() == before.size() + 1)
    {
        size_t i = 0;
        while (i < before.size() && after[i] == before[i]) ++i;
        return std::equal(before.begin() + i, before.end(), after.begin() + i + 1) ? int(i) : -1;
    }
    if (after.size() != before.size())
        return -1;
    int changed = -1;
    for (size_t i = 0; i < after.size(); ++i)
        if (after[i] != before[i])
        {
            if (changed >= 0)
                return -1;
            changed = int(i);
        }
    return changed;
}

bool record_annotation_edit(Image &img, const std::string &name)
{
    if (!img.annotations_recorded)
    {
        img.annotations_recorded = img.annotations;
        return false;
    }
    if (*img.annotations_recorded == img.annotations)
        return false;
    img.history.add(std::make_unique<AnnotationsUndo>(
        name.empty() ? describe_annotation_edit(*img.annotations_recorded, img.annotations) : name,
        *img.annotations_recorded, img.annotations));
    img.annotations_recorded = img.annotations;
    return true;
}

bool CommandHistory::is_modified() const
{
    if (m_saved_state < 0 || m_saved_state > size())
        return true;
    for (int i = std::min(m_saved_state, m_current_state); i < std::max(m_saved_state, m_current_state); ++i)
        if (m_entries[size_t(i)]->changes_pixels())
            return true;
    return false;
}

void CommandHistory::add(UndoPtr entry)
{
    // anything that had been undone is unreachable once a new edit lands on top of it
    const bool discarded_saved_state = m_saved_state > m_current_state;
    m_entries.resize(size_t(m_current_state));

    m_entries.push_back(std::move(entry));
    ++m_current_state;

    // the state the image last agreed with its file at can no longer be returned to
    if (discarded_saved_state)
        m_saved_state = -1;

    trim();
}

bool CommandHistory::undo(Image &img)
{
    if (!has_undo())
        return false;

    m_entries[size_t(--m_current_state)]->undo(img);
    return true;
}

bool CommandHistory::redo(Image &img)
{
    if (!has_redo())
        return false;

    m_entries[size_t(m_current_state++)]->redo(img);
    return true;
}

size_t CommandHistory::memory_usage() const
{
    size_t total = 0;
    for (const auto &e : m_entries) total += e->memory_usage();
    return total;
}

void CommandHistory::trim()
{
    // only entries behind the cursor are droppable: those ahead of it are what redo would apply.
    // Dropping stops at the cursor even if that leaves the history over budget.
    size_t total   = memory_usage();
    int    dropped = 0;
    while (total > k_max_memory && dropped < m_current_state - 1)
    {
        total -= m_entries.front()->memory_usage();
        m_entries.erase(m_entries.begin());
        ++dropped;
    }

    if (dropped == 0)
        return;

    m_current_state -= dropped;
    // a save point among the dropped entries can never be reached again, so the image counts as modified
    // from here on
    m_saved_state = m_saved_state >= dropped ? m_saved_state - dropped : -1;
}

StructureUndo::StructureUndo(const Image &img, std::string name) :
    m_name(std::move(name)), m_data_window(img.data_window), m_display_window(img.display_window),
    m_selected_group(img.selected_group), m_reference_group(img.reference_group)
{
    // Channel is not copyable, its deleted copy being what stops a texture and a statistics task from
    // being duplicated, so the samples are copied into fresh channels
    m_channels.reserve(img.channels.size());
    for (const auto &c : img.channels)
    {
        Channel copy{c.name, c.size()};
        copy.bits_per_sample = c.bits_per_sample;
        copy.ungrouped       = c.ungrouped;
        copy.selected        = c.selected;
        std::copy(c.data(), c.data() + c.num_elements(), copy.data());
        m_channels.push_back(std::move(copy));
    }
}

StructureUndo::~StructureUndo() = default;

void StructureUndo::swap(Image &img)
{
    std::swap(m_channels, img.channels);
    std::swap(m_data_window, img.data_window);
    std::swap(m_display_window, img.display_window);
    // the groups are built from the channel list alone, so an index into the groups one list builds still names
    // the same group once that list is back
    std::swap(m_selected_group, img.selected_group);
    std::swap(m_reference_group, img.reference_group);

    // the channels that just arrived may be a different size, or carry no texture, so each is rebuilt
    // from its samples on the next draw
    for (auto &c : img.channels)
    {
        c.texture_is_dirty = true;
        c.mipmap_is_dirty  = true;
    }

    // the layers, groups and tree are built from the channel names, which just changed wholesale
    img.rebuild_layers();

    ++img.content_version;
}

size_t StructureUndo::memory_usage() const
{
    size_t total = 0;
    for (const auto &c : m_channels) total += size_t(c.num_elements()) * sizeof(float);
    return total;
}

UndoPtr structure_undo(const Image &img, const std::string &name) { return std::make_unique<StructureUndo>(img, name); }

UndoFactory reversible(std::function<void(Image &)> forward, std::function<void(Image &)> backward)
{
    return [forward = std::move(forward), backward = std::move(backward)](const Image &,
                                                                          const std::string &name) -> UndoPtr
    { return std::make_unique<LambdaUndo>(name, backward, forward); };
}
