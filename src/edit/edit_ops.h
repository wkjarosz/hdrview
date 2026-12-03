//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "box.h"
#include "edit/command.h"
#include "edit/subject.h"
#include "edit/undo.h"
#include "fwd.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

/// Whether we can edit \p img: false while a renderer streams tiles into it, which would overwrite the edit.
bool can_edit(const ConstImagePtr &img);

/// Whether we can undo one entry of \p img's history, or redo one if \p forward.
/**
    We can undo and redo an entry that changes only annotations even when can_edit() returns false.
*/
bool can_step_history(const ConstImagePtr &img, bool forward);

/// Compute a rectangle of \p channels in parallel and upload it, within the op of a modify_image().
/**
    \p op fills the staging arrays for the rows [y0, y1): one array per entry of \p channels, sized to \p bounds
    and indexed from its corner. We write to the image only after every row is staged, so \p op may read the
    pixels it replaces. \p bounds is in image coordinates.
*/
void write_rect(Image &image, const std::vector<int> &channels, const Box2i &bounds,
                const std::function<void(int y0, int y1, std::vector<Array2Df> &staging)> &op);

/// The index of the alpha channel in \p img's visible group if it premultiplies the others, or -1.
int premultiplying_alpha_slot(const Image &img);

/// The groups of \p img an edit acts on: the selected ones, or \p pointed_at alone when it is outside them.
/**
    If no group of \p img is selected, we return the group the viewport shows.
*/
std::vector<int> target_groups(const ConstImagePtr &img, int pointed_at = -1);

/// The channels \p subject covers and their rectangle, in image coordinates.
/**
    The rectangle is the data window, intersected with \p roi if \p subject.selection_only is set and \p roi is
    not empty. An empty rectangle means there is nothing to edit.
*/
std::pair<std::vector<int>, Box2i> resolve_subject(const ConstImagePtr &img, const EditSubject &subject,
                                                   const Box2i &roi);

/** \name Editing an image
    Each function makes one undoable edit through modify_image(). It cancels the statistics tasks that read the
    pixels, builds the undo entry from the unchanged image, applies the change, pushes the entry onto the image's
    history and invalidates the cached statistics. Each returns whether it edited anything: false if can_edit()
    returns false or the subject covers no pixels. The async functions of EditContext call modify_image() when
    their worker thread finishes.
*/
///@{

/// Apply \p op to the context's image and record an undo entry for it.
/**
    \param ctx       The image to edit
    \param name      The name shown beside "Undo" and "Redo", e.g. "Rotate 90 CW"
    \param op        The change
    \param make_undo Builds the undo entry; we call it before \p op so that it can copy what \p op overwrites
    \param extent    What \p op changes; unless it is EditExtent_Pixels, we rebuild the layer tree
*/
bool modify_image(const EditContext &ctx, const std::string &name, const std::function<void(Image &)> &op,
                  const UndoFactory &make_undo, EditExtent extent = EditExtent_Pixels);

/// Apply \p op to every pixel the subject covers, one at a time.
/**
    \p op receives a sample, its position in image coordinates and the index of its channel among the subject's
    (a group's R, G, B, A are 0, 1, 2, 3), and returns the new value. The GPU upload and the undo entry cover only
    the subject's rectangle.
*/
bool modify_pixels(const EditContext &ctx, const std::string &name, const std::function<float(float, int2, int)> &op);

/// Apply \p op to the channels of each covered color group together, so that \p op can mix them.
/**
    \p op receives the group's values, the position in image coordinates and the group's index into
    Image::groups, which \p op can use to read other pixels of the group. We cover only RGB and RGBA groups. A
    group without alpha passes 1 in the fourth slot, and we discard what \p op returns there.

    \p retag, if given, changes the image's color metadata in the same undo entry as the pixels.
*/
bool modify_colors(const EditContext &ctx, const std::string &name,
                   const std::function<float4(const float4 &, int2, int)> &op,
                   const std::function<void(Image &)>                     &retag = {});

/// Apply \p op to the image's visible channel group, of any type and whatever the subject's scope.
/**
    \p op receives the group's values in order, with the slots past its last channel filled from (0, 0, 0, 1),
    and the position in image coordinates. The subject's selection still bounds the edit.
*/
bool modify_group(const EditContext &ctx, const std::string &name,
                  const std::function<float4(const float4 &, int2)> &op);

/// Apply \p edit to the subject: a per-sample op through modify_pixels(), a color op through modify_colors().
/**
    We pass \p retag to modify_colors(), so it has an effect only with a color op.
*/
bool apply_point_edit(const EditContext &ctx, const std::string &name, const PointEdit &edit,
                      const std::function<void(Image &)> &retag = {});

///@}

/// A new image holding only \p img's visible channel group, with its colors converted to the primaries \p to.
/**
    We convert and retag only an RGB or RGBA group, working on the samples premultiplied as stored. We copy any
    other group unchanged.
*/
ImagePtr visible_group_in(const Image &img, const Chromaticities &to, AdaptationMethod method);
