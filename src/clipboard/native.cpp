//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

/** \file native.cpp
    \author Wojciech Jarosz

    The system clipboard on macOS, Windows and Linux: see platform.h.

    dacap/clip reaches it on macOS, Windows and X11, passing each encoded file under the name the platform gives that
    file type. macOS's pasteboard and X11's selection carry those bytes as they are, so clip's own set_data() and
    get_data() do; Windows is addressed through the platform directly, for the reason put_bytes() gives, with clip
    opening the clipboard. On Wayland, where clip has no access, wayland.cpp owns a data source of HDRView's own,
    which carries every encoding at once and can say what another application offered.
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

#include <objbase.h> // the compound file Photoshop's OLE embedding is; see psd_of_ole()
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
// A read takes them in this order, except on macOS (see formats_to_try()): a TIFF can hold floats, a PNG is at most
// 16-bit but is the one every application labels correctly, and an EXR comes last. An EXR holds floats too, but an
// application that renders every format it offers from one 8-bit image -- Krita does -- puts linear 8-bit values in
// it, which quantize the shadows far more coarsely than the same 8 bits through the PNG's sRGB curve.
// Qt's and gdk-pixbuf's readers both ask for "image/x-exr", the registered type; Krita offers an EXR under
// "image/exr", its own spelling, which only a read has to recognize.
#if defined(__APPLE__)
const Format k_formats[] = {
    {"image/tiff", "public.tiff"}, {"image/png", "public.png"}, {"image/x-exr", "com.ilm.openexr-image"}};
#elif defined(_WIN32)
// The EXR leads here, unlike elsewhere: no Windows application offers one, so the only EXR on the clipboard is
// HDRView's own, and it holds the values exactly where the PQ PNG quantizes them. Photoshop takes either and
// keeps the values above SDR white. A TIFF is read but never written, for the reason encodings() gives, and no
// application registers a name for EXR, so its MIME type stands in, which HDRView's own copies read back. The
// PSD follows, as the only thing Photoshop offers that keeps a 32-bit document's values: its DIB is 24 bpp
// whatever the document, and it offers no file format at all. It carries no transparency either, Photoshop
// leaving alpha out of the composite it embeds, so the formats after it still earn their place. The bitmap
// comes last, as a BMP file: many applications, and the Print Screen key, offer nothing else.

/// Photoshop's OLE embedding: a compound file whose CONTENTS stream is the PSD; see psd_of_ole().
constexpr const char *k_ole_native = "Native";
/// Windows's own bitmap format, which has an identifier of its own rather than a registered name; see format_id().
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
/// The clipboard format Windows gives \p name, one identifier per name for every process, or its own for k_cf_dib.
UINT format_id(const char *name) { return strcmp(name, k_cf_dib) == 0 ? CF_DIB : RegisterClipboardFormatA(name); }

/// The PSD inside \p ole, Photoshop's OLE embedding, or nothing when it holds none.
/**
    What Photoshop offers under "Native" and "Embed Source" is a compound file, not an image, and its CONTENTS
    stream is the PSD. That PSD is the only encoding Photoshop puts on the clipboard that keeps a 32-bit
    document's values, every other one it offers being an 8-bit DIB. The reading is left to the storage layer,
    since a compound file's streams are not contiguous.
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
    // TRUE hands the block over, so releasing the ILockBytes frees it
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

/// A BMP file's bitmap as the clipboard holds it: the bytes, and the format whose header they suit.
struct Bitmap
{
    UINT   format = CF_DIB;
    string bytes;
};

/// \p bmp, a BMP file, as the clipboard holds its bitmap: the file less its 14-byte header, under a fitting format.
/**
    CF_DIB carries a BITMAPINFOHEADER and nothing else, and under one BI_RGB leaves a 32-bit bitmap's fourth byte
    undefined, so alpha needs CF_DIBV5, whose mask names the byte holding it. stb writes a BITMAPINFOHEADER for an
    image without alpha and a BITMAPV4HEADER for one with it, and a V4 header is a BITMAPV5HEADER less its last 16
    bytes, so completing it is all CF_DIBV5 asks. Windows synthesizes each of the pair from the other, so offering
    one reaches the readers that want either.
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
    // stb leaves the color space zero, which names none of Windows's; the clipboard's bitmap is sRGB
    const uint32_t size = 124, srgb = 0x73524742 /* LCS_sRGB */, intent = LCS_GM_IMAGES;
    memcpy(&v5[0], &size, 4);
    memcpy(&v5[56], &srgb, 4);
    memcpy(&v5[108], &intent, 4);
    return {CF_DIBV5, v5};
}

/// The BMP file holding \p dib, a bitmap as CF_DIB holds it, with its 14-byte file header put back in front.
string bmp_of_dib(const string &dib)
{
    if (dib.size() < 40)
        return {}; // shorter than any header but the OS/2 one, which no current application writes
    auto u32 = [&](size_t at)
    {
        uint32_t v;
        memcpy(&v, dib.data() + at, 4);
        return v;
    };
    uint16_t bits;
    memcpy(&bits, dib.data() + 14, 2);
    const uint32_t header = u32(0), compression = u32(16), colors = u32(32);

    // the pixels follow the header, the color masks a 40-byte one leaves after itself, and any palette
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

/// Put \p bytes on the clipboard, open and owned by the caller, under the format Windows gives \p native.
/**
    Windows is the one platform clip's set_data() cannot carry a file to: it prefixes a custom format's bytes with
    their length, since GlobalSize() may exceed what was written, and only another clip strips that again. The names
    here stand for bare files -- clip's own image path writes "PNG" as one -- so HDRView writes the bytes itself.
    The slack GlobalSize() may leave is harmless to a file: every decoder stops at the end of the image.
*/
bool put_bytes(clip::lock &, const char *native, const string &bytes)
{
    // a BMP goes on as the bitmap it holds, under whichever of the two bitmap formats its header suits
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
    // the clipboard owns the block once this succeeds, and frees it itself
    if (SetClipboardData(format, handle))
        return true;
    GlobalFree(handle);
    return false;
}

/// What the clipboard, open, holds under the format Windows gives \p native, as a file, or nothing if it holds none.
/**
    Throws when the clipboard offers the format but does not hand its data over.
*/
optional<string> get_bytes(const clip::lock &, const char *native)
{
    UINT format = format_id(native);
    // the bitmap under CF_DIBV5 keeps the alpha the CF_DIB Windows synthesizes beside it leaves undefined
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
    // Photoshop's is a compound file whose CONTENTS stream is the image; another application's embedded object
    // goes under the same name, and holds nothing this can read
    else if (strcmp(native, k_ole_native) == 0)
        return psd_of_ole(bytes);
    if (bytes.empty())
        throw runtime_error("the clipboard's bitmap is too short to hold one");
    return bytes;
}

/// Whether the clipboard, open, holds the format Windows gives \p native.
/**
    The name is all this asks after, so it can say yes where a read finds nothing: any application's OLE object
    answers to "Native", and only get_bytes() discovers that one is not Photoshop's. Reading the blob to be sure
    would cost megabytes every time the window regains focus, which is the only thing that asks.
*/
bool has_bytes(const clip::lock &, const char *native)
{
    const UINT format = format_id(native);
    return format && IsClipboardFormatAvailable(format);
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
/**
    Throws when it offers the type but does not hand its data over.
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

/// Whether the pasteboard or selection holds the type clip gives \p native.
bool has_bytes(const clip::lock &lock, const char *native)
{
    return lock.is_convertible(clip::register_format(native));
}
#endif

/// k_formats in the order a read tries them.
/**
    On macOS, those the copying application put on the pasteboard come first, in its order, which lists its richest
    type first. macOS converts any image to a TIFF on request, and that conversion would otherwise win over the
    application's own PNG or EXR; it remains the way to read an image offered only in a format HDRView does not ask
    for, such as a JPEG.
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

/// What the clipboard holds: the first of formats_to_try() it offers and hands over.
/**
    A format offered but not handed over gives way to the next, and if none follows, the read failed: the clipboard
    held an image, or was never opened, and either way did not say it holds none.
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
        {
            // offered but not received: a read that failed, not a clipboard without an image
            read.file   = clipboard_wayland::read(f->mime);
            read.failed = !read.file;
        }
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
    // other application out of it meanwhile; clipboard.cpp asks only as the window regains focus. A clipboard that
    // cannot be asked might hold one, as the browsers' always might.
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
    // see ClipboardEncodings for which application takes which
    ClipboardEncodings carried;
    carried.exr = true;
#if defined(_WIN32)
    // no TIFF, which no Windows application takes from the clipboard, Photoshop and paint.net included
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
