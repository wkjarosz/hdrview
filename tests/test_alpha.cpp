//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include <doctest/doctest.h>

#include "colorspace.h"
#include "image.h"
#include "imageio/alpha.h"
#include "imageio/exr.h"
#include "imageio/image_loader.h"
#include "imageio/png.h"
#include "imageio/qoi.h"
#include "imageio/stb.h"

#include "new_image.h"
#include "test_support.h"

#include <functional>
#include <sstream>
#include <vector>

using namespace hdrview_test;

namespace
{

/// A 1x1 RGBA image: `color` in each of R, G and B, `alpha` in A.
ImagePtr rgba_pixel_image(float color, float alpha)
{
    return test_image(int2{1, 1}, 4, [=](int c, int, int) { return c < 3 ? color : alpha; });
}

/// The sample of the 1x1 image's channel `name`, found by name since OpenEXR stores channels alphabetically.
float channel_value(const ImagePtr &img, const std::string &name)
{
    for (const auto &c : img->channels)
        if (Channel::tail(c.name) == name)
            return c(0, 0);
    FAIL("no channel named ", name);
    return 0.f;
}

} // namespace

TEST_CASE("The alpha pair divides out and restores post-transfer premultiplication, and nothing else")
{
    // A 3x2 buffer whose every sample differs, so a pixel scaled by its neighbor's alpha, or a stride that
    // is off by one, shows. Fully transparent pixels in both rows, whose color is kept rather than divided
    // by zero.
    const int2  size{3, 2};
    const float alphas[] = {0.5f, 0.f, 0.8f, 0.25f, 1.f, 0.f};

    for (TransparencyType t = TransparencyType_None; t < TransparencyType_COUNT; ++t)
        for (int n = 1; n <= 4; ++n)
        {
            CAPTURE(transparency_type_name(t));
            CAPTURE(n);

            // alpha is last, so with one channel there is none, and with any more the last one is it
            const bool divides = t == TransparencyType_PremultipliedNonLinear && n > 1;

            std::vector<float> stored(size_t(size.x * size.y * n));
            for (int i = 0; i < size.x * size.y; ++i)
                for (int c = 0; c < n; ++c)
                    stored[size_t(i * n + c)] = c == n - 1 && n > 1 ? alphas[i] : 0.1f + 0.05f * float(i * 4 + c);

            auto px = stored;
            unpremultiply_before_transfer(px.data(), int3{size, n}, t);

            // dividing by alpha recovers the encoded straight color the inverse transfer expects; the
            // linearization in between is what the pair exists for
            auto linear = px;
            for (int i = 0; i < size.x * size.y; ++i)
                for (int c = 0; c < n - 1; ++c)
                    linear[size_t(i * n + c)] = to_linear(linear[size_t(i * n + c)], TransferFunction::sRGB);
            repremultiply_after_transfer(linear.data(), int3{size, n}, t);

            for (int i = 0; i < size.x * size.y; ++i)
                for (int c = 0; c < n; ++c)
                {
                    CAPTURE(i);
                    CAPTURE(c);
                    const size_t k     = size_t(i * n + c);
                    const bool   color = c < n - 1;
                    const float  a     = alphas[i];

                    // alpha itself is never scaled, nor is anything when there is no division to make
                    if (!divides || !color)
                    {
                        CHECK(px[k] == stored[k]);
                        CHECK(linear[k] == (color ? to_linear(stored[k], TransferFunction::sRGB) : stored[k]));
                        continue;
                    }

                    // a fully transparent pixel carries no color to recover, so it is left as it is
                    const float straight = a == 0.f ? stored[k] : stored[k] / a;
                    CHECK(px[k] == doctest::Approx(straight).epsilon(1e-6));

                    // ending in HDRView's working form, linear color multiplied by alpha, which is zero for a
                    // transparent pixel either way
                    CHECK(linear[k] == doctest::Approx(a * to_linear(straight, TransferFunction::sRGB)).epsilon(1e-6));
                }
        }
}

// The override exists for files that contradict their own format's convention.

TEST_CASE("An associated-alpha PNG can be read as premultiplied, against the PNG spec")
{
    // PNG is unassociated by spec, so HDRView premultiplies on load. The writer divides alpha out before
    // encoding, so landing stored samples of a*OETF(C), half coverage over a fully bright color encoded as
    // 128, needs a linear color of a * EOTF(0.5) going in.
    auto img = rgba_pixel_image(0.5f * to_linear(0.5f, TransferFunction::sRGB), 0.5f);

    std::ostringstream out(std::ios::binary);
    save_png_image(*img, out, "premul.png", /*dither*/ false, /*interlaced*/ false,
                   /*sixteen_bit*/ false, TransferFunction::sRGB);

    // read as the spec says, the samples are taken as straight: EOTF(0.5), multiplied by coverage a second time
    {
        auto image = load_bytes(out.str(), "premul.png");
        REQUIRE(image);
        CHECK(image->transparency == TransparencyType_Straight);
        CHECK(channel_value(image, "R") ==
              doctest::Approx(0.5f * to_linear(0.5f, TransferFunction::sRGB)).epsilon(0.05));
    }

    // read as what it is: divided out across the transfer, then restored, ending where it started
    {
        ImageLoadOptions opts;
        opts.override_transparency = true;
        opts.transparency_override = TransparencyType_PremultipliedNonLinear;

        auto image = load_bytes(out.str(), "premul.png", opts);
        REQUIRE(image);
        CHECK(image->transparency == TransparencyType_PremultipliedNonLinear);
        // the bright color the file encodes, times its coverage
        CHECK(channel_value(image, "R") == doctest::Approx(0.5f).epsilon(0.05));
    }
}

TEST_CASE("A straight-alpha EXR can be read as straight, against the EXR spec")
{
    // EXR is associated by spec, so HDRView leaves its samples alone; a file written straight needs the
    // multiply that assumption skips
    auto img = rgba_pixel_image(1.f, 0.5f); // straight, linear

    std::ostringstream out(std::ios::binary);
    save_exr_image(*img, out, "straight.exr");

    {
        auto image = load_bytes(out.str(), "straight.exr");
        REQUIRE(image);
        CHECK(image->transparency == TransparencyType_PremultipliedLinear);
        CHECK(channel_value(image, "R") == doctest::Approx(1.f).epsilon(0.01));
    }

    {
        ImageLoadOptions opts;
        opts.override_transparency = true;
        opts.transparency_override = TransparencyType_Straight;

        auto image = load_bytes(out.str(), "straight.exr", opts);
        REQUIRE(image);
        CHECK(image->transparency == TransparencyType_Straight);
        // finalize() multiplies by the coverage the file's samples were never scaled by
        CHECK(channel_value(image, "R") == doctest::Approx(0.5f).epsilon(0.01));
    }
}

TEST_CASE("Every loader reports the alpha kind its format settles")
{
    // Each of these formats states the kind for every conforming file, so no loader here may mark it
    // assumed. A loader claiming the wrong kind is invisible in the pixels.
    struct Case
    {
        const char                                        *name;
        std::function<void(const Image &, std::ostream &)> save;
        TransparencyType                                   from_file;
    };

    const std::vector<Case> cases = {
        {"a.png", [](const Image &i, std::ostream &o)
         { save_png_image(i, o, "a.png", false, false, false, TransferFunction::sRGB); }, TransparencyType_Straight},
        {"a.exr", [](const Image &i, std::ostream &o) { save_exr_image(i, o, "a.exr"); },
         TransparencyType_PremultipliedLinear},
        {"a.qoi", [](const Image &i, std::ostream &o) { save_qoi_image(i, o, "a.qoi", true, false); },
         TransparencyType_Straight},
        {"a.tga", [](const Image &i, std::ostream &o) { save_stb_tga(i, o, "a.tga", false); },
         TransparencyType_Straight},
    };

    auto img = rgba_pixel_image(0.25f, 0.5f);

    for (const auto &c : cases)
    {
        CAPTURE(c.name);
        std::ostringstream out(std::ios::binary);
        c.save(*img, out);
        REQUIRE(out.str().size() > 8);

        auto image = load_bytes(out.str(), c.name);
        REQUIRE(image);

        CHECK_FALSE(image->transparency_assumed);
        CHECK(image->transparency_from_file == c.from_file);
        // with nothing overridden the effective kind is the file's, and no override is recorded
        CHECK(image->transparency == c.from_file);
        CHECK_FALSE(image->transparency_override.has_value());
    }
}

TEST_CASE("An image assembled in memory reports its alpha as assumed")
{
    // Nothing read it from anywhere: the samples are already in HDRView's working form. The IPC path relies
    // on that for tiles arriving before the alpha channel they would be scaled by.
    auto img = std::make_shared<Image>(int2{1, 1}, 4);
    CHECK(img->transparency == TransparencyType_PremultipliedLinear);
    CHECK(img->transparency_assumed);

    // and one with no alpha channel says None, still without claiming anyone stated it
    auto rgb = std::make_shared<Image>(int2{1, 1}, 3);
    CHECK(rgb->transparency == TransparencyType_None);
    CHECK(rgb->transparency_assumed);
}

TEST_CASE("a new image stores its colors premultiplied, and as luminance when it is gray")
{
    NewImage desc;
    desc.size  = {5, 3};
    desc.gamut = gamut_chromaticities(ColorGamut_Display_P3_SMPTE432);
    desc.color = {4.f, 0.f, 0.f, 0.25f};
    // the luminance of Display P3's red primary, from SMPTE EG 432-1
    const std::vector<float> expected[] = {{4.f * 0.22897f}, {4.f, 0.f, 0.f}, {1.f, 0.f, 0.f, 0.25f}};
    for (desc.channels = NewImageChannels_Gray; desc.channels <= NewImageChannels_RGBA; ++desc.channels)
    {
        CAPTURE(desc.channels);
        const auto img = make_new_image(desc);
        CHECK(img->size() == desc.size);
        CHECK(named_color_gamut(*img->chromaticities) == ColorGamut_Display_P3_SMPTE432);
        REQUIRE(img->channels.size() == expected[desc.channels].size());
        for (size_t c = 0; c < img->channels.size(); ++c)
            for (const int2 p : {int2{0, 0}, desc.size - 1})
                CHECK(img->channels[c](p) == doctest::Approx(expected[desc.channels][c]).epsilon(1e-3));
    }
    desc.size = int2{1 << 20, 1 << 20};
    CHECK_THROWS(make_new_image(desc));
}

TEST_CASE("a linear gradient spans the image from corner to corner in every direction")
{
    NewImage desc;
    desc.size     = {300, 100};
    desc.channels = NewImageChannels_RGB;
    desc.pattern  = NewImagePattern_Gradient;
    const float4 start{8.f, 0.f, 0.f, 1.f}, end{0.f, 2.f, 0.f, 1.f};
    const auto   corner = [&desc](size_t i)
    { return float4{desc.corners[i].xyz() * std::pow(2.f, desc.corner_exposures[i]), desc.corners[i].w}; };
    const auto near = [](const float4 &a, const float4 &b) { return la::maxelem(la::abs(a - b)) < 1e-4f; };

    // for each direction, the corners that have the start and end colors
    const struct
    {
        float  degrees;
        size_t start, end;
    } cases[] = {{0.f, 0, 1}, {45.f, 2, 1}, {90.f, 2, 0}, {135.f, 3, 0}, {180.f, 1, 2}, {-60.f, 0, 3}, {-90.f, 0, 2}};
    for (const auto &c : cases)
    {
        CAPTURE(c.degrees);
        set_linear_gradient(desc, start, end, c.degrees);
        CHECK(near(corner(c.start), start));
        CHECK(near(corner(c.end), end));
        // a linear function's values at opposite corners average to its value at the center
        CHECK(near(0.5f * (corner(0) + corner(3)), 0.5f * (start + end)));
        CHECK(near(0.5f * (corner(1) + corner(2)), 0.5f * (start + end)));
    }

    // at 45 degrees, pixels along the other diagonal direction have the same color, whatever the image's proportions
    set_linear_gradient(desc, start, end, 45.f);
    const auto img = make_new_image(desc);
    CHECK(img->channels[0](100, 20) == doctest::Approx(img->channels[0](150, 70)));
    CHECK(img->channels[0](100, 20) != doctest::Approx(img->channels[0](150, 20)));
}

TEST_CASE("a new image's gradient blends its colors in the chosen space")
{
    NewImage desc;
    desc.size         = {3, 1}; // the middle pixel is halfway between the colors
    desc.channels     = NewImageChannels_RGB;
    desc.pattern      = NewImagePattern_Gradient;
    const auto middle = [&desc](const float3 &start, const float3 &end)
    {
        set_linear_gradient(desc, float4{start, 1.f}, float4{end, 1.f}, 0.f);
        const auto img = make_new_image(desc);
        return float3{img->channels[0](1, 0), img->channels[1](1, 0), img->channels[2](1, 0)};
    };

    // halfway from black to white: the value sRGB encodes as 0.5, and the one Ottosson gives for 50% lightness
    const float expected[] = {0.5f, 0.21404f, 0.18419f};
    for (BlendSpace space = BlendSpace_Linear; space <= BlendSpace_Perceptual; ++space)
    {
        CAPTURE(space);
        desc.blend_space = space;
        CHECK(middle(float3{0.f}, float3{1.f}).y == doctest::Approx(expected[space]).epsilon(1e-3));
    }
    // one stop is halfway between 0 and 2 stops, and black stays finite
    desc.blend_space = BlendSpace_Log;
    CHECK(middle(float3{1.f}, float3{4.f}).y == doctest::Approx(2.f).epsilon(2e-3));
    CHECK(middle(float3{0.f}, float3{1.f}).y > 0.f);

    // the perceptual space describes the color itself, so blending the same two colors in other primaries gives the
    // same color
    desc.blend_space = BlendSpace_Perceptual;
    Chromaticities wide;
    wide.red   = {0.708f, 0.292f};
    wide.green = {0.170f, 0.797f};
    wide.blue  = {0.131f, 0.046f};
    float3x3 to_wide;
    REQUIRE(color_conversion_matrix(to_wide, Chromaticities{}, wide));
    const float3 blue{0.f, 0.f, 1.f}, yellow{3.f, 2.f, 0.f};
    const float3 in_sRGB = middle(blue, yellow);
    desc.gamut           = wide;
    CHECK(la::maxelem(la::abs(middle(la::mul(to_wide, blue), la::mul(to_wide, yellow)) - la::mul(to_wide, in_sRGB))) <
          1e-3f);

    // in every space, a diagonal gradient's lines of equal color stay straight
    desc.size = {300, 100};
    for (NewImageChannels channels : {NewImageChannels_Gray, NewImageChannels_RGB})
        for (BlendSpace space = 0; space < BlendSpace_COUNT; ++space)
        {
            CAPTURE(channels);
            CAPTURE(space);
            desc.channels    = channels;
            desc.blend_space = space;
            set_linear_gradient(desc, float4{blue, 1.f}, float4{yellow, 1.f}, 45.f);
            const auto img = make_new_image(desc);
            CHECK(img->channels[0](100, 20) == doctest::Approx(img->channels[0](150, 70)).epsilon(1e-3));
        }
}

TEST_CASE("a new image's gradient interpolates its corners, and dither preserves the average")
{
    const auto average = [](const Image &img)
    {
        double sum = 0.;
        for (int i = 0; i < img.channels[0].num_elements(); ++i) sum += img.channels[0](i);
        return sum / img.channels[0].num_elements();
    };

    NewImage desc;
    desc.size     = {4, 2};
    desc.channels = NewImageChannels_RGB;
    desc.pattern  = NewImagePattern_Gradient;
    for (int i = 0; i < 4; ++i) desc.corners[i] = float4{float(i), 0.f, 0.f, 1.f}; // u + 2v
    auto img = make_new_image(desc);
    CHECK(img->channels[0](0, 0) == doctest::Approx(0.125f + 0.5f));
    CHECK(img->channels[0](3, 0) == doctest::Approx(0.875f + 0.5f));
    CHECK(img->channels[0](0, 1) == doctest::Approx(0.125f + 1.5f));

    desc.corner_exposures[3] = 2.f; // which multiplies that corner by 4
    img                      = make_new_image(desc);
    CHECK(img->channels[0](3, 1) == doctest::Approx(0.875f * 0.25f + 2.f * 0.125f * 0.75f + 12.f * 0.875f * 0.75f));
    desc.corner_exposures[3] = 0.f;

    desc.size   = {256, 256};
    desc.levels = 2;
    for (auto &c : desc.corners) c = float4{0.3f, 0.f, 0.f, 1.f};
    img       = make_new_image(desc);
    int other = 0;
    for (int i = 0; i < img->channels[0].num_elements(); ++i)
        other += img->channels[0](i) != 0.f && img->channels[0](i) != 1.f;
    CHECK(other == 0);
    CHECK(average(*img) == doctest::Approx(0.3).epsilon(0.02));

    desc.pattern = NewImagePattern_Dither;
    desc.range   = Box1f{2.f, 4.f};
    for (const bool tent : {false, true})
    {
        CAPTURE(tent);
        desc.tent = tent;
        img       = make_new_image(desc);
        float lo = FLT_MAX, hi = -FLT_MAX;
        for (int i = 0; i < img->channels[0].num_elements(); ++i)
        {
            lo = std::min(lo, img->channels[0](i));
            hi = std::max(hi, img->channels[0](i));
        }
        CHECK(lo >= 2.f);
        CHECK(lo < 2.1f);
        CHECK(hi <= 4.f);
        CHECK(hi > 3.9f);
        CHECK(average(*img) == doctest::Approx(3.).epsilon(0.01));
    }
}
