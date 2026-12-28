//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"

#include "annotations.h"
#include "array2d.h"
#include "async_cache.h"
#include "box.h"
#include "chromaticity.h"
#include "colorspace.h"
#include "edit/undo.h"
#include "imageio/exif.h"
#include "json.h"
#include "texture.h"
#include "vector_overlay.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdint>
#include <half.h>
#include <map>
#include <optional>
#include <set>
#include <smallthreadpool.h>
#include <string>
#include <type_traits>
#include <vector>

#include <filesystem>
namespace fs = std::filesystem;
using namespace stp;

// Knee of the histogram x axis's nonlinear scales: below roughly this magnitude they are near-linear, and above
// it they are logarithmic.
inline constexpr double axis_scale_eps     = 0.0001;
inline constexpr double axis_scale_log_eps = -4; // std::log10(axis_scale_eps)

// The asinh scale's knee is well above axis_scale_eps so that most of the axis is not below the darkest level an
// 8-bit source can represent. With a knee at 1.8e-4 the scale is logarithmic across all of [0,1], which spreads
// consecutive dark levels tens of bins apart and leaves gaps in the histogram.
inline constexpr double axis_scale_a_0 = 0.01;

/// Warp \p value into the space the histogram's x axis is drawn in.
/**
    We lay out histogram bins uniformly in this space, and ImPlot positions the axis linearly in it as well, so
    the bins are uniformly wide on screen.
*/
inline double axis_scale_fwd(double value, AxisScale x_scale)
{
    if (x_scale == AxisScale_SRGB)
        return linear_to_sRGB(float(value)); // the shared transfer functions are float only
    else if (x_scale == AxisScale_SymLog)
        return value > 0 ? (std::log10(value + axis_scale_eps) - axis_scale_log_eps)
                         : -(std::log10(-value + axis_scale_eps) - axis_scale_log_eps);
    else if (x_scale == AxisScale_Asinh)
        return axis_scale_a_0 * std::asinh(value / axis_scale_a_0);
    else
        return value;
}

/// Inverse of axis_scale_fwd().
inline double axis_scale_inv(double value, AxisScale x_scale)
{
    if (x_scale == AxisScale_SRGB)
        return sRGB_to_linear(float(value));
    else if (x_scale == AxisScale_SymLog)
        return value > 0 ? (std::pow(10., value + axis_scale_log_eps) - axis_scale_eps)
                         : -(std::pow(10., -value + axis_scale_log_eps) - axis_scale_eps);
    else if (x_scale == AxisScale_Asinh)
        return axis_scale_a_0 * std::sinh(value / axis_scale_a_0);
    else
        return value;
}

// ImPlotTransform-compatible wrappers, for ImPlot::SetupAxisScale(); \p user_data points at an AxisScale.
inline double axis_scale_fwd_xform(double value, void *user_data)
{
    return axis_scale_fwd(value, *(AxisScale *)user_data);
}

inline double axis_scale_inv_xform(double value, void *user_data)
{
    return axis_scale_inv(value, *(AxisScale *)user_data);
}

struct Channel;
struct Image;

struct PixelStats
{
    static constexpr int MAX_BINS = 512;

    /// Number of histogram bins appropriate for a source with \p bits bits per sample.
    /**
        An n-bit source has at most 2^n distinct levels, so finer bins would necessarily be empty. \p bits is 0
        when the samples are floating point or their depth is unknown, which gives the full resolution.
    */
    static constexpr int bins_for_bit_depth(int bits)
    {
        // We check bits before shifting, since 1 << bits is undefined for large bits. A source with more
        // levels than MAX_BINS, or one whose depth is unknown, gets the full resolution.
        if (bits <= 0 || bits >= 16)
            return MAX_BINS;
        return std::min(MAX_BINS, 1 << bits);
    }

    struct Settings
    {
        float     exposure   = 0.f;
        AxisScale x_scale    = AxisScale_Linear;
        AxisScale y_scale    = AxisScale_Linear;
        Box2i     roi        = Box2i{int2{0}};
        BlendMode blend_mode = BlendMode_Normal;
        int       ref_id     = -1;
        int       ref_group  = -1;

        /// Image::content_version of the measured image, and of the reference when one is blended in.
        /**
            The other settings describe how the image is viewed; these two describe the pixels themselves. A
            statistic computed from pixels that have since been overwritten is stale even when the other
            settings match.
        */
        int content_version     = 0;
        int ref_content_version = 0;

        bool match(const Settings &other) const;

        /// Copy \p other's content versions, for AsyncCache's streaming throttle.
        void take_content_versions(const Settings &other)
        {
            content_version     = other.content_version;
            ref_content_version = other.ref_content_version;
        }
    };

    Settings settings;

    /// Whether \p v is a marker rather than a measurement.
    /**
        OpenEXR's own sample images store FLT_MAX in a depth channel wherever the ray hit nothing, and such
        a value means only "no sample here": at the top of the float range, the gap to the next representable
        value is larger than any recorded radiance. In the minimum and maximum, such a value would set a range
        no exposure can fit, so we count it separately from the measurements, with the NaNs and infinities.
    */
    static bool is_marker(float v)
    {
        return v >= std::numeric_limits<float>::max() || v <= std::numeric_limits<float>::lowest();
    }

    struct Summary
    {
        float  minimum      = std::numeric_limits<float>::infinity();
        float  maximum      = -std::numeric_limits<float>::infinity();
        double average      = 0.0;
        double stddev       = 0.0;
        int    nan_pixels   = 0;
        int    inf_pixels   = 0;
        int    huge_pixels  = 0; ///< Finite, but a marker rather than a measurement; see is_marker()
        int    valid_pixels = 0;

        /// Extremes over every sample, markers and infinities included.
        /**
            Unlike minimum and maximum, which cover only the measurements, these include every sample. The clip
            warnings use these, so the histogram's warning triangles count the same samples the viewport
            stripes. Both exclude NaN, as the shader does.
        */
        float extreme_minimum = std::numeric_limits<float>::infinity();
        float extreme_maximum = -std::numeric_limits<float>::infinity();
    };

    Summary summary;

    bool computed = false; ///< Did we finish computing the stats?

    // Histogram, binned separately for every AxisScale, so switching the x axis costs nothing. These are
    // fixed-size arrays, not vectors, since the GUI reads them from stats objects that have not been computed.

    int num_bins = MAX_BINS; ///< Only [0, num_bins) of each histogram below is meaningful

    std::array<float2, AxisScale_COUNT> hist_y_limits{};
    std::array<float2, AxisScale_COUNT> hist_normalization{}; ///< Offset and span of the binned range

    /// Bin edges: hist_xs[s][i] is bin i's left edge, and hist_xs[s][num_bins] the last bin's right edge
    std::array<std::array<float, MAX_BINS + 1>, AxisScale_COUNT> hist_xs{};
    /// Number of samples in each bin
    std::array<std::array<float, MAX_BINS>, AxisScale_COUNT> hist_ys{};

    /// Leaves every histogram empty but with usable ranges.
    /**
        The GUI also draws stats objects that have not been computed yet.
    */
    PixelStats()
    {
        hist_y_limits.fill(float2{0.f, 1.f});
        hist_normalization.fill(float2{0.f, 1.f});
    }

    /// Populate the statistics from the provided img and settings
    void calculate(const Channel &img, const Channel *alpha, int2 img_data_origin, const Channel *ref,
                   const Channel *ref_alpha, int2 ref_data_origin, const Settings &desired,
                   std::atomic<bool> &canceled);

    int    clamp_idx(int i) const { return std::clamp(i, 0, num_bins - 1); }
    float &bin_y(int i, AxisScale x_scale) { return hist_ys[x_scale][clamp_idx(i)]; }

    /// Index of the bin containing \p value under \p x_scale.
    /**
        Returns a negative index for a value below the binned range or for one with no bin at all (NaN), and
        num_bins for one above it. We clamp so that the result is representable, since casting a non-finite
        double to int is undefined, and the GUI queries values far outside the range.
    */
    int value_to_bin(double value, AxisScale x_scale) const
    {
        double t = (axis_scale_fwd(value, x_scale) - hist_normalization[x_scale][0]) / hist_normalization[x_scale][1];
        if (std::isnan(t))
            return -1;
        return int(std::floor(std::clamp(t * num_bins, -1.0, double(num_bins))));
    }

    /// Value at bin edge \p bin under \p x_scale; bin == num_bins gives the last bin's right edge.
    double bin_to_value(double bin, AxisScale x_scale) const
    {
        return axis_scale_inv(hist_normalization[x_scale][1] * bin / num_bins + hist_normalization[x_scale][0],
                              x_scale);
    }

    /// Plot-space range the histogram's x axis should cover at \p exposure.
    /**
        \param exposure  The live exposure; display white sits at 2^-exposure
        \param x_scale   Which axis scale is active, since each shows a different amount past white
        \param headroom  The display's headroom, as a multiple of SDR white, or 0 when unknown. We widen
                         the asinh and sRGB axes enough to show the display's peak; the linear scale
                         ignores it, since it has no room to spare
    */
    float2 x_limits(float exposure, AxisScale x_scale, float headroom = 0.f) const;

    /// The value that a \p fraction of the measured samples exceed, or NaN before anything is measured.
    /**
        We read it from the asinh histogram, interpolating within its bin, so it is exact to within a bin. That
        scale is near-logarithmic away from zero, so a bin's width is a near-constant fraction of its values. A
        fraction of 0 gives the maximum.
    */
    float value_exceeded_by(float fraction) const;
};

struct Channel : public Array2Df
{
    /// Bits per sample in the file, or 0 when it stores them as floating point or their depth is unknown.
    /**
        This sets the histogram's bin count, through bins_for_bit_depth().
    */
    int bits_per_sample = 0;

    /// Exclude from multi-channel groups on the next build_layers_and_groups(), leaving it on its own.
    /**
        This is per channel, so marking an RGBA image's alpha leaves R, G and B grouped. It is neither saved
        nor copied into a duplicate.
    */
    bool ungrouped = false;

    /// Whether this channel is part of the multi-selection the Images panel shows and edits act on.
    /**
        This is per channel, like `ungrouped`, so it is preserved when build_layers_and_groups() rebuilds the
        group vector. Image::is_group_selected() reads it, and considers a group selected when all its channels
        are.
    */
    bool selected = false;

private:
    AsyncCache<PixelStats> m_stats;

public:
    static std::pair<std::string, std::string> split(const std::string &full_name);
    static std::vector<std::string>            split_to_path(const std::string &str, char delimiter = '.');
    static std::string                         tail(const std::string &full_name) { return split(full_name).second; }
    static std::string                         head(const std::string &full_name) { return split(full_name).first; }

    std::string name; ///< The full channel name, including the layer path including periods

    std::unique_ptr<Texture> texture;
    bool                     texture_is_dirty = true;

    /// Set when the texture's level 0 has changed but its mip chain has not been rebuilt from it yet.
    /**
        Channel textures use manual mipmapping so that streaming a tile costs one glTexSubImage2D. get_texture()
        rebuilds the chain once for all tiles that arrived since the last draw.
    */
    bool mipmap_is_dirty = true;

    Channel() = delete;
    Channel(const std::string &name, int2 size);

    // Delete copy operations
    Channel(const Channel &)            = delete;
    Channel &operator=(const Channel &) = delete;

    // Define move operations
    Channel(Channel &&other) noexcept            = default;
    Channel &operator=(Channel &&other) noexcept = default;

    /// Cancel any running statistics computation for this channel and wait for it to return.
    void cancel_stats() { m_stats.cancel(); }

    template <typename Func>
    void apply(Func &&func)
    {
        int block_size = std::max(1, 1024 * 1024 / width());
        parallel_for(blocked_range<int>(0, height(), block_size),
                     [this, &func](int begin_y, int end_y, int, int)
                     {
                         for (int y = begin_y; y < end_y; ++y)
                             for (int x = 0; x < width(); ++x)
                                 this->operator()(x, y) = func(this->operator()(x, y), x, y);
                     });
    }

    /**
        Copy the data from the provided float array into this channel.

        \tparam         T The type of the data array
        \param data     The array to copy from
        \param w        The width of the data
        \param h        The height of the data
        \param n        The number of channels in the data
        \param c        The channel index to copy from the data
        \param func     A function that converts the data to a float
        \param y_stride The stride between rows in the data array. If 0, it is assumed to be equal to w * n
    */
    template <typename T, typename Func>
    void copy_from_interleaved(const T data[], int w, int h, int n, int c, Func &&func, int y_stride = 0)
    {
        y_stride       = y_stride == 0 ? w * n : y_stride;
        int block_size = std::max(1, 1024 * 1024 / w);
        parallel_for(blocked_range<int>(0, h, block_size),
                     [this, n, c, w, &func, &data, y_stride](int begin_y, int end_y, int, int)
                     {
                         for (int y = begin_y; y < end_y; ++y)
                             for (int x = 0; x < w; ++x) this->operator()(x, y) = func(data[n * x + c + y * y_stride]);
                     });
    }

    /**
        Overwrite a rectangle of this channel's pixels and push just that rectangle to the GPU, for pixels
        arriving a tile at a time as a renderer produces them.

        This cancels any running statistics computation, so batch a frame's worth of tiles instead of
        interleaving them with get_stats(). Call it from the main thread when the channel has a texture, since
        it uses the graphics API; see HDRViewApp::post_to_main_thread(). The caller must also increment the
        owning image's content_version, which a channel cannot access.

        \param bounds   Rectangle to overwrite, in channel-local coordinates, clipped to the channel
        \param data     Source samples, row-major within \p bounds
        \param x_stride Distance in floats between consecutive samples in a row; >1 reads one channel out
                        of an interleaved payload without deinterleaving it first
        \param y_stride Distance in floats between consecutive rows, or 0 for tightly packed rows
    */
    void upload_tile(const Box2i &bounds, const float *data, int64_t x_stride = 1, int64_t y_stride = 0);

    Texture *get_texture();

    PixelStats *get_stats();
    void        update_stats(int c, ConstImagePtr img1, ConstImagePtr img2);
};

// A ChannelGroup collects up to 4 channels into a single unit
struct ChannelGroup
{
public:
    enum Type : int
    {
        RGBA_Channels   = 0,
        RGB_Channels    = 1,
        XYZA_Channels   = 2,
        XYZ_Channels    = 3,
        YCA_Channels    = 4,
        YC_Channels     = 5,
        YA_Channels     = 6,
        UVorXY_Channels = 7,
        Z_Channel       = 8,
        Single_Channel  = 9
    };

    std::string name;                 ///< One of the comma-separated recognized channel group names (e.g. 'R,G,B,A')
    int4        channels{0};          ///< Indices into Image::channels
    int         num_channels{0};      ///< Number of channels that are grouped together
    Type        type{Single_Channel}; ///< Which of the predefined types of channel group
    bool        visible{true};        ///< Whether this group is visible in the GUI

    float4x4 colors() const;
    /// The group's indices into Image::channels, one per channel.
    std::vector<int> channel_indices() const { return {&channels.x, &channels.x + num_channels}; }
};

/// True for the group types whose last channel is an alpha channel.
inline bool group_has_alpha(ChannelGroup::Type type)
{
    return type == ChannelGroup::RGBA_Channels || type == ChannelGroup::YA_Channels ||
           type == ChannelGroup::YCA_Channels || type == ChannelGroup::XYZA_Channels;
}

/// Whether a group of \p type holds red, green and blue, with or without alpha.
inline bool group_is_rgb(ChannelGroup::Type type)
{ return type == ChannelGroup::RGBA_Channels || type == ChannelGroup::RGB_Channels; }

/// Whether a group of \p type holds a gray, a lone channel or Y with alpha.
inline bool group_is_gray(ChannelGroup::Type type)
{ return type == ChannelGroup::Single_Channel || type == ChannelGroup::YA_Channels; }

/// Whether slot \p c of a group of \p type, \p num_channels wide, holds a color its alpha premultiplies.
/**
    This excludes the alpha itself and a luminance-chroma group's RY and BY: OpenEXR defines them as (R - Y) / Y and
    (B - Y) / Y, ratios that are the same whether the color is premultiplied or straight. The group's Y is
    premultiplied like any other color.
*/
inline bool group_slot_premultiplied(ChannelGroup::Type type, int num_channels, int c)
{
    if (!group_has_alpha(type) || c >= num_channels - 1)
        return false;
    return type != ChannelGroup::YCA_Channels || c == 1;
}

/// The color a group's samples represent, in the image's own primaries.
/**
    \p raw holds the group's channels in order. A single channel is gray, as is Y with its alpha; the YC types
    convert through \p luminance_weights; any other pair fills red and green.
*/
inline float3 group_rgb(ChannelGroup::Type type, int num_channels, float4 raw, float3 luminance_weights)
{
    if (num_channels == 1)
        return float3{raw[0]};
    if (num_channels == 2)
        return type == ChannelGroup::YA_Channels ? YC_to_RGB(float3{0.f, raw[0], 0.f}, luminance_weights)
                                                 : float3{raw[0], raw[1], 0.f};
    if (type == ChannelGroup::YCA_Channels || type == ChannelGroup::YC_Channels)
        return YC_to_RGB(raw.xyz(), luminance_weights);
    return raw.xyz();
}

/// How many of an image's pixels fall in each texel of a chromaticity grid, by their CIE 1931 xy.
/**
    A pixel's chromaticity is that of its group_rgb() color, so a premultiplied pixel and its straight version
    count the same, as do any two that differ only in exposure. A pixel whose X + Y + Z is not positive and
    finite, black included, has no chromaticity.
*/
struct ChromaticityBins
{
    struct Settings
    {
        Box2i              roi = Box2i{int2{0}}; ///< Restricts the count to this region, when it is nonempty
        int4               channels{-1};         ///< The group's channels, as indices into Image::channels
        int                num_channels = 0;
        ChannelGroup::Type type         = ChannelGroup::Single_Channel;
        float3x3           M_RGB_to_XYZ = la::identity;
        float3             luminance_weights{0.f};
        int                content_version = 0; ///< Image::content_version of the counted image

        bool match(const Settings &other) const;

        /// Copy \p other's content version, for AsyncCache's streaming throttle.
        void take_content_versions(const Settings &other) { content_version = other.content_version; }
    };

    Settings settings;
    bool     computed = false;

    ChromaticityGrid      grid;          ///< The grid counted on, chromaticity_grid() of the settings' matrix
    std::vector<uint32_t> counts;        ///< One per texel of grid, row by row; empty until computed
    uint32_t              max_count = 0; ///< The largest of counts
    int64_t               outside   = 0; ///< Pixels whose chromaticity lies off the grid
    int64_t               skipped   = 0; ///< Pixels with no chromaticity, as above

    /// Count \p img's pixels for \p desired; leaves `computed` false if \p canceled is set first.
    void calculate(const Image &img, const Settings &desired, std::atomic<bool> &canceled);
};

struct Layer
{
public:
    std::string      name; ///< The full layer 'path', including trailing period if any, but excluding channel
    std::vector<int> channels;
    std::vector<int> groups;
};

struct LayerTreeNode
{
    std::string                          name; ///< Name of just this level of the layer path (without '.')
    std::map<std::string, LayerTreeNode> children;
    int                                  leaf_layer     = -1; ///< Index into Image::layers, or -1 if
    int                                  visible_groups = 0;  ///< Number of visible descendant groups
    int                                  hidden_groups  = 0;  ///< Number of hidden descendant groups

    void calculate_visibility(const Image *img);
};

/// Everything describing an image except its pixel data.
/** This is separate from Image so that duplicate() can copy all of it in one assignment. */
struct ImageMetadata
{
    std::string filename;
    std::string partname;
    std::string channel_selector;
    /// The alpha override this image was loaded under, so a reload or a saved session can repeat it.
    /**
        Empty when we used the file's own interpretation, which a reload determines again.
    */
    std::optional<TransparencyType>  transparency_override;
    Box2i                            data_window;
    Box2i                            display_window;
    std::optional<Chromaticities>    chromaticities;             ///< The chromaticities of the file
    std::optional<float2>            adopted_neutral;            ///< The adopted neutral of the file, if any
    float3x3                         M_RGB_to_XYZ, M_XYZ_to_RGB; ///< The RGB to XYZ and XYZ to RGB conversion matrices
    float3x3                         M_to_sRGB         = la::identity;
    float3                           luminance_weights = sRGB_Yw();
    AdaptationMethod                 adaptation_method = AdaptationMethod_Bradford;
    ColorGamut_                      color_space       = ColorGamut_Unspecified;
    WhitePoint_                      white_point       = WhitePoint_Unspecified;
    /// How an 'A' channel is to be read: whether it is coverage at all, and if so how it is applied.
    /**
        This also says whether the color channels are multiplied by it, and in what space.
        TransparencyType_None excludes the channel from an alpha-bearing group, so nothing is multiplied by it.
        finalize() reads it, so set it before the call. It equals transparency_from_file unless
        transparency_override replaced it.
    */
    TransparencyType transparency = TransparencyType_None;
    /// What the loader concluded before any override, so that the GUI can show what the override replaced.
    TransparencyType transparency_from_file = TransparencyType_None;
    /// True when the file did not state the alpha kind and the loader chose a default.
    bool                 transparency_assumed = false;
    json                 metadata             = json::object();
    Exif                 exif;     ///< The raw EXIF data from the file, if any
    std::vector<uint8_t> xmp_data; ///< The raw XMP data from the file, if any
    std::vector<uint8_t> icc_data; ///< The raw ICC profile data from the file, if any
    bool                 orientation_applied = false;

    fs::path           path;
    fs::file_time_type last_modified;
    size_t             size_bytes = 0;
};

struct Image : ImageMetadata
{
public:
    static bool                         loadable(const std::string &extension);
    /// The formats HDRView can load, each a name and the extensions of its files, without their dots.
    static const std::vector<std::pair<std::string, std::vector<std::string>>> &loadable_format_groups();
    /// Every extension in loadable_format_groups().
    static const std::set<std::string> &loadable_formats();
    static void                         make_default_textures();
    static void                         cleanup_default_textures();
    static Texture                     *black_texture();
    static Texture                     *white_texture();
    static Texture                     *dither_texture();
    static Texture                     *chromaticity_texture();

    int id;

    std::vector<Channel> channels;

private:
    /// Declared after `channels`, so it is destroyed, and its task stopped, before they are.
    AsyncCache<ChromaticityBins> m_chromaticity_bins;
    std::unique_ptr<Texture>     m_chromaticity_density;
    int                          m_chromaticity_density_generation = -1; ///< Of the bins it was built from

    /// The chromaticity density of \p bins, the current chromaticity_bins(), as an overlay on the diagram, or null.
    /**
        The texture uses the bins' grid. Within the spectral locus it is black, opaque where the image has no
        pixels and clear where it has the most, so over chromaticity_texture() the background shows its colors only
        at the image's chromaticities. Outside the locus, where there is no background, it is white where the image
        has pixels, so we can draw it tinted in a color that contrasts with the plot.
    */
    Texture *chromaticity_density_texture(const ChromaticityBins &bins);

public:
    /// True for an image whose pixels arrive from a running process rather than from a file.
    /**
        It has no file on disk, so it cannot be reloaded and is omitted from a saved session. Otherwise it is
        an ordinary image.
    */
    bool is_live = false;

    /// Drawing commands drawn over this image, in its pixel coordinates.
    /**
        Only a renderer streaming over IPC sets these, and the viewport draws them after the image itself. See
        vector_overlay.h.
    */
    std::vector<VgCommand> vector_overlay;
    /// Whether we draw that overlay, so the user can hide it without disconnecting the renderer.
    bool vector_overlay_visible = true;

    /// The user's own markup over this image, in its pixel coordinates.
    /**
        Unlike vector_overlay, a renderer's stream that each send replaces entirely, these are retained shapes
        the user draws and edits. See annotations.h.
    */
    std::vector<Annotation> annotations;
    /// The annotations as last recorded in the history, or std::nullopt before the first record.
    /**
        record_annotation_edit() (edit/undo.h) records any difference from this list as an undo entry.
    */
    std::optional<std::vector<Annotation>> annotations_recorded;

    /// This image's undo history; each image is its own document, so closing one takes its history with it.
    /**
        Only HDRViewApp::modify_image() adds to it, which ensures every edit is paired with its reverse.
    */
    CommandHistory history;

    /// Incremented whenever any of this image's pixels change after loading.
    /**
        We cache statistics and histograms against it (see PixelStats::Settings), so any code that writes pixels
        must increment it.
    */
    int content_version = 0;

    /// While set, we start no statistics computation and keep using the cached statistics.
    /**
        A paint stroke sets this from its first stamp to its end. The stroke rewrites pixels every frame, so a pass
        over the image would be canceled before it finished.
    */
    bool stats_paused = false;

    //
    // Layers, groups, and the layer node tree are built from the loaded channels in finalize().
    //
    // It is sometimes useful to group channels into layers, that is, into sets of channels that logically belong
    // together. Grouping is done using a naming convention: channel C in layer L is called L.C. Layers can also be
    // nested, producing something akin to a folder hierarchy:
    // For example, a channel named 'light1.specular.R' identifies the R channel in the specular sub-layer of layer
    // light1.
    //
    // All the channels in the file are stored as a flat list in Image::channels.
    // All the leaf layers of the layer hierarchy are stored as a flat list in Image::layers.
    // The hierarchical structure of all layers and channels is represented by the Image::root.
    //
    std::vector<Layer>        layers; ///< All the leaf layers
    std::vector<ChannelGroup> groups;
    LayerTreeNode             root; ///< The root of the layer "folder" hierarchy

    // The following are used for drawing the image in the GUI
    bool        visible            = true;
    bool        any_groups_visible = true;
    std::string short_name;
    int         selected_group  = 0;
    int         reference_group = 0;

    Image(int2 size, int num_channels);
    /// An image with exactly these channels, in this order, named as given.
    /**
        The channel-count constructor names the channels itself, which suits only a plain R,G,B,A or Y,A image.
        A renderer chooses its own names, such as `albedo.R` and `variance`, and finalize() builds the layers and
        groups from those names.
    */
    Image(int2 size, const std::vector<std::string> &channel_names);

    /// Record what a loader concluded about the file's alpha, and apply any override to it.
    /**
        This is the only function that writes transparency, transparency_from_file and transparency_assumed, so
        they stay consistent. Loaders call it instead of assigning transparency, then read transparency for the
        premultiplication decisions they make while the samples are still encoded. Pass `assumed` when the file
        does not state the kind.
    */
    void set_transparency(TransparencyType from_file, const std::optional<TransparencyType> &override_with,
                          bool assumed = false);

    /// Set transparency from the channel names alone, for an image not built from a file.
    /**
        An image assembled in memory (over IPC, by an edit, or by a test) already holds samples in HDRView's
        working representation, which is premultiplied and linear, so its alpha is set to that. A loader
        overwrites this once it knows what the file declares.
    */
    void set_default_transparency();
    Image();
    Image(const Image &) = delete;
    Image(Image &&)      = default;

    /// Stops every statistics computation before any channel is destroyed.
    /**
        A task computing one channel's statistics also reads its group's alpha channel, and the channel vector
        destroys its elements back to front, so the alpha channel, which is last, would be freed while an earlier
        channel's task was still reading it. Each channel's cache stops only its own task when it is destroyed,
        which is too late.
    */
    ~Image() { cancel_stats(); }

    /// Cancel every statistics computation reading this image's pixels and wait for them to return.
    /**
        Call this before writing pixels or changing the channels, since the tasks read them on worker threads.
    */
    void cancel_stats()
    {
        m_chromaticity_bins.cancel();
        for (auto &c : channels) c.cancel_stats();
    }

    /// The selected group's chromaticity density within \p roi, starting a computation when it is stale.
    /**
        Until then this returns the newest finished one, which may describe other settings or none at all, so
        check `computed` and `settings`. The result is never null.
    */
    const ChromaticityBins *chromaticity_bins(const Box2i &roi);

    std::string file_and_partname() const { return partname.empty() ? filename : filename + ":" + partname; }
    std::string delimiter() const { return partname.empty() ? ":" : "."; }

    bool contains(int2 p) const
    {
        return p.x >= data_window.min.x && p.y >= data_window.min.y && p.x < data_window.max.x &&
               p.y < data_window.max.y;
    }
    int2 size() const { return data_window.size(); }

    bool is_valid_group(int index) const { return index >= 0 && index < (int)groups.size(); }

    /**
        \name Multi-selection

        The channel groups of this image that the user has selected. We store the selection on the channels
        (see Channel::selected) and derive it for a group, so rebuilding the group vector preserves it.
        HDRViewApp implements the rules relating the selection to the current and reference images.
    */
    ///@{

    /// Whether every channel of group \p index is selected.
    bool is_group_selected(int index) const
    {
        if (!is_valid_group(index))
            return false;

        const auto &g = groups[size_t(index)];
        for (int c = 0; c < g.num_channels; ++c)
            if (!channels[size_t(g.channels[c])].selected)
                return false;
        return true;
    }

    /// Whether any of this image's channels is selected.
    bool is_selected() const
    {
        for (const auto &c : channels)
            if (c.selected)
                return true;
        return false;
    }

    /// Mark or unmark every channel of group \p index.
    void select_group(int index, bool select = true)
    {
        if (!is_valid_group(index))
            return;

        const auto &g = groups[size_t(index)];
        for (int c = 0; c < g.num_channels; ++c) channels[size_t(g.channels[c])].selected = select;
    }

    /// Unmark every channel.
    void deselect_all()
    {
        for (auto &c : channels) c.selected = false;
    }

    /// The selected groups, in group order.
    std::vector<int> selected_groups() const;
    ///@}

    /// The group index `target` names: `selected_group` for Target_Primary, `reference_group` for Target_Secondary.
    /**
        Target_Secondary uses `selected_group` when `reference_group` is invalid: update_visibility() sets it to
        -1 when a channel filter hides the reference group.
    */
    int active_group_index(Target_ target) const
    {
        return (target == Target_Secondary && is_valid_group(reference_group)) ? reference_group : selected_group;
    }

    int next_visible_group_index(int index, Direction_ direction) const;
    int nth_visible_group_index(int n) const;

    static void set_null_texture(Target_ target, Shader &shader);
    void        set_as_texture(Target_ target, Shader &shader);

    static constexpr int k_slot_white = -1; ///< A shader slot bound to a texture of ones
    static constexpr int k_slot_black = -2; ///< A shader slot bound to a texture of zeros
    /// Which of the shown group's channels each of the shader's four slots samples, as set_as_texture() binds them.
    /**
        Each entry is a position in the group's channel list, or k_slot_white or k_slot_black. One channel fills the
        three color slots, a luminance-alpha pair puts its alpha in the fourth, and an unfilled slot is opaque or
        black.
    */
    int4 shader_slots(Target_ target = Target_Primary) const;

    /**
        \name Geometric operations

        The edits that change an image's shape. They are methods because each rewrites the channel list or
        the two windows, which only this class can do. The commands under edit/ access an image through
        EditContext, which cannot restructure it, so they are thin wrappers around these. duplicate() is not
        an edit; it builds a second image.
    */
    /// @{
    /**
        Move this image's samples, and the data and display windows with them.

        Each is exact, with no sample lost or resampled, so each is its own inverse, and the undo history
        records one without storing pixels.

        They leave content_version and the statistics cache to the caller that owns the undo entry. They mark
        every channel's texture dirty, since transpose() changes each channel's shape and the texture must be
        rebuilt.
    */
    void flip_horizontal();
    void flip_vertical();
    void transpose();
    void rotate_90_cw();
    void rotate_90_ccw();

    /// Reduce the image to \p box, in image coordinates, discarding everything outside it.
    /**
        Both windows become the box, so the remaining region is the whole image afterwards. We move the
        samples without resampling them.
    */
    void crop(const Box2i &box);

    /// Change the canvas to \p size, keeping the samples and placing them per \p anchor.
    /**
        We do not resample: the image gains empty margins or loses the region outside. New samples are
        zero.
    */
    using CanvasAnchor = int;
    enum CanvasAnchor_ : CanvasAnchor
    {
        CanvasAnchor_TopLeft = 0,
        CanvasAnchor_TopCenter,
        CanvasAnchor_TopRight,
        CanvasAnchor_MiddleLeft,
        CanvasAnchor_MiddleCenter,
        CanvasAnchor_MiddleRight,
        CanvasAnchor_BottomLeft,
        CanvasAnchor_BottomCenter,
        CanvasAnchor_BottomRight,

        CanvasAnchor_COUNT
    };
    void resize_canvas(int2 size, CanvasAnchor anchor);

    /// Rescale the image to \p size: the same picture at a different number of samples.
    /**
        resize_canvas() changes the frame instead. Reducing averages the source samples each destination
        sample covers; enlarging interpolates bilinearly between them.
    */
    void resample(int2 size);

    /// Rebuild the layers, groups, and tree from the channels, and nothing else.
    /**
        A structural edit calls this after changing the channel list, instead of finalize(), which would
        premultiply a second time.
    */
    void rebuild_layers();

    /**
        A separate image holding a copy of \p region of this one, or of all of it when \p region is empty.

        The copy is deep: we copy the samples and everything describing how to read them. The copy has no
        history and no texture, and is never live, so the user can keep a frame a renderer is about to
        overwrite. With \p visible_group_only, it holds only the channels of the displayed group, which becomes
        its only group.
    */
    ImagePtr duplicate(const Box2i &region = Box2i{}, bool visible_group_only = false) const;

private:
    /// Move the windows as the samples just moved, so the two stay aligned.
    void reflect_windows(bool horizontal);
    void transpose_windows();

public:
    /// @}

    float4      raw_pixel(int2 p, Target_ target = Target_Primary) const;
    float4      rgba_pixel(int2 p, Target_ target = Target_Primary) const;
    void        finalize();
    void        apply_exif_orientation();
    void        compute_color_transform();
    std::string to_string() const;

    /// Record the file's sample depth on every channel; see Channel::bits_per_sample.
    void set_bits_per_sample(int bits)
    {
        for (auto &c : channels) c.bits_per_sample = bits;
    }

    /// Whether an 'A' channel is coverage rather than ordinary data.
    bool alpha_is_transparency() const { return transparency != TransparencyType_None; }

    /// True when finalize() premultiplied `group`, so it must be divided back out; straight-alpha only.
    bool unpremultiplies(const ChannelGroup &group) const
    {
        return transparency == TransparencyType_Straight && group.num_channels > 1 && group_has_alpha(group.type);
    }

    /// Flatten the selected group into an interleaved buffer, applying a transfer function.
    /**
        `unpremultiply` divides the color channels by alpha before the transfer function, yielding straight
        samples. `premultiply_encoded` then multiplies them by alpha after the transfer function, which is the
        associated-alpha convention every TIFF writer uses. This differs from leaving `unpremultiply` off,
        which would multiply in linear light. See imageio/alpha.h.

        We fill an integer `T` to its full range, or, when `bits` is smaller than its width, to (2^bits - 1),
        so that the dither step matches the depth the file stores.
    */
    template <typename T>
    std::unique_ptr<T[]> as_interleaved(int *w, int *h, int *n, TransferFunction tf = {TransferFunction::Linear, 1.f},
                                        bool dither = true, bool unpremultiply = true, bool convert_to_sRGB = true,
                                        bool premultiply_encoded = false, int bits = 0) const;

    void draw_histogram();
    void draw_layer_groups(const Layer &layer, int img_idx, int &id, bool is_current, bool is_reference,
                           bool short_names, int &visible_group, float &scroll_to);
    void draw_layer_node(const LayerTreeNode &node, int img_idx, int &id, bool is_current, bool is_reference,
                         int &visible_group, float &scroll_to);
    int  draw_channel_tree(int img_idx, int &_id, bool is_current, bool is_reference, float &scroll_to)
    {
        int visible_group = 0;
        draw_layer_node(root, img_idx, _id, is_current, is_reference, visible_group, scroll_to);
        return visible_group;
    }

    /**
        For each visible channel in the image, draw a row into an imgui table.

        \param img_idx The index of the image in HDRViewApp's list of images (or -1). If non-negative, will be used to
                       set HDRViewApp's current image upon clicking on the row.
        \param id A unique integer id for imgui purposes. Is incremented for each added clickable row.
        \param is_current Is this the current image in HDRViewApp?
        \param is_reference Is this the reference image in HDRViewApp?
        \returns The number of displayed channel groups.
    */
    int  draw_channel_rows(int img_idx, int &id, bool is_current, bool is_reference, float &scroll_to);
    void draw_info();
    void draw_chromaticity_diagram(float width);
    void draw_colorspace();
    /// Draws the channel-statistics rows (Minimum/Average/Maximum/Std. Dev./# NaNs/# Infs) as PropertyEditor entries.
    /**
        Call this between ImGui::PE::Begin() and End(); the caller owns the table, which also contains entries
        that are not Image state.
    */
    void draw_channel_stats();

private:
    void                       build_layers_and_groups();
    std::map<std::string, int> channels_in_layer(const std::string &layer) const;
    void traverse_tree(const LayerTreeNode *node, std::function<void(const LayerTreeNode *, int)> callback,
                       int level = 0) const;
};

static_assert(std::is_copy_assignable_v<ImageMetadata>, "duplicate() copies the metadata base in one assignment");
static_assert(!std::is_copy_constructible_v<Image>, "an Image owns textures and statistics tasks; move it instead");

/**
    Widen an interleaved 8-bit buffer to three or four channels, for a format that requires at least three.

    We replicate a gray group's luma across red, green and blue, and give a U,V pair a zero third channel.
    Alpha, when the group has it, stays last.

    \param src        Interleaved samples, `w * h * n` of them
    \param gray       True when the group is a lone luma channel or luma plus alpha, false for a U,V pair
    \param[out] n_out Channel count of the returned buffer: 3, or 4 when the group carries alpha
*/
std::unique_ptr<uint8_t[]> widen_to_rgb(const uint8_t *src, int w, int h, int n, bool gray, int *n_out);

template <typename T>
std::unique_ptr<T[]> Image::as_interleaved(int *w, int *h, int *n, TransferFunction tf, bool dither, bool unpremultiply,
                                           bool convert_to_sRGB, bool premultiply_encoded, int bits) const
{
    // the largest code an integer T is filled to
    float max_code = 0.f;
    if constexpr (std::is_integral_v<T>)
        max_code = bits > 0 ? float((1u << bits) - 1u) : float(std::numeric_limits<T>::max());
    const ChannelGroup &group = groups[selected_group];

    *w = size().x;
    *h = size().y;
    *n = group.num_channels;

    // Alpha is not a color: it gets no transfer function, and we divide the group's other channels by it when
    // the caller requests straight alpha.
    const Channel *alpha = group_has_alpha(group.type) ? &channels[group.channels[*n - 1]] : nullptr;

    const bool luminance_chroma = group.type == ChannelGroup::YC_Channels || group.type == ChannelGroup::YCA_Channels;

    std::unique_ptr<T[]> pixels(new T[(*w) * (*h) * (*n)]);

    int block_size = std::max(1, 1024 * 1024 / (*w));

    if (*n >= 3)
    {
        // process RGB channels together
        parallel_for(blocked_range<int>(0, *h, block_size),
                     [this, alpha, w = *w, n = *n, data = pixels.get(), tf, dither, unpremultiply, convert_to_sRGB,
                      luminance_chroma, premultiply_encoded, max_code](int begin_y, int end_y, int, int)
                     {
                         int y_stride = w * n;
                         for (int y = begin_y; y < end_y; ++y)
                             for (int x = 0; x < w; ++x)
                             {
                                 float3 rgb{channels[groups[selected_group].channels[0]](x, y),
                                            channels[groups[selected_group].channels[1]](x, y),
                                            channels[groups[selected_group].channels[2]](x, y)};

                                 // A luminance-chroma group stores RY,Y,BY, not RGB. We convert as the
                                 // viewport does, so an exported file matches the display.
                                 if (luminance_chroma)
                                     rgb = YC_to_RGB(rgb, luminance_weights);

                                 if (convert_to_sRGB)
                                     rgb = mul(M_to_sRGB, rgb);

                                 // unpremultiply alpha
                                 if (alpha && unpremultiply)
                                     rgb /= std::max(k_small_alpha, (*alpha)(x, y));

                                 // Apply transfer function to RGB triple
                                 float3 rgb_out = from_linear(rgb, tf);

                                 // Associated alpha multiplies the encoded samples, so we apply it after
                                 // the transfer function and before quantization.
                                 if (alpha && premultiply_encoded)
                                     rgb_out *= (*alpha)(x, y);

                                 auto rgba_pixel = data + y * y_stride + n * x;
                                 for (int c = 0; c < 3; ++c)
                                     rgba_pixel[c] = (std::is_integral_v<T>)
                                                         ? quantize_full<T>(rgb_out[c], x, y, dither, max_code)
                                                         : T(rgb_out[c]);

                                 // Copy alpha if present
                                 if (alpha)
                                     rgba_pixel[3] = std::is_integral_v<T>
                                                         ? quantize_full<T>((*alpha)(x, y), x, y, dither, max_code)
                                                         : T((*alpha)(x, y));
                             }
                     });
    }
    else
    {
        // A one- or two-channel group: a lone channel, a U,V pair, or gray plus alpha.
        parallel_for(blocked_range<int>(0, *h, block_size),
                     [this, alpha, w = *w, n = *n, data = pixels.get(), tf, dither, unpremultiply, premultiply_encoded,
                      max_code](int begin_y, int end_y, int, int)
                     {
                         int y_stride  = w * n;
                         int num_color = alpha ? n - 1 : n;
                         for (int y = begin_y; y < end_y; ++y)
                             for (int x = 0; x < w; ++x)
                             {
                                 auto out = data + y * y_stride + n * x;
                                 for (int c = 0; c < num_color; ++c)
                                 {
                                     float v = channels[groups[selected_group].channels[c]](x, y);

                                     // unpremultiply alpha
                                     if (alpha && unpremultiply)
                                         v /= std::max(k_small_alpha, (*alpha)(x, y));

                                     v = from_linear(v, tf);
                                     if (alpha && premultiply_encoded)
                                         v *= (*alpha)(x, y);

                                     out[c] =
                                         std::is_integral_v<T> ? quantize_full<T>(v, x, y, dither, max_code) : T(v);
                                 }

                                 if (alpha)
                                     out[num_color] = std::is_integral_v<T>
                                                          ? quantize_full<T>((*alpha)(x, y), x, y, dither, max_code)
                                                          : T((*alpha)(x, y));
                             }
                     });
    }

    return pixels;
}
