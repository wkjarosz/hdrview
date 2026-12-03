//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file cocoa.mm
    \author Wojciech Jarosz

    This file reads what macOS's pasteboard reports and clip does not: see declared_pasteboard_types().
*/

#include "clipboard/platform.h"

#import <AppKit/AppKit.h>

namespace clipboard_platform
{

std::vector<std::string> declared_pasteboard_types()
{
    @autoreleasepool
    {
        // The items' own types. The pasteboard's list adds every type macOS would convert them to on request, such
        // as a TIFF for any image, and clip checks only whether a type is available, which includes those too.
        std::vector<std::string> types;
        for (NSPasteboardItem *item in [[NSPasteboard generalPasteboard] pasteboardItems])
            for (NSPasteboardType type in [item types]) types.emplace_back([type UTF8String]);
        return types;
    }
}

} // namespace clipboard_platform
