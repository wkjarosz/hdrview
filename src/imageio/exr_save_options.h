//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include <ImfCompression.h>
#include <vector>

struct Image;

// the full definition of EXRSaveOptions, separate from exr.h so that files that pass it only as an opaque
// pointer do not parse OpenEXR's headers
struct EXRSaveOptions
{
    std::vector<bool> group_enabled;                      // size = img.groups.size()
    int               pixel_type  = 1;                    // 0 = Imf::FLOAT, 1 = Imf::HALF
    Imf::Compression  compression = Imf::PIZ_COMPRESSION; // Default compression
    bool              tiled       = false;
    int               tile_width  = 64;
    int               tile_height = 64;
    float             dwa_quality = 45.0f; // Only for DWAA/DWAB
};

// options with every channel group of img enabled; callable without an active ImGui frame
EXRSaveOptions exr_default_save_options(const Image &img);
