#include <cstdint>
#include <iostream>
#include <vector>

#include "fwd.h"
#include "image_loader.h"

/// Whether \p is holds a PSD whose composite load_float_psd_image() reads: 32 bits a channel, raw or run-length coded.
/**
    stb_image decodes the 8- and 16-bit ones, so this returns false for them. Photoshop embeds a 32-bit PSD in the
    OLE object it puts on the Windows clipboard for a 32-bit document, and this is the only way Photoshop passes
    values above SDR white to another application.
*/
bool is_float_psd_image(std::istream &is) noexcept;

/// The composite image of a 32-bit PSD, the layers already merged as the file stores them; throws on error.
/**
    We read only what Photoshop writes for a composite: raw or run-length coded planar channels, in grayscale or
    RGB. We throw for any other combination instead of guessing, since we have no example of one.
*/
std::vector<ImagePtr> load_float_psd_image(std::istream &is, std::string_view filename,
                                           const ImageLoadOptions &opts = {});

struct PSDMetadata
{
    uint16_t num_channels = uint16_t(-1); // Supported range is 1 to 56.
    uint32_t width        = uint32_t(-1); // Supported range is 1 to 30,000. (PSB max of 300,000.)
    uint32_t height       = uint32_t(-1); // Supported range is 1 to 30,000. (PSB max of 300,000.)
    uint16_t depth        = uint16_t(-1); // Supported values are 1, 8, 16 and 32.
    enum ColorMode : uint16_t
    {
        Bitmap       = 0,
        Grayscale    = 1,
        Indexed      = 2,
        RGB          = 3,
        CMYK         = 4,
        Multichannel = 7,
        Duotone      = 8,
        Lab          = 9,
        NotSet       = uint16_t(-1),
    };
    // Image properties
    ColorMode color_mode = NotSet;

    static const char *color_mode_names[10];

    /// Name of \p mode, or "Unknown" for a value the format doesn't define.
    /**
        color_mode is whatever 16-bit value the header held, so it is not safe to index color_mode_names
        with directly.
    */
    static const char *color_mode_name(ColorMode mode) { return mode < 10 ? color_mode_names[mode] : "Unknown"; }

    // Metadata blocks
    std::vector<uint8_t> exif, exif3, xmp, iptc, icc_profile, thumbnail;

    // Flags
    uint8_t is_copyright    = uint8_t(-1); // arbitrary value meaning "not set"
    uint8_t is_icc_untagged = uint8_t(-1); // arbitrary value meaning "not set"

    std::string url;

    void read(std::istream &stream);
};