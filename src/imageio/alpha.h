/** \file alpha.h
    \author Wojciech Jarosz
*/

#pragma once

#include "colorspace.h"
#include "fwd.h"
#include "imageio/image_loader.h"
#include <optional>

/// The alpha override from the load options, or nullopt; loaders read it before linearizing.
inline std::optional<TransparencyType> transparency_override_of(const ImageLoadOptions &opts)
{ return opts.override_transparency ? std::optional<TransparencyType>{opts.transparency_override} : std::nullopt; }

/** \name Premultiplied alpha across a transfer function
    \f$EOTF(a \cdot C) \neq a \cdot EOTF(C)\f$, so we divide color premultiplied after encoding by alpha before
    inverting the transfer function, and multiply it back afterward. Loaders call these in pairs around
    linearization; both do nothing for every other TransparencyType. `pixels` is interleaved with `size.z` channels,
    alpha last.
*/
/**@{*/
void unpremultiply_before_transfer(float *pixels, int3 size, TransparencyType transparency);
void repremultiply_after_transfer(float *pixels, int3 size, TransparencyType transparency);
/**@}*/
