//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file clipboard.h
    \author Wojciech Jarosz

    The system clipboard, holding an image as an encoded file, such as a PNG, which HDRView's own loaders read.
*/

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

/// An encoded file on the system clipboard.
struct ClipboardFile
{
    std::string type;  ///< Its MIME type, such as "image/png"
    std::string bytes; ///< The file's contents
};

/// Replace what the system clipboard holds with \p files, encodings of one image, returning whether that worked.
/**
    Other applications choose among the encodings, of which a copy offers every one the clipboard carries. The
    browsers take one per copy, the PNG, and there the write has only started when this returns.
*/
bool set_clipboard_files(const std::vector<ClipboardFile> &files);

/// The encoding a copy's 8-bit rendition takes to reach a clipboard's own bitmap, where it has one.
/**
    A QOI, which encodes and decodes losslessly and quickly. Windows asks for it and turns it into the DIB that
    applications reading no file format at all take; no other platform has such a bitmap to fill.
*/
inline constexpr const char *k_clipboard_bitmap_type = "image/qoi";

/// Whether a copy can put a file of MIME type \p type on the system clipboard.
/**
    The browsers take one file per copy, the PNG. Windows asks for k_clipboard_bitmap_type besides, which it carries
    as its bitmap rather than as a file.
*/
bool clipboard_carries(const std::string &type);

/// Whether a copy's PNG carries the values above SDR white, as PQ, rather than an sRGB rendition of them.
/**
    A copy keeps those values wherever any application can receive them, Copy as SDR being the one for those that
    cannot, so the PNG carries PQ unless another encoding already delivers HDR to someone. On Linux Krita and GIMP
    read the EXR, so there the PNG is an sRGB rendition for the readers that ignore its cICP chunk; on macOS and
    Windows it carries PQ. Of the browsers, only Chromium's writes a PQ PNG as it is: Safari clips it to SDR, and
    Firefox re-encodes it as darkly as it shows PQ, so another application pastes the darkened image.
*/
bool clipboard_png_carries_hdr();

/// What a read of the system clipboard found.
struct ClipboardRead
{
    std::optional<ClipboardFile> file;           ///< The image file it held, or nothing
    bool                         failed = false; ///< Whether the read itself failed, which is logged as an error
};

/// Read the image file on the system clipboard, and pass what the read found to \p done.
/**
    Natively, \p done runs before this returns. On the web it runs once the browser has read the clipboard, outside
    any frame: from the page's paste event after Ctrl/Cmd+V, and otherwise from the browser's asynchronous read,
    which may first ask the user to allow it.
*/
void read_clipboard_image(std::function<void(ClipboardRead)> done);

/// Whether \p file is one of the encodings set_clipboard_files() last put on the system clipboard.
/**
    Recognized by its bytes, not by the format it came back as, since Wayland's GLFW fork hands HDRView's own copy
    back whatever format is asked for. Browsers re-encode the images a page writes, so on the web this asks instead
    whether this page copied last and has kept the focus since: another application can copy only while it has the
    focus.
*/
bool is_own_clipboard_file(const ClipboardFile &file);

/// Whether the system clipboard held an image when last checked, cheap enough to ask every frame.
/**
    Asking the system is not: on X11 it waits on whichever application copied last, and on Windows it opens the
    clipboard, which keeps every other application out of it meanwhile. So the answer is kept, refreshed by
    watch_clipboard() as the window regains focus, by each copy, and by each read. On the web, where a page cannot
    ask without reading, the answer
    is always yes.
*/
bool clipboard_holds_image();

/// Notice the window regaining focus, and ask the system clipboard again then; call once per frame.
/**
    Another application can change the clipboard only while it, not HDRView, has the focus.
*/
void watch_clipboard();

/// Keep the clipboard in memory, apart from the system's, as the GUI tests do, returning its encodings to fill.
/**
    A read prefers the encoding of widest range, as the system clipboard's does. Whatever a test writes there
    directly reads as another application's copy, since set_clipboard_files() did not write it.
*/
std::vector<ClipboardFile> &use_private_clipboard();
