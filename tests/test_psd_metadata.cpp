//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include <doctest/doctest.h>

#include "imageio/psd.h"

#include "image.h"
#include "imageio/streams.h"
#include "test_support.h"

using namespace hdrview_test;

#include <cmath>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

TEST_CASE("PSDMetadata::color_mode_name is defined for every 16-bit value")
{
    // color_mode is any uint16 the header holds, including the NotSet default of 0xFFFF; the names table
    // has ten entries, so it is not an index to use unchecked
    CHECK(std::string(PSDMetadata::color_mode_name(PSDMetadata::RGB)) == "RGB");
    CHECK(std::string(PSDMetadata::color_mode_name(PSDMetadata::Bitmap)) == "Bitmap");
    CHECK(std::string(PSDMetadata::color_mode_name(PSDMetadata::Lab)) == "Lab");
    CHECK(std::string(PSDMetadata::color_mode_name(PSDMetadata::NotSet)) == "Unknown");

    // counted, so one summary failure stands in for 65536 identical ones
    int bad = 0;
    for (int m = 0; m <= 0xFFFF; ++m)
    {
        auto name = PSDMetadata::color_mode_name((PSDMetadata::ColorMode)m);
        if (!name || std::string(name).empty())
            ++bad;
    }
    CHECK(bad == 0);
}

namespace
{

/// A PSD holding one image resource.
/**
    `declared` is the size the resource block claims, `payload` what the section holds; a truncated or
    hand-edited file has them disagree.
*/
std::string psd_with_resource(uint16_t resource_id, uint32_t declared, const std::string &payload,
                              const std::string &trailing)
{
    std::string res;
    res += "8BIM";
    put<uint16_t>(res, resource_id, Endian::Big);
    res += '\0'; // empty Pascal name, already even with its length byte
    res += '\0';
    put<uint32_t>(res, declared, Endian::Big);
    res += payload;
    if (payload.size() % 2 == 1)
        res += '\0'; // resource data is padded to an even length

    std::string o;
    o += "8BPS";
    put<uint16_t>(o, 1, Endian::Big); // version
    o.append(6, '\0');
    put<uint16_t>(o, 3, Endian::Big); // channels
    put<uint32_t>(o, 1, Endian::Big); // height
    put<uint32_t>(o, 1, Endian::Big); // width
    put<uint16_t>(o, 8, Endian::Big); // depth
    put<uint16_t>(o, 3, Endian::Big); // RGB
    put<uint32_t>(o, 0, Endian::Big); // no color-mode data
    put<uint32_t>(o, (uint32_t)res.size(), Endian::Big);
    o += res;
    o += trailing;
    return o;
}

} // namespace

TEST_CASE("A PSD resource cannot read past the section that contains it")
{
    const std::string xmp = "<?xpacket begin=\"\"?><x:xmpmeta/><?xpacket end=\"w\"?>";

    SUBCASE("an honest resource is read whole")
    {
        std::istringstream is{psd_with_resource(1060, (uint32_t)xmp.size(), xmp, "")};
        PSDMetadata        psd;
        CHECK_NOTHROW(psd.read(is));
        CHECK(std::string(psd.xmp.begin(), psd.xmp.end()) == xmp);
    }

    SUBCASE("a resource claiming more than the section holds does not reach past it")
    {
        // the section ends after `xmp`; what follows is layer and pixel data
        const std::string  secret = std::string(4096, 'P');
        std::istringstream is{psd_with_resource(1060, (uint32_t)(xmp.size() + secret.size()), xmp, secret)};

        PSDMetadata psd;
        try
        {
            psd.read(is);
        }
        catch (const std::exception &)
        {
            // refusing the file outright is a fine answer; swallowing the pixels is not
        }
        CHECK(psd.xmp.size() <= xmp.size());
    }
}

namespace
{

/// \p count bytes of PackBits, the run-length coding PSD uses, as the inverse of what the loader decodes.
std::string pack_bits(const uint8_t *src, size_t count)
{
    std::string out;
    for (size_t i = 0; i < count;)
    {
        size_t run = 1;
        while (i + run < count && run < 128 && src[i + run] == src[i]) ++run;
        if (run >= 3) // a repeat only pays for itself from three bytes up
        {
            out += char(int8_t(1 - int(run)));
            out += char(src[i]);
            i += run;
            continue;
        }
        size_t lit = 1;
        while (i + lit < count && lit < 128 &&
               !(i + lit + 2 < count && src[i + lit] == src[i + lit + 1] && src[i + lit] == src[i + lit + 2]))
            ++lit;
        out += char(int8_t(lit - 1));
        out.append(reinterpret_cast<const char *>(src + i), lit);
        i += lit;
    }
    return out;
}

/// A PSD's header and empty sections, up to and including the composite's compression word.
std::string psd_prologue(int width, int height, uint16_t depth, uint16_t mode, uint16_t channels,
                         uint16_t compression)
{
    std::string o;
    o += "8BPS";
    put<uint16_t>(o, 1, Endian::Big);
    o.append(6, '\0');
    put<uint16_t>(o, channels, Endian::Big);
    put<uint32_t>(o, (uint32_t)height, Endian::Big);
    put<uint32_t>(o, (uint32_t)width, Endian::Big);
    put<uint16_t>(o, depth, Endian::Big);
    put<uint16_t>(o, mode, Endian::Big);
    put<uint32_t>(o, 0, Endian::Big); // no color-mode data
    put<uint32_t>(o, 0, Endian::Big); // no image resources
    put<uint32_t>(o, 0, Endian::Big); // no layers
    put<uint16_t>(o, compression, Endian::Big);
    return o;
}

/// A PSD holding nothing but a header and a composite of \p planes, one plane a channel, row-major.
std::string psd_composite(int width, int height, uint16_t depth, uint16_t mode,
                          const std::vector<std::vector<float>> &planes, uint16_t compression)
{
    std::string o = psd_prologue(width, height, depth, mode, (uint16_t)planes.size(), compression);

    // the samples, big-endian, a whole channel at a time
    std::string raw;
    for (const auto &plane : planes)
        for (float v : plane)
        {
            uint32_t bits;
            memcpy(&bits, &v, 4);
            put<uint32_t>(raw, bits, Endian::Big);
        }

    if (compression == 0)
    {
        o += raw;
        return o;
    }

    // run-length coding puts every row's packed length first, for every channel, then the rows
    const size_t row_bytes = size_t(width) * 4;
    std::string  table, rows;
    for (size_t r = 0; r < planes.size() * size_t(height); ++r)
    {
        auto row = pack_bits(reinterpret_cast<const uint8_t *>(raw.data()) + r * row_bytes, row_bytes);
        put<uint16_t>(table, (uint16_t)row.size(), Endian::Big);
        rows += row;
    }
    return o + table + rows;
}

/// Values spread over positive, negative, zero and well above SDR white, as a 32-bit document's are.
/**
    A plane past the color channels is filled with 1, which leaves the color samples alone: an opaque pixel
    has no white matte mixed into it, and premultiplying it by its alpha is the identity.
*/
std::vector<std::vector<float>> composite_planes(int width, int height, int channels)
{
    std::vector<std::vector<float>> planes;
    for (int c = 0; c < channels; ++c)
    {
        const bool is_alpha = (channels == 2 || channels == 4) && c == channels - 1;

        std::vector<float> plane;
        for (int i = 0; i < width * height; ++i)
            plane.push_back(is_alpha ? 1.f
                            : i % 4 == 3
                                ? float(c) // repeated bytes, so run-length coding has runs to make
                                : (float(i) - 3.f) * 0.75f * float(c + 1));
        planes.push_back(std::move(plane));
    }
    return planes;
}

} // namespace

TEST_CASE("A 32-bit PSD composite decodes, however it is stored")
{
    const int  w = 7, h = 5;
    const auto planes = composite_planes(w, h, 4);

    for (uint16_t compression : {uint16_t(0), uint16_t(1)})
    {
        CAPTURE(compression);
        auto img = load_bytes(psd_composite(w, h, 32, PSDMetadata::RGB, planes, compression), "clipboard.psd");
        REQUIRE(img != nullptr);
        REQUIRE(img->channels.size() == 4);
        CHECK(img->size() == int2{w, h});

        // the samples the file was built from come back, the HDR ones included
        float worst = 0.f;
        for (int c = 0; c < 4; ++c)
        {
            REQUIRE(channel_index(*img, std::string(1, "RGBA"[c])) == c);
            for (int i = 0; i < w * h; ++i) worst = std::max(worst, std::abs(img->channels[c](i) - planes[c][i]));
        }
        CHECK(worst == 0.f); // floats copied, not converted, so nothing but equality will do
    }
}

TEST_CASE("A 32-bit PSD composite's fourth channel is transparency, and the white matte comes back out")
{
    // Photoshop stores a composite's color mixed with white in proportion to what the transparency leaves
    // uncovered, so a pixel of color L under alpha a is written as L*a + 1*(1 - a). These rows are what
    // Photoshop wrote for a document whose layer color was 4.0 under each alpha, confirmed against the
    // 3-channel composite the same document puts on the clipboard, which carries L unmatted.
    const float alphas[] = {1.f, 6.f / 7.f, 4.f / 7.f, 1.f / 7.f};
    const float matted[] = {4.f, 4.f + 1.f / 7.f, 4.f + 3.f / 7.f, 4.f + 6.f / 7.f};
    const float straight = 4.f; // L*a = 4 at every alpha, so L is 4/a

    const int                       w = 4, h = 1;
    std::vector<std::vector<float>> planes;
    for (int c = 0; c < 3; ++c) planes.push_back({matted[0], matted[1], matted[2], matted[3]});
    planes.push_back({alphas[0], alphas[1], alphas[2], alphas[3]});

    auto img = load_bytes(psd_composite(w, h, 32, PSDMetadata::RGB, planes, 0), "matted.psd");
    REQUIRE(img != nullptr);
    REQUIRE(img->channels.size() == 4);

    // the fourth channel is read as transparency rather than left as a fourth color
    CHECK(img->transparency != TransparencyType_None);

    // HDRView premultiplies a straight alpha as it loads, so what lands is L*a, the 4.0 the layer held
    float worst_color = 0.f, worst_alpha = 0.f;
    for (int x = 0; x < w; ++x)
    {
        for (int c = 0; c < 3; ++c) worst_color = std::max(worst_color, std::abs(img->channels[c](x) - straight));
        // alpha is never scaled by itself, whatever is done to the color beside it
        worst_alpha = std::max(worst_alpha, std::abs(img->channels[3](x) - alphas[x]));
    }
    CHECK(worst_color < 2e-6f);
    CHECK(worst_alpha == 0.f);
}

TEST_CASE("Alpha is divided out of a 32-bit PSD before its transfer function is inverted")
{
    // Asked to read the alpha as premultiplied in the encoded space, the loader has to divide it out before
    // inverting the transfer function and put it back after, since EOTF(a*C) is not a*EOTF(C). What makes
    // that visible without computing the curve here is that one color under several alphas has to come back
    // as one color: the samples below hold S*a once the white matte is out, for a single S.
    const float alphas[] = {1.f, 0.5f, 0.25f};
    const float S        = 0.5f;
    const int   w = 3, h = 1;

    // the file stores color matted over white, so hold (S*a - 1)*a + 1, which un-mattes to S*a
    std::vector<float> matted;
    for (float a : alphas) matted.push_back((S * a - 1.f) * a + 1.f);

    std::vector<std::vector<float>> planes;
    for (int c = 0; c < 3; ++c) planes.push_back(matted);
    planes.push_back({alphas[0], alphas[1], alphas[2]});

    ImageLoadOptions opts;
    opts.override_transparency = true;
    opts.transparency_override = TransparencyType_PremultipliedNonLinear;
    opts.override_profile      = true;
    opts.tf_override           = TransferFunction::sRGB;
    opts.gamut_override        = ColorGamut_sRGB_BT709;

    auto img = load_bytes(psd_composite(w, h, 32, PSDMetadata::RGB, planes, 0), "premultiplied.psd", opts);
    REQUIRE(img != nullptr);
    REQUIRE(img->channels.size() == 4);

    // every pixel carried the same color, so dividing each back out by its own alpha must agree
    const float first = img->channels[0](0) / alphas[0];
    float       worst = 0.f;
    for (int c = 0; c < 3; ++c)
        for (int x = 0; x < w; ++x) worst = std::max(worst, std::abs(img->channels[c](x) / alphas[x] - first));
    CHECK(worst < 1e-6f);
}

TEST_CASE("A run-length row's no-op code is skipped, not read as a run")
{
    // PackBits gives -128 no meaning; Photoshop's encoder never emits one, but a decoder taking it for a
    // repeat would consume a byte that is not there and misalign everything after it in the row.
    const float values[] = {1.f, 2.f, 3.f, 4.f};

    std::string row;
    for (float v : values)
    {
        uint32_t bits;
        memcpy(&bits, &v, 4);
        put<uint32_t>(row, bits, Endian::Big);
    }

    std::string packed;
    packed += char(-128);                   // the no-op, which carries nothing after it
    packed += char(int8_t(row.size() - 1)); // then the row, byte for byte
    packed += row;

    // one grayscale row, so the composite is this one packed row behind a two-byte length table
    auto bytes = psd_prologue(4, 1, 32, PSDMetadata::Grayscale, 1, 1);
    put<uint16_t>(bytes, (uint16_t)packed.size(), Endian::Big);
    bytes += packed;

    auto img = load_bytes(bytes, "noop.psd");
    REQUIRE(img != nullptr);
    REQUIRE(img->channels.size() == 1);
    for (int x = 0; x < 4; ++x) CHECK(img->channels[0](x) == values[x]);
}

TEST_CASE("A 32-bit grayscale PSD composite decodes to one channel")
{
    const auto planes = composite_planes(4, 3, 1);
    auto       img    = load_bytes(psd_composite(4, 3, 32, PSDMetadata::Grayscale, planes, 1), "gray.psd");
    REQUIRE(img != nullptr);
    REQUIRE(img->channels.size() == 1);
    float worst = 0.f;
    for (int i = 0; i < 12; ++i) worst = std::max(worst, std::abs(img->channels[0](i) - planes[0][i]));
    CHECK(worst == 0.f);
}

TEST_CASE("Only a 32-bit PSD is taken from stb_image, which decodes the rest")
{
    const auto planes = composite_planes(2, 2, 3);
    for (uint16_t depth : {uint16_t(1), uint16_t(8), uint16_t(16), uint16_t(32)})
    {
        CAPTURE(depth);
        // the header alone decides, so the samples below it need not match the depth
        auto               bytes = psd_composite(2, 2, depth, PSDMetadata::RGB, planes, 0);
        SpanIStream        in{bytes};
        CHECK(is_float_psd_image(in) == (depth == 32));
        CHECK(in.tellg() == 0); // the sniff leaves the stream where the next loader expects it
    }
}

TEST_CASE("A damaged 32-bit PSD composite is refused, not read past")
{
    const int  w = 7, h = 5;
    const auto planes = composite_planes(w, h, 3);

    // the loader itself, since load_image() answers a throwing loader with no image rather than a throw
    auto decode = [](const std::string &bytes)
    {
        SpanIStream in{bytes};
        load_float_psd_image(in, "damaged.psd");
    };

    SUBCASE("a composite shorter than its header says")
    {
        auto bytes = psd_composite(w, h, 32, PSDMetadata::RGB, planes, 0);
        bytes.resize(bytes.size() - 4);
        CHECK_THROWS(decode(bytes));
    }

    SUBCASE("a run-length row claiming more than it holds")
    {
        auto bytes = psd_composite(w, h, 32, PSDMetadata::RGB, planes, 1);
        bytes.resize(bytes.size() - 1);
        CHECK_THROWS(decode(bytes));
    }

    SUBCASE("a compression the composite never uses")
    {
        // 2 and 3 are the ZIP codings, which Photoshop writes for layers but not for a composite
        CHECK_THROWS(decode(psd_composite(w, h, 32, PSDMetadata::RGB, planes, 2)));
    }

    SUBCASE("a color mode the composite is never in")
    {
        CHECK_THROWS(decode(psd_composite(w, h, 32, PSDMetadata::CMYK, planes, 0)));
    }

    SUBCASE("more channels than the bytes behind them could ever fill")
    {
        // 56 channels of 4096 by 4096 is close to 4 GB, and the buffer is sized from the header's count
        // before any of it is read, so the refusal has to come before the allocation. Which complaint it is
        // says whether it did, the way blames_dimensions() reads one in tests/test_loader_limits.cpp.
        std::string why;
        try
        {
            decode(psd_prologue(4096, 4096, 32, PSDMetadata::RGB, 56, 0));
        }
        catch (const std::exception &e)
        {
            why = e.what();
        }
        CHECK(why.find("bytes left can hold") != std::string::npos);
    }
}
