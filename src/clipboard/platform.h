//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file platform.h
    \author Wojciech Jarosz

    This private header declares the platform-specific clipboard implementations: native.cpp, with cocoa.mm on
    macOS, and web.cpp.
*/

#pragma once

#include "clipboard/clipboard.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace clipboard_platform
{

/// Set up anything the clipboard needs from the main loop, once, from the first frame.
void start();

/// Put \p files on the system clipboard, returning whether that worked or, on the web, started.
bool write(const std::vector<ClipboardFile> &files);

/// Read the image on the system clipboard and pass what the read found to \p done; see read_clipboard_image().
void read(std::function<void(ClipboardRead)> done);

/// Whether holds_image() can tell what the clipboard holds without reading it, which the browsers cannot.
bool can_ask();
/// Whether the system clipboard holds an image HDRView reads, which may wait on another application.
bool holds_image();

/// See clipboard_encodings().
ClipboardEncodings encodings();

/// Whether \p file is what write() last put on the clipboard, when the platform can tell without its bytes.
/**
    A browser re-encodes what a page writes, so on the web we recognize our own copy by the page having kept the
    focus since. The native clipboard returns nothing, and clipboard.cpp compares the bytes.
*/
std::optional<bool> own_copy(const ClipboardFile &file);

#if defined(__APPLE__)
/// The types the pasteboard's items hold, without those macOS would convert them to on request.
std::vector<std::string> declared_pasteboard_types();
#endif

} // namespace clipboard_platform
