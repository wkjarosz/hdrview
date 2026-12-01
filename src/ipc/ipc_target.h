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

/// Index of the live image named \p name, or -1: the only kind a packet may write pixels into or replace.
int ipc_live_image_index(const std::vector<ImagePtr> &images, std::string_view name);

/// Index of the image whose `filename` is \p name, the live one if there is one, or -1.
int ipc_image_index(const std::vector<ImagePtr> &images, std::string_view name);

///@}
