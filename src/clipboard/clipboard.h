//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file clipboard.h
    \author Wojciech Jarosz

    This file wraps the system clipboard, which holds an image as an encoded file, such as a PNG, that HDRView's own
    loaders read.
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
    A copy offers every encoding the clipboard carries, and each application chooses among them. The browsers accept
    one per copy, the PNG, and there the write has only started when this returns.
*/
bool set_clipboard_files(const std::vector<ClipboardFile> &files);

/// The encodings a copy puts on the system clipboard, which differ by platform, besides the PNG every one carries.
/**
    Each application reads the encoding it handles best: Photoshop the TIFF on macOS and the PNG on Windows;
    Preview, Affinity and the browsers the PNG; Krita, GIMP and another HDRView the EXR; and Windows's Paint and
    paint.net the bitmap. The PNG carries the values above SDR white as PQ wherever some application receives HDR
    through it alone, as on macOS and Windows; on Linux every reader of HDR takes the EXR, so there the PNG is an
    8-bit sRGB rendition for the readers that ignore its cICP chunk. Of the browsers, only Chromium's writes a PQ PNG
    as it is: Safari clips it to SDR, and Firefox re-encodes it as darkly as it shows PQ. Copy as SDR serves the
    applications that misread PQ.
*/
struct ClipboardEncodings
{
    bool exr    = false; ///< The image's own values, in an OpenEXR file
    bool tiff   = false; ///< The image's own values, in a half-float TIFF
    bool png_pq = false; ///< Whether the PNG is PQ, rather than an 8-bit sRGB rendition clipped at SDR white
    /// An 8-bit sRGB BMP, which Windows carries as its own bitmap, for the applications that read no file format.
    bool bitmap = false;
};

/// The encodings a copy puts on the system clipboard here.
ClipboardEncodings clipboard_encodings();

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
    which may first prompt the user for permission.
*/
void read_clipboard_image(std::function<void(ClipboardRead)> done);

/// Whether \p file is one of the encodings set_clipboard_files() last put on the system clipboard.
/**
    We recognize it by its bytes, not by the format a read reports, so we also recognize an application offering the
    same encoding under another name. Browsers re-encode the images a page writes, so on the web this instead checks
    whether this page copied last and has kept the focus since: another application can copy only while it has the
    focus.
*/
bool is_own_clipboard_file(const ClipboardFile &file);

/// Whether the system clipboard held an image when last checked, cheap enough to ask every frame.
/**
    Querying the system is not: on X11 the query waits on the application that copied last, and on Windows it opens
    the clipboard, which locks out every other application meanwhile. We therefore cache the answer and refresh it in
    watch_clipboard() when the window regains focus, on each copy, and on each read. On the web, where a page cannot
    query without reading, the answer is always yes.
*/
bool clipboard_holds_image();

/// Detect the window regaining focus and query the system clipboard then; call once per frame.
/**
    Another application can change the clipboard only while it, not HDRView, has the focus. Returns whether that
    check found the clipboard holding no image, which leaves HDRView's own copy stale.
*/
bool watch_clipboard();

/// Keep the clipboard in memory, apart from the system's, as the GUI tests do, returning its encodings to fill.
/**
    A read selects the encoding of widest range, as with the system clipboard. Anything a test writes there directly
    reads as another application's copy, since set_clipboard_files() did not write it.
*/
std::vector<ClipboardFile> &use_private_clipboard();
