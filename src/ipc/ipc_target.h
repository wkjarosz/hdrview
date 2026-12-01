//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"

#include <string_view>
#include <vector>

/** \name Which open image a packet means
    The protocol identifies an image by its name alone, which an image a renderer created (Image::is_live) shares
    with any duplicate made of it, and with a file that happens to be called the same.
*/
///@{

/// Index of the live image named \p name, or -1 if no live image has that name.
/**
    For the packets that write pixels: a tile update, and a create replacing the image it updates. A duplicate or a
    file of the same name is never returned, so a renderer cannot write into an image it did not create.
*/
int ipc_live_image_index(const std::vector<ImagePtr> &images, std::string_view name);

/// Index of an image named \p name of any kind, or -1 if none has that name.
/**
    For the packets that write no pixels: close, reload and vector graphics, which a client may also send for a
    file it asked HDRView to open. The live image is returned when several share the name, and otherwise the first.
*/
int ipc_image_index(const std::vector<ImagePtr> &images, std::string_view name);

///@}
