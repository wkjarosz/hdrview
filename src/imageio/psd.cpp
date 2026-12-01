#include "psd.h"

#include "colorspace.h"
#include "endian-utils.h"
#include "icc.h"
#include "image.h"
#include "imageio/alpha.h"
#include "imageio/exif.h"
#include "imageio/streams.h"
#include "timer.h"

#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>

static uint16_t read_uint16_be(std::istream &stream)
{
    uint8_t bytes[2];
    stream.read(reinterpret_cast<char *>(bytes), 2);
    if (!stream)
        throw std::runtime_error("Unexpected end of file");
    return (static_cast<uint16_t>(bytes[0]) << 8) | bytes[1];
}

static uint32_t read_uint32_be(std::istream &stream)
{
    uint8_t bytes[4];
    stream.read(reinterpret_cast<char *>(bytes), 4);
    if (!stream)
        throw std::runtime_error("Unexpected end of file");
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
           (static_cast<uint32_t>(bytes[2]) << 8) | bytes[3];
}

static void skip_bytes(std::istream &stream, std::streamsize count)
{
    stream.seekg(count, std::ios::cur);
    if (!stream)
        throw std::runtime_error("Failed to skip bytes");
}

static std::vector<uint8_t> read_bytes(std::istream &stream, size_t count)
{
    std::vector<uint8_t> data(count);
    stream.read(reinterpret_cast<char *>(data.data()), count);
    if (!stream)
        throw std::runtime_error("Failed to read bytes");
    return data;
}

const char *PSDMetadata::color_mode_names[10] = {
    "Bitmap", "Grayscale", "Indexed", "RGB", "CMYK", "Invalid5", "Invalid6", "Multichannel", "Duotone", "Lab",
};

// See https://www.adobe.com/devnet-apps/photoshop/fileformatashtml/
void PSDMetadata::read(std::istream &stream)
{
    // Read and verify PSD signature
    char signature[4];
    stream.read(signature, 4);
    if (!stream || memcmp(signature, "8BPS", 4) != 0)
        throw std::runtime_error("Not a valid PSD file");

    // Read version (1 for PSD, 2 for PSB)
    uint16_t version = read_uint16_be(stream);
    if (version != 1 && version != 2)
        throw std::runtime_error("Unsupported PSD version");

    // Skip reserved bytes (6 bytes) - must be zero
    skip_bytes(stream, 6);

    // Channels (2), height (4), width (4), depth (2), color mode (2) = 14 bytes
    num_channels = read_uint16_be(stream);
    height       = read_uint32_be(stream);
    width        = read_uint32_be(stream);
    depth        = read_uint16_be(stream);
    color_mode   = static_cast<ColorMode>(read_uint16_be(stream));

    // Read and skip Color Mode Data section
    uint32_t color_mode_data_length = read_uint32_be(stream);
    skip_bytes(stream, color_mode_data_length);

    // Read Image Resources section length
    uint32_t image_resources_length = read_uint32_be(stream);

    if (image_resources_length == 0)
        return; // No metadata

    // Parse Image Resources section
    std::streampos section_start = stream.tellg();
    std::streampos section_end   = section_start + static_cast<std::streamoff>(image_resources_length);

    while (stream.tellg() < section_end && stream.good())
    {
        // Verify we have at least enough bytes for a minimal resource block
        std::streampos current_pos = stream.tellg();
        if (section_end - current_pos < 12) // Minimum: 4+2+2+4 = 12 bytes
            break;

        // Read resource block signature (must be '8BIM')
        char res_signature[4];
        stream.read(res_signature, 4);
        if (!stream || memcmp(res_signature, "8BIM", 4) != 0)
            break; // Invalid signature

        // Read resource ID
        uint16_t resource_id = read_uint16_be(stream);

        // Read Pascal string name
        // Format: [1 byte length][N bytes name][padding to make total even]
        uint8_t name_length;
        stream.read(reinterpret_cast<char *>(&name_length), 1);
        if (!stream)
            break;

        // Skip name bytes
        if (name_length > 0)
            skip_bytes(stream, name_length);

        // Add padding if needed to make (1 + name_length) even
        if ((1 + name_length) % 2 == 1)
            skip_bytes(stream, 1);

        // Read resource data size
        uint32_t data_size = read_uint32_be(stream);

        // a resource lives inside the Image Resources section, so it cannot be larger than what is left of
        // it; otherwise the read runs on into the layer and pixel data that follows
        const std::streamoff remaining = section_end - stream.tellg();
        if (remaining < 0 || data_size > uint64_t(remaining))
        {
            spdlog::warn("PSD resource 0x{:04x} claims {} bytes, more than the {} left in the image "
                         "resources section; ignoring the rest of the section.",
                         resource_id, data_size, remaining < 0 ? 0 : remaining);
            break;
        }

        // Extract metadata based on resource ID
        if (resource_id == 1028 && iptc.empty()) // IPTC-NAA
            iptc = read_bytes(stream, data_size);
        else if (resource_id == 1034) // Copyright flag
        {
            if (data_size > 0)
            {
                uint8_t flag;
                stream.read(reinterpret_cast<char *>(&flag), 1);
                is_copyright = (flag != 0);
                skip_bytes(stream, data_size - 1);
            }
        }
        else if (resource_id == 1035) // URL
        {
            if (data_size > 0)
            {
                auto url_data = read_bytes(stream, data_size);
                url           = std::string(url_data.begin(), url_data.end());
            }
        }
        else if (resource_id == 1039 && icc_profile.empty()) // ICC Profile
            icc_profile = read_bytes(stream, data_size);
        else if (resource_id == 1041) // ICC Untagged
        {
            if (data_size >= 1)
            {
                uint8_t flag;
                stream.read(reinterpret_cast<char *>(&flag), 1);
                is_icc_untagged = (flag != 0);
                skip_bytes(stream, data_size - 1);
            }
        }
        else if (resource_id == 1036 && thumbnail.empty()) // Thumbnail
            thumbnail = read_bytes(stream, data_size);
        else if (resource_id == 1058 && exif.empty()) // EXIF data 1
            exif = read_bytes(stream, data_size);
        else if (resource_id == 1059 && exif3.empty()) // EXIF data 3
            exif3 = read_bytes(stream, data_size);
        else if (resource_id == 1060 && xmp.empty()) // XMP (0x0424 in hex)
            xmp = read_bytes(stream, data_size);
        else
            skip_bytes(stream, data_size);

        // Resource data is padded to even length
        if (data_size % 2 == 1)
            skip_bytes(stream, 1);
    }
}
// ---------------------------------------------------------------------------------------------------------------
// The composite image of a 32-bit PSD. See psd.h for what this reads and what it leaves to stb_image.
// ---------------------------------------------------------------------------------------------------------------

namespace
{

/// \p n bytes of PackBits, which PSD calls run-length coding, decoded from \p src; throws if it runs off either end.
void decode_packbits(const uint8_t *src, size_t n, uint8_t *dst, size_t count)
{
    size_t in = 0, out = 0;
    while (out < count)
    {
        if (in >= n)
            throw std::runtime_error("PSD: a run-length row ended early");
        const int8_t len = int8_t(src[in++]);
        if (len >= 0)
        {
            // len + 1 bytes follow, as they are
            const size_t run = size_t(len) + 1;
            if (in + run > n || out + run > count)
                throw std::runtime_error("PSD: a run-length run runs past the row");
            memcpy(dst + out, src + in, run);
            in += run;
            out += run;
        }
        else if (len != -128) // -128 is a no-op, as PackBits defines it
        {
            const size_t run = size_t(1 - len);
            if (in >= n || out + run > count)
                throw std::runtime_error("PSD: a run-length repeat runs past the row");
            memset(dst + out, src[in++], run);
            out += run;
        }
    }
}

} // namespace

bool is_float_psd_image(std::istream &is) noexcept
{
    try
    {
        const auto start = is.tellg();
        uint8_t    head[26];
        is.read(reinterpret_cast<char *>(head), sizeof(head));
        const bool ok = is.gcount() == std::streamsize(sizeof(head));
        is.clear();
        is.seekg(start);
        // signature, version 1, and the depth stb_image will not take
        return ok && memcmp(head, "8BPS", 4) == 0 && read_as<uint16_t>(head + 4, Endian::Big) == 1 &&
               read_as<uint16_t>(head + 22, Endian::Big) == 32;
    }
    catch (...)
    {
        return false;
    }
}

std::vector<ImagePtr> load_float_psd_image(std::istream &is, std::string_view filename, const ImageLoadOptions &opts)
{
    ScopedMDC mdc{"IO", "PSD"};
    Timer     timer;

    const StreamBytes  data{is};
    const uint8_t     *p = data.data();
    const size_t       n = data.size();
    if (n < 26 || memcmp(p, "8BPS", 4) != 0)
        throw std::invalid_argument("PSD: not a Photoshop file");

    const uint16_t channels = read_as<uint16_t>(p + 12, Endian::Big);
    const uint32_t height   = read_as<uint32_t>(p + 14, Endian::Big);
    const uint32_t width    = read_as<uint32_t>(p + 18, Endian::Big);
    const uint16_t depth    = read_as<uint16_t>(p + 22, Endian::Big);
    const uint16_t mode     = read_as<uint16_t>(p + 24, Endian::Big);
    if (depth != 32)
        throw std::invalid_argument(fmt::format("PSD: {} bits a channel is left to stb_image", depth));
    if (mode != PSDMetadata::RGB && mode != PSDMetadata::Grayscale)
        throw std::invalid_argument(fmt::format("PSD: only grayscale and RGB are read, not {}",
                                                PSDMetadata::color_mode_name(PSDMetadata::ColorMode(mode))));
    check_image_dimensions(width, height, "PSD");
    if (!channels)
        throw std::invalid_argument("PSD: no channels");

    // past the color mode data, the image resources and the layers, none of which the composite needs
    size_t o = 26;
    for (int section = 0; section < 3; ++section)
    {
        if (o + 4 > n)
            throw std::invalid_argument("PSD: the header sections run past the end");
        o += 4 + read_as<uint32_t>(p + o, Endian::Big);
    }
    if (o + 2 > n)
        throw std::invalid_argument("PSD: no composite follows the layers");

    const uint16_t compression = read_as<uint16_t>(p + o, Endian::Big);
    o += 2;

    // the composite stores whole channels one after another, not interleaved
    const size_t pixels = size_t(width) * height;
    const size_t plane  = pixels * 4;
    const int    used   = std::min<int>(channels, mode == PSDMetadata::Grayscale ? 2 : 4);

    // A composite cannot exceed the bytes behind it: a raw one is stored whole, and a run-length one expands by
    // at most 64 times, two bytes being the least that can repeat into 128. Checked before the buffer exists, so
    // a header claiming channels nothing backs costs no memory.
    const size_t backing = n - o;
    if (size_t(channels) * plane > (compression == 0 ? backing : backing * 64))
        throw std::invalid_argument(
            fmt::format("PSD: a {}-channel composite is more than the {} bytes left can hold", channels, backing));

    std::vector<uint8_t> planar(size_t(channels) * plane);
    if (compression == 0)
    {
        if (o + planar.size() > n)
            throw std::invalid_argument("PSD: the composite is shorter than its size says");
        memcpy(planar.data(), p + o, planar.size());
    }
    else if (compression == 1)
    {
        // every row's packed length first, for every channel, then the rows themselves
        const size_t rows = size_t(height) * channels;
        if (o + rows * 2 > n)
            throw std::invalid_argument("PSD: the run-length table runs past the end");
        std::vector<uint32_t> lengths(rows);
        for (size_t r = 0; r < rows; ++r) lengths[r] = read_as<uint16_t>(p + o + r * 2, Endian::Big);
        o += rows * 2;

        const size_t row_bytes = size_t(width) * 4;
        for (size_t r = 0; r < rows; ++r)
        {
            if (o + lengths[r] > n)
                throw std::invalid_argument("PSD: a run-length row runs past the end");
            decode_packbits(p + o, lengths[r], planar.data() + r * row_bytes, row_bytes);
            o += lengths[r];
        }
    }
    else
        throw std::invalid_argument(
            fmt::format("PSD: a composite compressed as {} is not read; only raw and run-length are", compression));

    auto image                      = std::make_shared<Image>(int2((int)width, (int)height), used);
    image->filename                 = filename;
    image->metadata["loader"]       = "psd";
    image->metadata["pixel format"] = fmt::format("{}-bit (32 bpc)", used * 32);
    image->set_bits_per_sample(0); // floating point
    const bool has_alpha = used == 2 || used == 4;
    image->set_transparency(has_alpha ? TransparencyType_Straight : TransparencyType_None,
                            transparency_override_of(opts));

    // 32-bit samples are big-endian floats, one whole channel after another, the color channels and then alpha
    std::vector<float> interleaved(pixels * size_t(used));
    for (int c = 0; c < used; ++c)
    {
        const uint8_t *src = planar.data() + size_t(c) * plane;
        for (size_t i = 0; i < pixels; ++i) interleaved[i * used + c] = read_as<float>(src + i * 4, Endian::Big);
    }

    // A composite's color is matted against white, with the transparency beside it rather than applied to it, so
    // the color a pixel would have on its own is what is left once the matte is taken back out. stb_image does
    // this for the PSDs it decodes, so both of HDRView's PSD paths hand on the same unassociated color.
    if (has_alpha)
    {
        const int alpha = used - 1;
        for (size_t i = 0; i < pixels; ++i)
        {
            const float a = interleaved[i * used + alpha];
            // at zero the color the matte covered is unknowable, at one nothing was mixed in, and a sample
            // that is neither -- a NaN among them -- has no matte to take out either
            if (!(a > 0.f && a < 1.f))
                continue;
            for (int c = 0; c < alpha; ++c)
                interleaved[i * used + c] = (interleaved[i * used + c] - 1.f) / a + 1.f;
        }
    }

    // the image resources name the profile the samples are in, linear at 32 bits but in any set of primaries
    PSDMetadata meta;
    try
    {
        SpanIStream resources{std::string_view{reinterpret_cast<const char *>(p), n}};
        meta.read(resources);
        image->icc_data = meta.icc_profile;
        image->xmp_data = meta.xmp;

        if (!meta.exif.empty())
        {
            try
            {
                image->exif             = Exif{meta.exif};
                image->metadata["exif"] = image->exif.to_json();
            }
            catch (const std::exception &e)
            {
                spdlog::warn("Exception while parsing a PSD's EXIF: {}", e.what());
                image->exif.reset();
            }
        }

        auto &header         = image->metadata["header"];
        header["Color mode"] = {
            {"value", meta.color_mode}, {"string", PSDMetadata::color_mode_name(meta.color_mode)}, {"type", "enum"}};
        if (meta.is_copyright != uint8_t(-1))
            header["Copyright flag"] = {
                {"value", (bool)meta.is_copyright}, {"string", meta.is_copyright ? "yes" : "no"}, {"type", "boolean"}};
        if (meta.is_icc_untagged != uint8_t(-1))
            header["ICC Untagged flag"] = {{"value", (bool)meta.is_icc_untagged},
                                           {"string", meta.is_icc_untagged ? "yes" : "no"},
                                           {"type", "boolean"}};
        if (!meta.url.empty())
            header["URL"] = {{"value", meta.url}, {"string", meta.url}, {"type", "string"}};
    }
    catch (const std::exception &e)
    {
        spdlog::warn("Failed to extract metadata from PSD: {}", e.what());
    }

    const int3     shape{(int)width, (int)height, used};
    std::string    profile_desc = color_profile_name(ColorGamut_Unspecified, TransferFunction::Linear);
    Chromaticities chroma;

    // inverting the transfer function does not commute with multiplication by alpha; see alpha.h
    unpremultiply_before_transfer(interleaved.data(), shape, image->transparency);

    if (opts.override_profile)
    {
        spdlog::info("Forcing color profile to {} gamut with {} transfer.", color_gamut_name(opts.gamut_override),
                     transfer_function_name(opts.tf_override));
        if (linearize_pixels(interleaved.data(), shape, gamut_chromaticities(opts.gamut_override), opts.tf_override,
                             opts.keep_primaries, &profile_desc, &chroma))
            image->chromaticities = chroma;
        profile_desc += " (user override)";
    }
    else if (!image->icc_data.empty() &&
             ICCProfile(image->icc_data)
                 .linearize_pixels(interleaved.data(), shape, opts.keep_primaries, &profile_desc, &chroma))
    {
        spdlog::info("Converting colors using the PSD's ICC profile.");
        image->chromaticities = chroma;
    }

    repremultiply_after_transfer(interleaved.data(), shape, image->transparency);

    image->metadata["color profile"] = profile_desc;

    for (int c = 0; c < used; ++c)
        image->channels[c].copy_from_interleaved(interleaved.data(), (int)width, (int)height, used, c,
                                                 [](float v) { return v; });

    spdlog::info("Loaded a {}x{} {}-channel 32-bit PSD composite in {} seconds.", width, height, used,
                 timer.elapsed() / 1000.f);
    return {image};
}
