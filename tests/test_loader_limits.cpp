//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

// Loaders size their buffers from the header, so a file declaring billions of pixels costs the memory or the
// decode time whether or not the pixels are there. The headers below came from the fuzzer.

#include <doctest/doctest.h>

#include "common.h"
#include "image.h"
#include "imageio/dds.h"
#include "imageio/image_loader.h"
#include "imageio/psd.h"
#include "imageio/qoi.h"
#include "imageio/raw.h"
#include "imageio/stb.h"

#include "test_log_capture.h"
#include "test_zip.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <set>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace hdrview_test;

namespace
{

/// An istream over bytes that hands them out a small window at a time, counting how many it delivers.
class WindowedIStream : public std::istream
{
public:
    explicit WindowedIStream(const std::string &bytes) : std::istream{nullptr}, m_buf{bytes} { rdbuf(&m_buf); }

    size_t delivered() const { return m_buf.delivered; }

private:
    struct Buf : std::streambuf
    {
        const std::string &bytes;
        size_t             base      = 0; ///< offset of the current window
        size_t             delivered = 0;

        explicit Buf(const std::string &b) : bytes{b} {}

        size_t pos() const { return base + size_t(gptr() - eback()); }

        void window_at(size_t p, size_t len)
        {
            base   = p;
            auto w = const_cast<char *>(bytes.data()) + p;
            setg(w, w, w + len);
        }

        int_type underflow() override
        {
            const size_t p = pos();
            if (p >= bytes.size())
                return traits_type::eof();
            const size_t len = std::min<size_t>(4096, bytes.size() - p);
            delivered += len;
            window_at(p, len);
            return traits_type::to_int_type(*gptr());
        }

        pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode) override
        {
            const off_type p = dir == std::ios_base::beg   ? off
                               : dir == std::ios_base::cur ? off_type(pos()) + off
                                                           : off_type(bytes.size()) + off;
            if (p < 0 || p > off_type(bytes.size()))
                return pos_type(off_type(-1));
            window_at(size_t(p), 0);
            return pos_type(p);
        }

        pos_type seekpos(pos_type p, std::ios_base::openmode which) override
        { return seekoff(off_type(p), std::ios_base::beg, which); }
    };

    Buf m_buf;
};

std::string as_stream_contents(const std::vector<uint8_t> &bytes)
{
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

/// A QOI header declaring \p w by \p h. Big-endian dimensions at bytes 4..12, then channels and colorspace.
std::string qoi_header(uint32_t w, uint32_t h)
{
    std::vector<uint8_t> v{'q', 'o', 'i', 'f'};
    put(v, w, Endian::Big);
    put(v, h, Endian::Big);
    v.push_back(4); // channels
    v.push_back(0); // colorspace
    v.resize(v.size() + 32, 0);
    return as_stream_contents(v);
}

/// A DDS header declaring \p w by \p h, complete enough that the parse reaches the dimensions.
/**
    DDS_HEADER layout: size, flags, height, width at 4..20, and the 32-byte DDS_PIXELFORMAT at 76.
*/
std::string dds_header(uint32_t w, uint32_t h)
{
    std::vector<uint8_t> v(128, 0);
    auto                 put_le32 = [&v](size_t off, uint32_t x) { patch(v, off, x); };

    v[0] = 'D';
    v[1] = 'D';
    v[2] = 'S';
    v[3] = ' ';
    put_le32(4, 124);    // dwSize
    put_le32(8, 0x1007); // caps | height | width | pixelformat
    put_le32(12, h);     // dwHeight
    put_le32(16, w);     // dwWidth
    put_le32(76, 32);    // ddspf.dwSize
    put_le32(80, 0x41);  // ddspf.dwFlags: RGB | alpha
    put_le32(88, 32);    // ddspf.dwRGBBitCount
    put_le32(92, 0x00ff0000);
    put_le32(96, 0x0000ff00);
    put_le32(100, 0x000000ff);
    put_le32(104, 0xff000000);
    put_le32(108, 0x1000); // dwCaps: texture

    v.resize(256, 0); //< a little pixel data, so nothing stops short of the header
    return as_stream_contents(v);
}

/// A GIF87a header declaring \p w by \p h. Little-endian 16-bit dimensions at bytes 6..10.
std::string gif_header(uint16_t w, uint16_t h)
{
    std::vector<uint8_t> v{'G', 'I', 'F', '8', '7', 'a'};
    v.insert(v.end(), {uint8_t(w), uint8_t(w >> 8), uint8_t(h), uint8_t(h >> 8)});
    v.insert(v.end(), {0xF7, 0x00, 0x00});
    v.resize(v.size() + 768, 0); // global color table
    return as_stream_contents(v);
}

/// A 32-bit RGB PSD header declaring \p w by \p h, which is the shape Photoshop's clipboard embedding has.
std::string psd_header(uint32_t w, uint32_t h)
{
    std::vector<uint8_t> v{'8', 'B', 'P', 'S'};
    put(v, uint16_t(1), Endian::Big); // version
    v.resize(v.size() + 6, 0);        // reserved
    put(v, uint16_t(3), Endian::Big); // channels
    put(v, h, Endian::Big);
    put(v, w, Endian::Big);
    put(v, uint16_t(32), Endian::Big); // depth
    put(v, uint16_t(3), Endian::Big);  // RGB
    return as_stream_contents(v);
}

/// Why \p loader refused \p bytes, or an empty string if it didn't refuse.
/**
    These headers are truncated, so a loader skipping the dimension check still fails, just later and for a
    different reason.
*/
template <typename Loader>
std::string rejection_reason(Loader &&loader, const std::string &bytes, const char *filename)
{
    std::istringstream is(bytes, std::ios::binary);
    try
    {
        loader(is, filename, ImageLoadOptions{});
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}

/// Whether \p reason is the dimension check's complaint and not a later decode failure.
bool blames_dimensions(const std::string &reason) { return reason.find("implausibly large") != std::string::npos; }

} // namespace

TEST_CASE("A zip entry declaring more than the archive holds is skipped before it is allocated for")
{
    // A zip entry is read whole into memory, sized from what the archive's directory claims. A claim the
    // stored bytes cannot back costs that memory, and the time to fill it, before anything looks at it.
    const std::string manifest = R"({"type": "HDRView session"})";

    SUBCASE("an honest archive is untouched")
    {
        const std::string zip = zip_bytes({{"manifest.json", manifest}});

        auto found = zip_root_entries_with_suffix(zip, ".json");
        REQUIRE(found.size() == 1);
        CHECK(found[0].first == "manifest.json");
        CHECK(found[0].second == manifest);

        auto one = zip_extract_entry(zip, "manifest.json");
        REQUIRE(one.has_value());
        CHECK(*one == manifest);
    }

    SUBCASE("a ratio no deflate stream could produce is refused before extraction is attempted")
    {
        std::string zip = zip_bytes({{"manifest.json", manifest}});
        // well past deflate's 1032:1 ceiling, but small enough that a build without the guard wastes the
        // allocation instead of exhausting the machine
        declare_uncompressed_size(zip, 64u << 20);

        {
            LogCapture log;
            CHECK(zip_root_entries_with_suffix(zip, ".json").empty());
            CHECK(log.saw("Skipping zip entry 'manifest.json'"));
        }
        {
            LogCapture log;
            CHECK_FALSE(zip_extract_entry(zip, "manifest.json").has_value());
            CHECK(log.saw("Skipping zip entry 'manifest.json'"));
        }
    }

    SUBCASE("the ratio and the absolute bound are both enforced, and neither rejects a real entry")
    {
        // an ordinary entry, and one compressed as hard as deflate can manage
        CHECK(zip_entry_size_is_plausible(1024, 512, "ordinary"));
        CHECK(zip_entry_size_is_plausible(1032 * 4096, 4096, "maximally compressible"));
        // a stored (ratio 1) entry of any workable size, and an empty one
        CHECK(zip_entry_size_is_plausible(64 * 1024 * 1024, 64 * 1024 * 1024, "stored"));
        CHECK(zip_entry_size_is_plausible(0, 2, "empty"));

        // beyond what deflate can expand to, however large the archive says it is
        CHECK_FALSE(zip_entry_size_is_plausible(1033 * 4096, 4096, "past the ratio"));
        CHECK_FALSE(zip_entry_size_is_plausible(1ull << 40, 8, "wildly past the ratio"));
        // and a genuinely compressible bomb, which the ratio test alone would let through
        CHECK_FALSE(zip_entry_size_is_plausible(8ull << 30, 8ull << 20, "decompression bomb"));
    }
}

TEST_CASE("check_image_dimensions accepts real sizes and rejects degenerate ones")
{
    CHECK_NOTHROW(check_image_dimensions(1, 1, "test"));
    CHECK_NOTHROW(check_image_dimensions(1920, 1080, "test"));
    CHECK_NOTHROW(check_image_dimensions(16384, 16384, "test")); //< a large but ordinary EXR

    CHECK_THROWS_AS(check_image_dimensions(0, 16, "test"), std::invalid_argument);
    CHECK_THROWS_AS(check_image_dimensions(16, 0, "test"), std::invalid_argument);
    CHECK_THROWS_AS(check_image_dimensions(-1, 16, "test"), std::invalid_argument);
}

TEST_CASE("Loaders reject implausible dimensions before decoding")
{
    // the four headers the fuzzer found, each declaring a canvas nothing could display
    using Loader = std::vector<ImagePtr> (*)(std::istream &, std::string_view, const ImageLoadOptions &);
    const struct
    {
        Loader      loader;
        std::string header;
        const char *name;
    } bombs[] = {
        {load_qoi_image, qoi_header(4, 16776963), "4x16776963.qoi"},
        {load_dds_image, dds_header(4294967295u, 4294967295u), "4294967295x4294967295.dds"},
        {load_stb_image, gif_header(19789, 19789), "19789x19789.gif"},
        {load_stb_image, gif_header(7850, 57457), "7850x57457.gif"},
        // a composite that size would be allocated for before a single byte of it was read
        {load_float_psd_image, psd_header(4294967295u, 4294967295u), "4294967295x4294967295.psd"},
    };

    for (const auto &bomb : bombs)
    {
        const auto reason = rejection_reason(bomb.loader, bomb.header, bomb.name);
        CAPTURE(bomb.name);
        CAPTURE(reason);
        CHECK(blames_dimensions(reason));
    }
}

#ifdef HDRVIEW_TEST_ARTIFACTS_DIR
TEST_CASE("A file that only LibRaw claims is declined when too little data backs it")
{
    // LibRaw's sniff is a full parse, and its parser reads this corrupted PNG as a 3072x2047 sensor: 6.3
    // megapixels from 156 bytes, which it would then demosaic. The dimensions look ordinary, so what gives it
    // away is the ratio of declared pixels to bytes present.
    std::ifstream f(std::string(HDRVIEW_TEST_ARTIFACTS_DIR) + "/libraw-claims-this-png.bin", std::ios::binary);
    REQUIRE(f.good());
    CHECK_FALSE(is_raw_image(f));
}
#endif

TEST_CASE("No loader reads much more than a header to decide a file is not its own")
{
    // load_image() asks every registered loader in turn, so one whose check reads the whole file makes every
    // file a later loader claims cost that much more to open. Noise is claimed by none of them.
    std::string bytes(8u << 20, '\0');
    uint32_t    state = 12345;
    for (auto &b : bytes)
    {
        state = state * 1664525u + 1013904223u;
        b     = char(state >> 24);
    }

    WindowedIStream is{bytes};
    CHECK(load_image(is, "noise.bin").empty());
    CHECK_MESSAGE(is.delivered() < bytes.size() / 16, "the loaders read ", is.delivered(), " of ", bytes.size(),
                  " bytes");
}

TEST_CASE("Every loadable extension belongs to exactly one named format")
{
    // the open dialog offers each format as a filter of its own, so an extension in two would appear in both
    std::set<std::string> seen;
    for (const auto &group : Image::loadable_format_groups())
    {
        const std::string &name       = group.first;
        const auto        &extensions = group.second;
        CAPTURE(name);
        CHECK(!name.empty());
        CHECK(!extensions.empty());
        for (const auto &ext : extensions)
        {
            CAPTURE(ext);
            CHECK(seen.insert(ext).second);
            CHECK(ext == to_lower(ext));
            CHECK(ext.find('.') == std::string::npos);
        }
    }
}
