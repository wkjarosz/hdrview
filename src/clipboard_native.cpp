//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file clipboard_native.cpp
    \author Wojciech Jarosz

    The system clipboard on macOS, Windows and Linux: see clipboard_platform.h.

    dacap/clip reaches it on macOS, Windows and X11, passing each encoded file under the name the platform gives that
    file type. macOS's pasteboard and X11's selection carry those bytes as they are, so clip's own set_data() and
    get_data() do; Windows is addressed through the platform directly, for the reason put_bytes() gives, and clip
    carries the bitmap there and decodes the one another application offers. On Wayland, where clip has no access,
    clipboard_wayland.cpp owns a data source of HDRView's own, which carries every encoding at once and can say what
    another application offered.
*/

#include "clipboard_platform.h"

#include <algorithm>
#include <clip.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX before windows.h, whose min/max macros would otherwise shadow std::min/std::max
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdlib>
#include <memory>
#include <qoi.h>
#endif

#if defined(__linux__)
#include "clipboard_wayland.h"
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WAYLAND
#include <GLFW/glfw3native.h>
#endif

using namespace std;

namespace
{

/// The clipboard formats HDRView reads, in the order it tries them, each as a MIME type and the platform's name.
struct Format
{
    const char *mime;
    const char *native;
};
// A read takes them in this order: a TIFF can hold floats, a PNG is at most 16-bit but is the one every
// application labels correctly, and an EXR comes last. An EXR holds floats too, but an application that renders
// every format it offers from one 8-bit image -- Krita does -- puts linear 8-bit values in it, which quantize the
// shadows far more coarsely than the same 8 bits through the PNG's sRGB curve.
// Qt's and gdk-pixbuf's readers both ask for "image/x-exr", the registered type; Krita offers an EXR under
// "image/exr", its own spelling, which only a read has to recognize.
#if defined(__APPLE__)
const Format k_formats[] = {
    {"image/tiff", "public.tiff"}, {"image/png", "public.png"}, {"image/x-exr", "com.ilm.openexr-image"}};
#elif defined(_WIN32)
// The EXR leads here, unlike elsewhere: no Windows application offers one, so the only EXR on the clipboard is
// HDRView's own, and it holds the values exactly where the PQ PNG quantizes them. Photoshop takes either and
// keeps the values above SDR white. A TIFF is read but never written, for the reason carries() gives, and no
// application registers a name for EXR, so its MIME type stands in, which HDRView's own copies read back.
const Format k_formats[] = {{"image/x-exr", "image/x-exr"}, {"image/tiff", "TIFF"}, {"image/png", "PNG"}};
#else
const Format k_formats[] = {{"image/tiff", "image/tiff"},
                            {"image/png", "image/png"},
                            {"image/x-exr", "image/x-exr"},
                            {"image/exr", "image/exr"}};
#endif

const char *native_name(const string &mime)
{
    for (const auto &f : k_formats)
        if (mime == f.mime)
            return f.native;
    return nullptr;
}

#if defined(__linux__)
bool on_wayland() { return glfwGetPlatform() == GLFW_PLATFORM_WAYLAND; }

/// The first of k_formats the Wayland selection offers, or nothing when it offers none of them.
const Format *offered_format()
{
    const auto offered = clipboard_wayland::offered_types();
    for (const auto &f : k_formats)
        if (std::find(offered.begin(), offered.end(), f.mime) != offered.end())
            return &f;
    return nullptr;
}
#else
constexpr bool on_wayland() { return false; }
#endif

#if defined(_WIN32)
/// The clipboard format Windows gives \p name, which is one identifier per name for every process.
UINT registered(const char *name) { return RegisterClipboardFormatA(name); }

/// Put \p bytes on the clipboard, open and owned by the caller, under the format Windows gives \p native.
/**
    Windows is the one platform clip's set_data() cannot carry a file to: it prefixes a custom format's bytes with
    their length, since GlobalSize() may exceed what was written, and only another clip strips that again. The names
    here stand for bare files -- clip's own image path writes "PNG" as one -- so HDRView writes the bytes itself.
    The slack GlobalSize() may leave is harmless to a file: every decoder stops at the end of the image.
*/
bool put_bytes(clip::lock &, const char *native, const string &bytes)
{
    const UINT format = registered(native);
    HANDLE     handle = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!format || !handle)
        return false;
    if (void *dst = GlobalLock(handle))
    {
        memcpy(dst, bytes.data(), bytes.size());
        GlobalUnlock(handle);
    }
    // the clipboard owns the block once this succeeds, and frees it itself
    if (SetClipboardData(format, handle))
        return true;
    GlobalFree(handle);
    return false;
}

/// What the clipboard, open, holds under the format Windows gives \p native, or nothing when it holds no such format.
optional<string> get_bytes(const clip::lock &, const char *native)
{
    const UINT format = registered(native);
    if (!format || !IsClipboardFormatAvailable(format))
        return nullopt;
    HANDLE handle = GetClipboardData(format);
    if (!handle)
        return nullopt;
    const SIZE_T size = GlobalSize(handle);
    if (!size)
        return nullopt;
    const void *src = GlobalLock(handle);
    if (!src)
        return nullopt;
    string bytes(static_cast<const char *>(src), size);
    GlobalUnlock(handle);
    return bytes;
}

/// Whether the clipboard, open, holds the format Windows gives \p native.
bool has_bytes(const clip::lock &, const char *native)
{
    const UINT format = registered(native);
    return format && IsClipboardFormatAvailable(format);
}

/// Write \p bytes, a QOI, through clip's image API, which puts a DIB on the clipboard.
/**
    The encoding for applications that read no file format at all, since a DIB is the one picture every Windows
    application understands. clip writes a PNG of its own beside it, which the copy's own PNG then replaces.
*/
bool put_bitmap(clip::lock &lock, const string &bytes)
{
    qoi_desc                                     desc{};
    std::unique_ptr<void, decltype(std::free) *> rgba{qoi_decode(bytes.data(), int(bytes.size()), &desc, 4), std::free};
    if (!rgba || !desc.width || !desc.height)
        return false;

    // QOI decodes to bytes in R, G, B, A order, which is these masks on a little-endian word
    clip::image_spec spec;
    spec.width          = desc.width;
    spec.height         = desc.height;
    spec.bits_per_pixel = 32;
    spec.bytes_per_row  = desc.width * 4;
    spec.red_mask       = 0x000000ff;
    spec.green_mask     = 0x0000ff00;
    spec.blue_mask      = 0x00ff0000;
    spec.alpha_mask     = 0xff000000;
    spec.red_shift      = 0;
    spec.green_shift    = 8;
    spec.blue_shift     = 16;
    spec.alpha_shift    = 24;
    // clip::image does not own data it is handed, so it must outlive the call
    return lock.set_image(clip::image{rgba.get(), spec});
}
#else
/// Put \p bytes on the pasteboard or selection clip holds, under the type it gives \p native.
/**
    macOS's pasteboard and X11's selection carry a named type's bytes as they are, so clip's own call does.
*/
bool put_bytes(clip::lock &lock, const char *native, const string &bytes)
{
    return lock.set_data(clip::register_format(native), bytes.data(), bytes.size());
}

/// What the pasteboard or selection holds under the type clip gives \p native, or nothing when it holds no such type.
optional<string> get_bytes(const clip::lock &lock, const char *native)
{
    const clip::format format = clip::register_format(native);
    if (!lock.is_convertible(format))
        return nullopt;
    string bytes(lock.get_data_length(format), '\0');
    if (bytes.empty() || !lock.get_data(format, bytes.data(), bytes.size()))
        return nullopt;
    return bytes;
}

/// Whether the pasteboard or selection holds the type clip gives \p native.
bool has_bytes(const clip::lock &lock, const char *native)
{
    return lock.is_convertible(clip::register_format(native));
}
#endif

#if defined(_WIN32)
/// A bitmap that clip decoded, as a QOI file, which HDRView reads losslessly like any other.
optional<ClipboardFile> bitmap_as_qoi(const clip::image &image)
{
    const clip::image_spec &s = image.spec();
    if (s.width == 0 || s.height == 0 || s.bits_per_pixel % 8 != 0 || s.bits_per_pixel > 32)
        return nullopt;

    const size_t bytes_per_pixel = s.bits_per_pixel / 8;
    // a channel the bitmap lacks is 0 for color and opaque for alpha
    auto channel = [](uint32_t px, unsigned long mask, unsigned long shift, uint8_t missing) -> uint8_t
    {
        const uint32_t max = uint32_t(mask >> shift);
        return max ? uint8_t(uint64_t((px & mask) >> shift) * 255 / max) : missing;
    };

    vector<uint8_t> rgba(size_t(s.width) * s.height * 4);
    for (unsigned long y = 0; y < s.height; ++y)
    {
        const char *row = image.data() + y * s.bytes_per_row;
        for (unsigned long x = 0; x < s.width; ++x)
        {
            uint32_t px = 0;
            memcpy(&px, row + x * bytes_per_pixel, bytes_per_pixel);
            uint8_t *out = &rgba[(size_t(y) * s.width + x) * 4];
            out[0]       = channel(px, s.red_mask, s.red_shift, 0);
            out[1]       = channel(px, s.green_mask, s.green_shift, 0);
            out[2]       = channel(px, s.blue_mask, s.blue_shift, 0);
            out[3]       = channel(px, s.alpha_mask, s.alpha_shift, 255);
        }
    }

    const qoi_desc desc{unsigned(s.width), unsigned(s.height), 4, QOI_SRGB};
    int            length = 0;
    void          *qoi    = qoi_encode(rgba.data(), &desc, &length);
    if (!qoi)
        return nullopt;
    ClipboardFile file{"image/qoi", string(static_cast<const char *>(qoi), size_t(length))};
    free(qoi);
    return file;
}
#endif

/// What the clipboard holds: the first of k_formats it offers, or on Windows, a bitmap.
ClipboardRead read_through_clip()
{
    ClipboardRead read;
    try
    {
        clip::lock lock;
        if (!lock.locked())
            return read;

        for (const auto &f : k_formats)
            if (auto bytes = get_bytes(lock, f.native))
            {
                read.file = ClipboardFile{f.mime, std::move(*bytes)};
                return read;
            }

#if defined(_WIN32)
        // many Windows applications, and the Print Screen key, offer only a bitmap
        if (lock.is_convertible(clip::image_format()))
        {
            clip::image image;
            if (lock.get_image(image))
                read.file = bitmap_as_qoi(image);
        }
#endif
    }
    catch (const exception &e)
    {
        spdlog::error("Could not read the system clipboard: {}", e.what());
        read.failed = true;
    }
    return read;
}

} // namespace

namespace clipboard_platform
{

void start()
{
#if defined(__linux__)
    // early, so the data device hears what the clipboard already holds; nothing else would notice a selection
    // made before the first read
    if (on_wayland())
        clipboard_wayland::start();
#endif
}

bool write(const vector<ClipboardFile> &files)
{
#if defined(__linux__)
    // every encoding at once, so each application takes the one it reads
    if (on_wayland())
        return clipboard_wayland::write(files);
#endif
    try
    {
        clip::lock lock;
        if (!lock.locked() || !lock.clear())
            return false;
        bool wrote = false;
#if defined(_WIN32)
        // before the files, since clip writes a PNG of its own beside the bitmap, which the copy's own then replaces
        for (const auto &file : files)
            if (file.type == k_clipboard_bitmap_type)
                wrote |= put_bitmap(lock, file.bytes);
#endif
        for (const auto &file : files)
        {
            // a format the platform has no name for is left out
            if (const char *native = native_name(file.type))
                wrote |= put_bytes(lock, native, file.bytes);
        }
        return wrote;
    }
    catch (const exception &e)
    {
        spdlog::error("Could not write to the system clipboard: {}", e.what());
        return false;
    }
}

void read(function<void(ClipboardRead)> done)
{
#if defined(__linux__)
    if (on_wayland())
    {
        // the best of what the selection offers, which it names before any of it is asked for
        ClipboardRead read;
        if (const Format *f = offered_format())
            read.file = clipboard_wayland::read(f->mime);
        return done(std::move(read));
    }
#endif
    done(read_through_clip());
}

// both clipboards this file reaches say what they hold without a read; only the browsers cannot
bool can_ask() { return true; }

bool holds_image()
{
#if defined(__linux__)
    if (on_wayland())
        return offered_format() != nullptr;
#endif
    // Asking waits on whichever application copied last on X11, and on Windows opens the clipboard, keeping every
    // other application out of it meanwhile; clipboard.cpp asks only as the window regains focus.
    try
    {
        clip::lock lock;
        if (!lock.locked())
            return false;
        for (const auto &f : k_formats)
            if (has_bytes(lock, f.native))
                return true;
#if defined(_WIN32)
        return lock.is_convertible(clip::image_format());
#endif
    }
    catch (const exception &e)
    {
        spdlog::debug("Could not ask the system clipboard what it holds: {}", e.what());
    }
    return false;
}

bool carries(const string &type)
{
#if defined(_WIN32)
    // not a clipboard format of its own: put_bitmap() turns it into the DIB
    if (type == k_clipboard_bitmap_type)
        return true;
    // Read, in case some application offers one, but never written: no Windows application takes a TIFF from the
    // clipboard, Photoshop and paint.net included, and it is by far the costliest encoding -- six times the EXR's
    // size for the same values, 66 MB at 4K. The EXR carries those values to Photoshop instead.
    if (type == "image/tiff")
        return false;
#endif
    return native_name(type) != nullptr;
}

bool png_carries_hdr()
{
    // A copy keeps the values above SDR white wherever any application can receive them, since Copy as SDR is
    // already the one for those that cannot. So the PNG carries PQ unless some other encoding delivers HDR to
    // someone: on Linux Krita and GIMP read the EXR, so the PNG is the sRGB rendition for GIMP, Krita and
    // KolourPaint, which ignore its cICP chunk. On macOS Preview shows the PQ PNG as HDR, and on Windows the
    // PNG is the only encoding that reaches another application in HDR at all, since nothing there is known to
    // take the EXR or the TIFF. Readers built on WIC or GDI+ pay for it, Paint among them, which takes the PNG
    // ahead of the bitmap and renders SDR white as 55% gray; Chromium and Explorer's thumbnails read PQ
    // correctly.
#if defined(__linux__)
    return false;
#else
    return true;
#endif
}

optional<bool> own_copy(const ClipboardFile &) { return nullopt; }

} // namespace clipboard_platform
