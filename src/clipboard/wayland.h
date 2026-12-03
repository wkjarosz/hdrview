//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file wayland.h
    \author Wojciech Jarosz

    This file implements the Wayland clipboard through HDRView's own wl_data_source.
*/

#pragma once

#include "clipboard/clipboard.h"

#include <optional>
#include <string>
#include <vector>

/// The Wayland clipboard: HDRView's own data source, over the display GLFW already opened.
/**
    The GLFW fork's clipboard calls carry one file per copy and cannot list what another application offered, so a
    copy must choose one encoding for every receiver and a paste must request formats without knowing what is
    offered. With our own data source, a copy offers every encoding at once and each application reads the one it
    supports, and a paste sees the offered types before requesting one. We use only wl_data_device_manager and the
    seat, both core protocol, on GLFW's own display and event queue.
*/
namespace clipboard_wayland
{

/// Bind what the clipboard needs, once, returning whether it is usable; the functions below require it.
bool start();

/// Put \p files on the clipboard, under every MIME type they name, returning whether that worked.
bool write(const std::vector<ClipboardFile> &files);

/// The MIME types the selection offers, or nothing when another application holds no selection at all.
std::vector<std::string> offered_types();

/// Read the selection as \p type, or nothing when it does not offer that type or the read fails.
std::optional<ClipboardFile> read(const std::string &type);

} // namespace clipboard_wayland
