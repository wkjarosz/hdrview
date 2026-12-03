//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file native.cpp
    \author Wojciech Jarosz

    This file implements the system clipboard on macOS, Windows and Linux; see platform.h.

    On macOS, Windows and X11 we use dacap/clip and store each encoded file under the platform's name for its type.
    macOS's pasteboard and X11's selection store those bytes unchanged, so clip's set_data() and get_data() suffice.
    On Windows clip opens the clipboard, and we transfer the bytes through the Win32 API, for the reason given at
    put_bytes(). clip does not support Wayland, so there wayland.cpp implements HDRView's own data source, which
    offers every encoding at once and lists what another application offered.
*/

#include "clipboard/platform.h"

#include <algorithm>
#include <clip.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX before windows.h, whose min/max macros would otherwise shadow std::min/std::max
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h> // for the compound file of Photoshop's OLE embedding; see psd_of_ole()
#endif

#if defined(__linux__)
#include "clipboard/wayland.h"
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WAYLAND
#include <GLFW/glfw3native.h>
#endif

using namespace std;

namespace
{

/// A clipboard format HDRView reads, as a MIME type and the platform's name for it.
struct Format
{
    const char *mime;
    const char *native;
};
// We try these in order when reading, except on macOS (see formats_to_try()). A TIFF can store floats, and every
// application labels a PNG correctly, although it is at most 16-bit. The EXR comes last: it stores floats too, but an
// application that renders every format it offers from one 8-bit image, such as Krita, stores linear 8-bit values in
// it, which quantize the shadows far more coarsely than the same 8 bits through the PNG's sRGB transfer function.
// Qt's and gdk-pixbuf's readers both request "image/x-exr", the registered type. Krita offers an EXR under its own
// spelling, "image/exr", which we recognize only when reading.
#if defined(__APPLE__)
const Format k_formats[] = {
    {"image/tiff", "public.tiff"}, {"image/png", "public.png"}, {"image/x-exr", "com.ilm.openexr-image"}};
#elif defined(_WIN32)
// Here the EXR comes first: no Windows application offers one, so the only EXR on the clipboard is HDRView's own,
// and it stores the values exactly where the PQ PNG quantizes them. Photoshop reads either and preserves values above
// SDR white. We read a TIFF but never write one, for the reason given in encodings(). No application registers a
// name for EXR, so we use its MIME type, which HDRView's own copies read back. The PSD follows, since it is the only
// format Photoshop offers that preserves a 32-bit document's values: its DIB is 24 bpp for any document, and it
// offers no file format. Photoshop leaves alpha out of the composite it embeds, so we still try the formats after
// the PSD. The bitmap comes last, as a BMP file, since many applications and the Print Screen key offer only that.

/// Photoshop's OLE embedding: a compound file whose CONTENTS stream is the PSD; see psd_of_ole().
constexpr const char *k_ole_native = "Native";
/// Windows's own bitmap format, which has a predefined identifier rather than a registered name; see format_id().
constexpr const char *k_cf_dib = "CF_DIB";

const Format k_formats[] = {{"image/x-exr", "image/x-exr"},
                            {"image/tiff", "TIFF"},
                            {"image/vnd.adobe.photoshop", k_ole_native},
                            {"image/png", "PNG"},
                            {"image/bmp", k_cf_dib}};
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
#endif

#if defined(_WIN32)
/// The clipboard format Windows registers for \p name, the same in every process, or CF_DIB for k_cf_dib.
UINT format_id(const char *name) { return strcmp(name, k_cf_dib) == 0 ? CF_DIB : RegisterClipboardFormatA(name); }

/// The PSD inside \p ole, Photoshop's OLE embedding, or nothing when it holds none.
/**
    Photoshop offers a compound file under "Native" and "Embed Source", and its CONTENTS stream is the PSD. That PSD
    is the only encoding Photoshop puts on the clipboard that preserves a 32-bit document's values; the others are
    8-bit DIBs. We read it through the structured storage API, since a compound file's streams are not contiguous.
*/
optional<string> psd_of_ole(const string &ole)
{
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, ole.size());
    if (!mem)
        return nullopt;
    if (void *dst = GlobalLock(mem))
    {
        memcpy(dst, ole.data(), ole.size());
        GlobalUnlock(mem);
    }

    ILockBytes *bytes = nullptr;
    // with TRUE, releasing the ILockBytes frees the block
    if (FAILED(CreateILockBytesOnHGlobal(mem, TRUE, &bytes)))
    {
        GlobalFree(mem);
        return nullopt;
    }

    optional<string> psd;
    IStorage        *storage = nullptr;
    if (SUCCEEDED(StgOpenStorageOnILockBytes(bytes, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &storage)))
    {
        IStream *stream = nullptr;
        if (SUCCEEDED(storage->OpenStream(L"CONTENTS", nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
        {
            STATSTG stat{};
            if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 26 &&
                stat.cbSize.QuadPart < (1ull << 31))
            {
                string out(size_t(stat.cbSize.QuadPart), '\0');
                ULONG  got = 0;
                if (SUCCEEDED(stream->Read(out.data(), ULONG(out.size()), &got)) && got == out.size() &&
                    out.compare(0, 4, "8BPS") == 0)
                    psd = std::move(out);
            }
            stream->Release();
        }
        storage->Release();
    }
    bytes->Release();
    return psd;
}

/// A BMP file's bitmap as the clipboard stores it: the bytes, and the format that matches their header.
struct Bitmap
{
    UINT   format = CF_DIB;
    string bytes;
};

/// \p bmp, a BMP file, as the clipboard stores its bitmap: the file without its 14-byte header.
/**
    CF_DIB carries only a BITMAPINFOHEADER, under which BI_RGB leaves a 32-bit bitmap's fourth byte undefined, so
    alpha requires CF_DIBV5, whose mask identifies the alpha byte. stb writes a BITMAPINFOHEADER for an image without
    alpha and a BITMAPV4HEADER for one with alpha. A V4 header is a BITMAPV5HEADER without its last 16 bytes, so we
    append those to obtain a CF_DIBV5. Windows synthesizes each of the two formats from the other, so readers of
    either format receive the bitmap.
*/
Bitmap bitmap_of_bmp(const string &bmp)
{
    if (bmp.size() <= 14 + 40)
        return {};
    const string dib = bmp.substr(14);
    uint32_t     header;
    memcpy(&header, dib.data(), 4);
    if (header != 108 && header != 124)
        return {CF_DIB, dib};

    string v5 = header == 124 ? dib : dib.substr(0, 108) + string(16, '\0') + dib.substr(108);
    // stb leaves the color space zero, which is not a valid LCS value; the clipboard's bitmap is sRGB
    const uint32_t size = 124, srgb = 0x73524742 /* LCS_sRGB */, intent = LCS_GM_IMAGES;
    memcpy(&v5[0], &size, 4);
    memcpy(&v5[56], &srgb, 4);
    memcpy(&v5[108], &intent, 4);
    return {CF_DIBV5, v5};
}

/// The BMP file for \p dib, a bitmap as CF_DIB stores it, with its 14-byte file header restored.
string bmp_of_dib(const string &dib)
{
    if (dib.size() < 40)
        return {}; // shorter than any header except the OS/2 one, which current applications do not write
    auto u32 = [&](size_t at)
    {
        uint32_t v;
        memcpy(&v, dib.data() + at, 4);
        return v;
    };
    uint16_t bits;
    memcpy(&bits, dib.data() + 14, 2);
    const uint32_t header = u32(0), compression = u32(16), colors = u32(32);

    // the pixels follow the header, the color masks after a 40-byte header, and any palette
    size_t offset = 14 + header;
    if (header == 40 && compression == BI_BITFIELDS)
        offset += 12;
    offset += 4 * size_t(colors ? colors : (bits <= 8 ? 1u << bits : 0u));

    string         bmp(14, '\0');
    const uint32_t size = uint32_t(bmp.size() + dib.size()), pixels = uint32_t(offset);
    bmp[0] = 'B';
    bmp[1] = 'M';
    memcpy(&bmp[2], &size, 4);
    memcpy(&bmp[10], &pixels, 4);
    return bmp + dib;
}

/// Put \p bytes on the clipboard, which the caller has opened, under the format Windows registers for \p native.
/**
    On Windows, clip's set_data() prefixes a custom format's bytes with their length, since GlobalSize() may exceed
    the size written, and only clip removes that prefix again. The names here denote bare files (clip's own image
    path writes "PNG" as one), so we write the bytes ourselves. Any excess that GlobalSize() reports is harmless,
    since every decoder stops at the end of the image.
*/
bool put_bytes(clip::lock &, const char *native, const string &bytes)
{
    // we store a BMP as its bitmap, under the bitmap format that matches its header
    const UINT    named  = format_id(native);
    const Bitmap  bitmap = named == CF_DIB ? bitmap_of_bmp(bytes) : Bitmap{};
    const UINT    format = named == CF_DIB ? bitmap.format : named;
    const string &stored = named == CF_DIB ? bitmap.bytes : bytes;
    HANDLE        handle = GlobalAlloc(GMEM_MOVEABLE, stored.size());
    if (!format || !handle)
        return false;
    if (void *dst = GlobalLock(handle))
    {
        memcpy(dst, stored.data(), stored.size());
        GlobalUnlock(handle);
    }
    // on success the clipboard owns the block and frees it
    if (SetClipboardData(format, handle))
        return true;
    GlobalFree(handle);
    return false;
}

/// The file the open clipboard stores under the format registered for \p native, or nothing if it stores none.
/**
    Throws when the clipboard offers the format but returns no data for it.
*/
optional<string> get_bytes(const clip::lock &, const char *native)
{
    UINT format = format_id(native);
    // CF_DIBV5 preserves the alpha that the CF_DIB Windows synthesizes from it leaves undefined
    if (format == CF_DIB && IsClipboardFormatAvailable(CF_DIBV5))
        format = CF_DIBV5;
    if (!format || !IsClipboardFormatAvailable(format))
        return nullopt;
    HANDLE      handle = GetClipboardData(format);
    const void *src    = handle && GlobalSize(handle) ? GlobalLock(handle) : nullptr;
    if (!src)
        throw runtime_error(fmt::format("the clipboard offers {} but gave no data for it", native));
    string bytes(static_cast<const char *>(src), GlobalSize(handle));
    GlobalUnlock(handle);
    if (format == CF_DIB || format == CF_DIBV5)
        bytes = bmp_of_dib(bytes);
    // Photoshop's is a compound file whose CONTENTS stream is the image; other applications store embedded objects
    // under the same name, which we cannot read
    else if (strcmp(native, k_ole_native) == 0)
        return psd_of_ole(bytes);
    if (bytes.empty())
        throw runtime_error("the clipboard's bitmap is too short to hold one");
    return bytes;
}

/// Whether the open clipboard stores the format registered for \p native.
/**
    We check only the name, so this may return true where a read finds nothing: any application's OLE object is
    stored under "Native", and only get_bytes() determines whether it is Photoshop's. Reading the object to be sure
    would copy megabytes each time the window regains focus, when holds_image() calls this.
*/
bool has_bytes(const clip::lock &, const char *native)
{
    const UINT format = format_id(native);
    return format && IsClipboardFormatAvailable(format);
}
#else
/// Put \p bytes on the pasteboard or selection under the type clip registers for \p native.
/**
    macOS's pasteboard and X11's selection store a named type's bytes unchanged, so clip's own call suffices.
*/
bool put_bytes(clip::lock &lock, const char *native, const string &bytes)
{
    return lock.set_data(clip::register_format(native), bytes.data(), bytes.size());
}

/// The bytes the pasteboard or selection stores under the type registered for \p native, or nothing.
/**
    Throws when it offers the type but returns no data for it.
*/
optional<string> get_bytes(const clip::lock &lock, const char *native)
{
    const clip::format format = clip::register_format(native);
    if (!lock.is_convertible(format))
        return nullopt;
    string bytes(lock.get_data_length(format), '\0');
    if (bytes.empty() || !lock.get_data(format, bytes.data(), bytes.size()))
        throw runtime_error(fmt::format("the clipboard offers {} but gave no data for it", native));
    return bytes;
}

/// Whether the pasteboard or selection stores the type clip registers for \p native.
bool has_bytes(const clip::lock &lock, const char *native)
{
    return lock.is_convertible(clip::register_format(native));
}
#endif

/// k_formats in the order a read tries them.
/**
    On macOS, the types the copying application declared come first, in its order, which lists its richest type
    first. macOS converts any image to a TIFF on request, which would otherwise come before the application's own PNG
    or EXR. That conversion still lets us read an image offered only in a format we do not request, such as a JPEG.
*/
vector<const Format *> formats_to_try()
{
    vector<const Format *> order;
#if defined(__APPLE__)
    for (const auto &type : clipboard_platform::declared_pasteboard_types())
        for (const auto &f : k_formats)
            if (type == f.native && std::find(order.begin(), order.end(), &f) == order.end())
                order.push_back(&f);
#endif
    for (const auto &f : k_formats)
        if (std::find(order.begin(), order.end(), &f) == order.end())
            order.push_back(&f);
    return order;
}

/// The first of formats_to_try() that the clipboard offers and returns data for.
/**
    If a format is offered but returns no data, we try the next. If no later format succeeds, the read failed rather
    than finding the clipboard empty, since the clipboard offered an image or could not be opened.
*/
ClipboardRead read_through_clip()
{
    ClipboardRead read;
    try
    {
        clip::lock lock;
        if (!lock.locked())
            throw runtime_error("another application is holding it open");

        for (const Format *f : formats_to_try())
        {
            try
            {
                if (auto bytes = get_bytes(lock, f->native))
                {
                    read.file   = ClipboardFile{f->mime, std::move(*bytes)};
                    read.failed = false;
                    return read;
                }
            }
            catch (const exception &e)
            {
                spdlog::warn("Could not read the system clipboard's {}: {}", f->mime, e.what());
                read.failed = true;
            }
        }
        if (read.failed)
            spdlog::error("Could not read the system clipboard's image.");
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
    // early, so the data device receives the selection made before the first read
    if (on_wayland())
        clipboard_wayland::start();
#endif
}

bool write(const vector<ClipboardFile> &files)
{
#if defined(__linux__)
    // every encoding at once, so each application reads the one it supports
    if (on_wayland())
        return clipboard_wayland::write(files);
#endif
    try
    {
        clip::lock lock;
        if (!lock.locked() || !lock.clear())
            return false;
        bool wrote = false;
        for (const auto &file : files)
        {
            // we skip a format the platform has no name for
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
        // the best type the selection offers, which it lists before any is requested
        ClipboardRead read;
        if (const Format *f = offered_format())
        {
            // offered but not received means the read failed, not that the clipboard has no image
            read.file   = clipboard_wayland::read(f->mime);
            read.failed = !read.file;
        }
        return done(std::move(read));
    }
#endif
    done(read_through_clip());
}

// both clipboards in this file can be queried without a read; only the browsers' cannot
bool can_ask() { return true; }

bool holds_image()
{
#if defined(__linux__)
    if (on_wayland())
        return offered_format() != nullptr;
#endif
    // The query waits on the application that copied last on X11, and on Windows it opens the clipboard, which locks
    // out every other application meanwhile; clipboard.cpp queries only when the window regains focus. We assume that
    // a clipboard we cannot query may hold an image, as we do for the browsers'.
    try
    {
        clip::lock lock;
        if (!lock.locked())
            return true;
        for (const auto &f : k_formats)
            if (has_bytes(lock, f.native))
                return true;
        return false;
    }
    catch (const exception &e)
    {
        spdlog::debug("Could not ask the system clipboard what it holds: {}", e.what());
        return true;
    }
}

ClipboardEncodings encodings()
{
    // see ClipboardEncodings for which applications read which encoding
    ClipboardEncodings carried;
    carried.exr = true;
#if defined(_WIN32)
    // no TIFF, since Windows applications, Photoshop and paint.net included, do not read one from the clipboard
    carried.png_pq = carried.bitmap = true;
#elif defined(__APPLE__)
    carried.tiff = carried.png_pq = true;
#else
    carried.tiff = true;
#endif
    return carried;
}

optional<bool> own_copy(const ClipboardFile &) { return nullopt; }

} // namespace clipboard_platform
