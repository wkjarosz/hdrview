//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file channels.cpp
    \author Wojciech Jarosz

    These edits change which channels an image has and how they are grouped. They ignore the subject and act on
    the channels of target_groups().
*/

#include "edit/commands.h"

#include "edit/edit_ops.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include <algorithm>
#include <vector>

namespace
{

/// Every channel of \p img in the layer \p layer that ungrouping marked.
/**
    We return only marked channels, not every channel that stands alone: a channel whose name never formed a group
    has no flag to clear, and an undo would then set one.
*/
std::vector<int> ungrouped_in_layer(const ImagePtr &img, const std::string &layer)
{
    std::vector<int> out;
    if (!img)
        return out;

    for (size_t c = 0; c < img->channels.size(); ++c)
        if (img->channels[c].ungrouped && Channel::head(img->channels[c].name) == layer)
            out.push_back(int(c));

    return out;
}

/// The channels of \p group, or empty when that is not a group of \p img.
std::vector<int> group_channels(const ImagePtr &img, int group)
{
    if (!img || !img->is_valid_group(group))
        return {};
    return img->groups[size_t(group)].channel_indices();
}

/// The channels of every target group.
std::vector<int> target_channels(const EditContext &ctx)
{
    std::vector<int> out;
    for (int g : ctx.target_groups)
        for (int c : group_channels(ctx.image, g)) out.push_back(c);
    return out;
}

/// A channel of the group the viewport shows, to show again after a rebuild, or -1 if it shows none.
/**
    We need it whether or not the edit changes that group, since the rebuild renumbers every group; see
    select_channels_group().
*/
int shown_channel(const ImagePtr &img)
{
    const std::vector<int> showing = group_channels(img, img->selected_group);
    return showing.empty() ? -1 : showing.front();
}

/// The layer of \p group, the prefix its channel names share.
std::string layer_of(const ImagePtr &img, int group)
{
    const std::vector<int> channels = group_channels(img, group);
    return channels.empty() ? std::string{} : Channel::head(img->channels[size_t(channels.front())].name);
}

/// The channels that regrouping would rejoin: every marked channel of every target group.
/**
    A single target group, which ungrouping left as one channel, does not determine which channels to rejoin, so we
    restore its whole layer.
*/
std::vector<int> regroup_channels(const EditContext &ctx)
{
    auto img = ctx.image;
    if (!img)
        return {};

    const std::vector<int> groups = ctx.target_groups;
    if (groups.size() == 1)
        return ungrouped_in_layer(img, layer_of(img, groups.front()));

    std::vector<int> out;
    for (int g : groups)
        for (int c : group_channels(img, g))
            if (img->channels[size_t(c)].ungrouped)
                out.push_back(c);

    return out;
}

/// Show whichever group now contains \p channel.
/**
    A rebuild renumbers the groups, so the selected index may afterwards refer to another group.
*/
void select_channels_group(Image &img, int channel)
{
    for (size_t g = 0; g < img.groups.size(); ++g)
        for (int i = 0; i < img.groups[g].num_channels; ++i)
            if (img.groups[g].channels[i] == channel)
            {
                img.selected_group = int(g);
                return;
            }
}

/// Mark \p channels as ungrouped or not and rebuild the groups from their names.
/**
    Afterwards the viewport shows the group that contains \p follow. Ungrouping and regrouping both call this.

    We store the selection on the channels, so every group the rebuild makes of selected channels would be
    selected. If any of \p channels was selected, we select the shown group in their place.
*/
std::function<void(Image &)> mark_ungrouped(std::vector<int> channels, int follow, bool ungrouped)
{
    return [channels = std::move(channels), follow, ungrouped](Image &img)
    {
        bool selected = false;
        for (int c : channels)
        {
            selected |= img.channels[size_t(c)].selected;
            img.channels[size_t(c)].ungrouped = ungrouped;
        }
        img.rebuild_layers();
        if (follow >= 0)
            select_channels_group(img, follow);
        if (selected)
        {
            for (int c : channels) img.channels[size_t(c)].selected = false;
            img.select_group(img.selected_group);
        }
    };
}

/// Show a group's channels one at a time instead of as a color.
/**
    We derive groups from channel names, so we mark the channels, and the rebuild then leaves them ungrouped.
*/
class UngroupChannels final : public EditCommand
{
public:
    UngroupChannels() :
        EditCommand({{"Ungroup channels", "Explode channel group", "Split channel group"},
                     ICON_MY_NO_CHANNEL_GROUP,
                     ImGuiKey_None,
                     /* has_dialog */ false,
                     "Ungroup",
                     /* draws_subject_selector */ false})
    {
    }

    /// Whether a target group has more than one channel.
    bool enabled(const EditContext &ctx) const override { return !ungroupable_channels(ctx).empty(); }

    void apply(const EditContext &ctx) override
    {
        auto img = ctx.image;
        if (!img)
            return;

        const std::vector<int> channels = ungroupable_channels(ctx);
        if (channels.empty())
            return;

        const int follow = shown_channel(img);

        auto forward  = mark_ungrouped(channels, follow, true);
        auto backward = mark_ungrouped(channels, follow, false);
        modify_image(ctx, "Ungroup channels", forward, reversible(forward, backward));
    }

private:
    /// The channels of the target groups that have more than one.
    /**
        We skip a single-channel group, since marking it would change nothing but still record an undo entry.
    */
    static std::vector<int> ungroupable_channels(const EditContext &ctx)
    {
        std::vector<int> out;
        for (int g : ctx.target_groups)
        {
            const std::vector<int> channels = group_channels(ctx.image, g);
            if (channels.size() > 1)
                out.insert(out.end(), channels.begin(), channels.end());
        }
        return out;
    }
};

/// Put ungrouped channels back into the groups their names define; the inverse of ungrouping.
/**
    We still derive groups from names, so this only chooses which channels are available to match: with A excluded
    from the selection, R,G,B,A is incomplete and R,G,B matches instead. For a single selected group we restore its
    whole layer; see regroup_channels().
*/
class RegroupChannels final : public EditCommand
{
public:
    RegroupChannels() :
        EditCommand({{"Regroup channels", "Rejoin exploded channels"},
                     ICON_MY_CHANNEL_GROUP,
                     ImGuiKey_None,
                     /* has_dialog */ false,
                     "Regroup",
                     /* draws_subject_selector */ false})
    {
    }

    bool enabled(const EditContext &ctx) const override { return !regroup_channels(ctx).empty(); }

    void apply(const EditContext &ctx) override
    {
        auto img = ctx.image;
        if (!img)
            return;

        const std::vector<int> marked = regroup_channels(ctx);
        if (marked.empty())
            return;

        const int follow = shown_channel(img);

        auto forward  = mark_ungrouped(marked, follow, false);
        auto backward = mark_ungrouped(marked, follow, true);
        modify_image(ctx, "Regroup channels", forward, reversible(forward, backward));
    }
};

/// Remove a group's channels from the image, so that saving writes the smaller image.
/**
    An undo restores them, since a structural entry records the whole channel list.
*/
class DeleteChannelGroup final : public EditCommand
{
public:
    DeleteChannelGroup() :
        EditCommand({{"Delete channel group", "Remove channels"},
                     ICON_MY_TRASH_CAN,
                     ImGuiKey_None,
                     /* has_dialog */ false,
                     "Delete",
                     /* draws_subject_selector */ false})
    {
    }

    /// Whether some group would remain, since an image needs at least one channel.
    bool enabled(const EditContext &ctx) const override
    {
        auto img = ctx.image;
        if (!img || img->groups.size() < 2)
            return false;

        const std::vector<int> channels = target_channels(ctx);
        return !channels.empty() && channels.size() < img->channels.size();
    }

    void apply(const EditContext &ctx) override
    {
        auto img = ctx.image;
        if (!img)
            return;

        std::vector<int> channels = target_channels(ctx);
        if (channels.empty() || channels.size() >= img->channels.size())
            return;

        // erase from the back so that erasing does not shift the indices still to erase
        std::sort(channels.begin(), channels.end(), std::greater<int>());

        // we find the shown group's channel by name, since erasing shifts later indices; if we delete the shown
        // group, the rebuild shows another
        const int         shown  = shown_channel(img);
        const std::string follow = shown >= 0 && std::find(channels.begin(), channels.end(), shown) == channels.end()
                                       ? img->channels[size_t(shown)].name
                                       : std::string{};

        modify_image(
            ctx, "Delete channel group",
            [channels, follow](Image &image)
            {
                for (int c : channels)
                    if (c >= 0 && c < int(image.channels.size()))
                        image.channels.erase(image.channels.begin() + c);
                image.rebuild_layers();
                for (size_t c = 0; !follow.empty() && c < image.channels.size(); ++c)
                    if (image.channels[c].name == follow)
                    {
                        select_channels_group(image, int(c));
                        break;
                    }
            },
            structure_undo, EditExtent_Structure);
    }
};

} // namespace

std::string delete_channels_label(const ImagePtr &img, const std::vector<int> &groups)
{
    // only the menu label varies; the action's name stays its key in the registry
    if (groups.size() > 1)
        return "Delete channel groups";

    return groups.size() == 1 && group_channels(img, groups.front()).size() == 1 ? "Delete channel"
                                                                                 : "Delete channel group";
}

void add_channel_commands(std::vector<EditCommandPtr> &out)
{
    out.push_back(std::make_unique<UngroupChannels>());
    out.push_back(std::make_unique<RegroupChannels>());
    out.push_back(std::make_unique<DeleteChannelGroup>());
}
