//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"

#include <string_view>
#include <vector>

/** \name Which open image a packet refers to
    The protocol identifies an image by name alone. An image a renderer created (Image::is_live) shares its name with
    any duplicate of it, and with any file of the same name.
*/
///@{

/// Index of the live image named \p name, or -1 if no live image has that name.
/**
    We use this for the packets that write pixels: a tile update, and a create that replaces an existing image. It
    returns only live images, so a renderer cannot write into a duplicate or a file of the same name.
*/
int ipc_live_image_index(const std::vector<ImagePtr> &images, std::string_view name);

/// Index of an image named \p name of any kind, or -1 if none has that name.
/**
    We use this for the packets that write no pixels: close, reload and vector graphics, which a client may also send
    for a file it asked HDRView to open. When several images share the name, this returns the live one if there is
    one, and otherwise the first.
*/
int ipc_image_index(const std::vector<ImagePtr> &images, std::string_view name);

///@}
