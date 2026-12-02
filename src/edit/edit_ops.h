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

/// Whether \p img accepts edits: false while a renderer is streaming into it, whose next tile would overwrite them.
bool can_edit(const ConstImagePtr &img);

/// Whether we can undo one entry of \p img's history, or redo one if \p forward.
/**
    An entry that changes only annotations can be undone and redone even on an image that can_edit() rejects.
*/
bool can_step_history(const ConstImagePtr &img, bool forward);

/// Compute a rectangle of one or more channels in parallel, then upload it; for the op of a modify_image().
/**
    \p op fills the staging arrays for the rows [y0, y1) of the rectangle: one array per entry of
    \p channels, each sized to the rectangle and indexed from its corner. We write to the image only after
    every row is staged, so \p op may read the pixels it replaces. \p bounds is in image coordinates.
*/
void write_rect(Image &image, const std::vector<int> &channels, const Box2i &bounds,
                const std::function<void(int y0, int y1, std::vector<Array2Df> &staging)> &op);

/// The index of the alpha channel in \p img's visible group if it premultiplies the others, or -1.
int premultiplying_alpha_slot(const Image &img);

/// The groups of \p img an edit acts on: the selected ones, or \p pointed_at alone when it is outside them.
/**
    An image the Images panel has never had a say over falls back to the group on screen.
*/
std::vector<int> target_groups(const ConstImagePtr &img, int pointed_at = -1);

/// The channels \p subject names, and the rectangle of them it covers, in image coordinates.
/**
    The rectangle is the data window, narrowed to \p roi when the subject asks for it. Empty means there is
    nothing to edit.
*/
std::pair<std::vector<int>, Box2i> resolve_subject(const ConstImagePtr &img, const EditSubject &subject,
                                                   const Box2i &roi);

/** \name Editing an image
    Each lands as one undoable edit: it cancels the statistics tasks reading the pixels, builds the undo
    entry from the image as it was, applies the change, pushes the entry onto the image's history and
    invalidates the caches keyed on the pixels. All return whether anything was edited -- false for an image
    that refuses edits, or a subject that names nothing. The async pair on EditContext ends up here too,
    once its worker is done.
*/
///@{

/// Apply \p op to the context's image and record how to reverse it; the only thing that writes pixels.
/**
    \param ctx       What is being edited
    \param name      Shown beside "Undo"/"Redo", e.g. "Rotate 90 CW"
    \param op        Makes the change
    \param make_undo Builds the entry that reverses it, called before \p op so it can capture what \p op
                     is about to overwrite
    \param extent    How far \p op reaches, which says whether the layer tree is rebuilt and the view refit
*/
bool modify_image(const EditContext &ctx, const std::string &name, const std::function<void(Image &)> &op,
                  const UndoFactory &make_undo, EditExtent extent = EditExtent_Pixels);

/// Apply \p op to every pixel the subject covers, one at a time.
/**
    \p op is handed a value, its position in image coordinates, and which of the subject's channels it
    belongs to -- 0 for the first, so a group's R, G, B, A arrive as 0, 1, 2, 3 -- and returns what to
    replace it with. Both the GPU upload and the undo entry cover only the subject's rectangle.
*/
bool modify_pixels(const EditContext &ctx, const std::string &name, const std::function<float(float, int2, int)> &op);

/// Apply \p op to each covered group's channels together, so it can mix them into each other.
/**
    \p op is handed the group's values, the position in image coordinates, and the group's index into
    Image::groups, which is how it reads elsewhere in the group. Only color groups are covered, RGB and
    RGBA; a group without alpha gets 1 in that slot and whatever \p op returns there is dropped.

    \p retag, if given, retags the image's color metadata in the same history entry, so undoing takes back
    both what \p op wrote and what it means.
*/
bool modify_colors(const EditContext &ctx, const std::string &name,
                   const std::function<float4(const float4 &, int2, int)> &op,
                   const std::function<void(Image &)>                     &retag = {});

/// Apply \p op to the image's visible channel group, whatever kind it is, whatever the subject's scope.
/**
    \p op is handed the group's values in order, with the slots past its last taken from (0, 0, 0, 1), and the
    position in image coordinates. The selection still bounds it as the subject says.
*/
bool modify_group(const EditContext &ctx, const std::string &name,
                  const std::function<float4(const float4 &, int2)> &op);

/// Apply \p edit to the subject: a per-sample op through modify_pixels(), a color op through modify_colors().
/**
    \p retag goes to modify_colors(), so it applies only with a color op.
*/
bool apply_point_edit(const EditContext &ctx, const std::string &name, const PointEdit &edit,
                      const std::function<void(Image &)> &retag = {});

///@}

/// \p img's visible channel group alone, as a new image with its colors converted into the primaries \p to.
/**
    Only an RGB or RGBA group's samples are converted, premultiplied as they are stored, and retagged; any other
    group is copied as it is.
*/
ImagePtr visible_group_in(const Image &img, const Chromaticities &to, AdaptationMethod method);
