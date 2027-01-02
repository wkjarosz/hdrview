/** \file new_image.cpp
    \author Wojciech Jarosz
*/

#include "new_image.h"

#include "app.h"
#include "dithermatrix256.h"
#include "fonts.h"
#include "image.h"
#include "imageio/image_loader.h"
#include "imgui_ext.h"
#include "texture.h"

#include "misc/cpp/imgui_stdlib.h"

#include <half.h>
#include <hello_imgui/hello_imgui.h>
#include <tuple>

using namespace std;
using HelloImGui::EmSize;

/// Dither \p c and round it to one of \p levels values between 0 and 1.
/**
    This follows https://computergraphics.stackexchange.com/a/8777. The dither has a triangular distribution on [-1, 1],
    except near 0 and 1, where we use a uniform one on [-0.5, 0.5].
*/
static float dither_quantize(float c, int levels, int2 p, float amount)
{
    const float cmax     = float(levels) - 1.f;
    const float ci       = c * cmax;
    const bool  near_end = ci - amount + 0.5f < 0.f || ci + amount + 0.5f >= cmax + 1.f;
    const float d        = near_end ? box_dither(p.x, p.y) : 2.f * tent_dither(p.x, p.y);
    return std::floor(std::clamp(ci + amount * d + 0.5f, 0.f, cmax)) / cmax;
}

/// Converts colors to and from the space in which we blend them.
class Blender
{
public:
    Blender(BlendSpace space, const Chromaticities &gamut) : m_space(space)
    {
        color_conversion_matrix(m_to_sRGB, gamut, Chromaticities{});
        m_from_sRGB = la::inverse(m_to_sRGB);
    }

    float4 encode(const float4 &c) const
    {
        switch (m_space)
        {
        case BlendSpace_sRGB: return {linear_to_sRGB(c.xyz()), c.w};
        case BlendSpace_Perceptual:
        {
            const float3 Lab = linear_sRGB_to_Oklab(la::mul(m_to_sRGB, c.xyz()));
            return {Oklab_L_to_Lr(Lab.x), Lab.y, Lab.z, c.w};
        }
        case BlendSpace_Log:
            return {la::apply([](float v) { return std::copysign(std::log2(1.f + std::abs(v) / k_log_offset), v); },
                              c.xyz()),
                    c.w};
        default: return c;
        }
    }

    /// Inverse of encode().
    float4 decode(const float4 &c) const
    {
        switch (m_space)
        {
        case BlendSpace_sRGB: return {sRGB_to_linear(c.xyz()), c.w};
        case BlendSpace_Perceptual:
            return {la::mul(m_from_sRGB, Oklab_to_linear_sRGB({Oklab_Lr_to_L(c.x), c.y, c.z})), c.w};
        case BlendSpace_Log:
            return {la::apply([](float v) { return std::copysign(k_log_offset * (std::exp2(std::abs(v)) - 1.f), v); },
                              c.xyz()),
                    c.w};
        default: return c;
        }
    }

private:
    /// We add this to a value before taking its logarithm, which would be infinite for black.
    static constexpr float k_log_offset = 1.f / 1024.f;

    BlendSpace m_space;
    float3x3   m_to_sRGB{la::identity}, m_from_sRGB;
};

/// Return a function that computes the channels of a pixel of \p desc, before we premultiply them.
static auto pixel_function(const NewImage &desc, const float3 &luminance_weights)
{
    const auto to_channels = [gray = desc.channels == NewImageChannels_Gray, luminance_weights](const float4 &c)
    { return gray ? float4{float3{la::dot(luminance_weights, c.xyz())}, 1.f} : c; };
    const Blender    blender(desc.blend_space, desc.gamut);
    array<float4, 4> corners;
    for (size_t i = 0; i < 4; ++i)
        corners[i] =
            blender.encode(float4{desc.corners[i].xyz() * std::pow(2.f, desc.corner_exposures[i]), desc.corners[i].w});

    return [desc, corners, blender, to_channels, color = to_channels(desc.color)](int2 p) -> float4
    {
        switch (desc.pattern)
        {
        case NewImagePattern_Gradient:
        {
            const float2 uv = (float2(p) + 0.5f) / float2(desc.size);
            float4       v  = to_channels(blender.decode(
                la::lerp(la::lerp(corners[0], corners[1], uv.x), la::lerp(corners[2], corners[3], uv.x), uv.y)));
            if (desc.levels > 1)
                for (int c = 0; c < 4; ++c) v[c] = dither_quantize(v[c], desc.levels, p, desc.dither);
            return v;
        }
        case NewImagePattern_Dither:
        {
            const float d = (desc.tent ? tent_dither(p.x, p.y) : box_dither(p.x, p.y)) + 0.5f;
            return float4{float3{d * desc.range.size().x + desc.range.min.x}, 1.f};
        }
        default: return color;
        }
    };
}

/// Call \p f with every pixel of an image of size \p size, on several threads.
template <typename F>
static void for_each_pixel(int2 size, F &&f)
{
    parallel_for(blocked_range<int>(0, size.y, std::max(1, 1024 * 1024 / size.x)),
                 [&](int begin_y, int end_y, int, int)
                 {
                     for (int y = begin_y; y < end_y; ++y)
                         for (int x = 0; x < size.x; ++x) f(int2{x, y});
                 });
}

ImagePtr make_new_image(const NewImage &desc)
{
    check_image_dimensions(desc.size.x, desc.size.y, "New image");

    static constexpr int num_channels[] = {1, 3, 4};
    auto                 img            = make_shared<Image>(desc.size, num_channels[desc.channels]);
    img->filename                       = desc.name;
    img->chromaticities                 = desc.gamut;
    img->compute_color_transform(); // for luminance_weights

    for_each_pixel(desc.size,
                   [&, pixel = pixel_function(desc, img->luminance_weights)](int2 p)
                   {
                       float4 v = pixel(p);
                       if (desc.channels == NewImageChannels_RGBA)
                           v = float4{v.xyz() * v.w, v.w}; // an image stores its colors premultiplied
                       for (size_t c = 0; c < img->channels.size(); ++c) img->channels[c](p) = v[int(c)];
                   });

    img->finalize();
    return img;
}

void set_linear_gradient(NewImage &desc, const float4 &start, const float4 &end, float degrees)
{
    const float   angle = degrees * 3.14159265358979f / 180.f;
    const float2  direction{std::cos(angle), -std::sin(angle)}; // y points down
    const float2  size{desc.size};
    const float   length = la::dot(size, la::abs(direction)); // of the image along the direction
    const Blender blender(desc.blend_space, desc.gamut);
    const float4  a = blender.encode(start), b = blender.encode(end);
    for (size_t i = 0; i < 4; ++i)
    {
        const float2 from_center = size * float2{i % 2 ? 0.5f : -0.5f, i / 2 ? 0.5f : -0.5f};
        desc.corners[i]          = blender.decode(la::lerp(a, b, la::dot(from_center, direction) / length + 0.5f));
        desc.corner_exposures[i] = extract_exposure(desc.corners[i]);
    }
}

namespace
{

using Fill = int;
enum Fill_ : Fill
{
    Fill_White = 0,
    Fill_Black,
    Fill_Transparent,
    Fill_Foreground,
    Fill_Background,
    Fill_Custom,
    Fill_Gradient,
    Fill_Dither,
    Fill_COUNT
};

struct Preset
{
    const char *name;
    int2        size;
};

constexpr Preset k_presets[] = {{"HD", {1920, 1080}},
                                {"4K UHD", {3840, 2160}},
                                {"Environment map, 2K", {2048, 1024}},
                                {"Environment map, 4K", {4096, 2048}},
                                {"Square", {512, 512}},
                                {"Square", {1024, 1024}},
                                {"Square", {2048, 2048}},
                                {"Square", {4096, 4096}}};

} // namespace

/// Draw the menu of common sizes, which shows the name of the preset that \p size matches, if any.
static void preset_combo(int2 &size)
{
    const char *preview = "Custom";
    for (const Preset &p : k_presets)
        if (p.size == size)
            preview = p.name;

    if (!ImGui::BeginCombo("Preset", preview, ImGuiComboFlags_HeightLargest))
        return;

    const auto current = hdrview()->current_image();
    ImGui::BeginDisabled(!current);
    if (ImGui::Selectable("Current image"))
        size = current->size();
    ImGui::EndDisabled();

    ImGui::BeginDisabled(!hdrview()->can_open_clipboard_image());
    if (ImGui::Selectable("Clipboard image"))
        read_clipboard_size(*hdrview(), [&size](int2 s) { size = s; });
    ImGui::EndDisabled();

    ImGui::Separator();
    for (const Preset &p : k_presets)
        if (ImGui::Selectable(fmt::format("{} ({} x {})", p.name, p.size.x, p.size.y).c_str(), p.size == size))
            size = p.size;
    ImGui::EndCombo();
}

/// Draw \p text where the labels of the full-width widgets are, beside an item that starts at \p left.
static void side_label(float left, const char *text)
{
    ImGui::SameLine();
    ImGui::SetCursorPosX(left + ImGui::CalcItemWidth() + ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
}

/// The fields of \p d that determine the colors of its pixels.
static auto appearance(const NewImage &d)
{
    return make_tuple(d.size, d.channels, d.gamut, d.pattern, d.color, d.corners, d.corner_exposures, d.blend_space,
                      d.levels, d.dither, d.tent, d.range);
}

NewImageDialog::NewImageDialog()  = default;
NewImageDialog::~NewImageDialog() = default;

float4 NewImageDialog::ExposedColor::value() const { return {color.xyz() * std::pow(2.f, exposure), color.w}; }

/// Return \p color at \p exposure as the viewport would show it, encoded for the GUI.
float4 NewImageDialog::shown(const float4 &color, float exposure) const
{
    const float3 rgb = la::mul(m_to_sRGB, color.xyz() * std::pow(2.f, exposure));
    return float4{linear_to_sRGB(hdrview()->tonemap_value(float4{rgb, 1.f})).xyz(),
                  m_desc.channels == NewImageChannels_RGBA ? color.w : 1.f};
}

/// Draw a swatch of \p color at \p exposure, which opens a picker for both; return whether the user changed them.
bool NewImageDialog::swatch(const char *name, float4 &color, float &exposure) const
{
    const ImVec4              c = shown(color, exposure);
    ImGui::ColorSwatchOptions options;
    options.picker_flags =
        ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoSidePreview |
        (m_desc.channels == NewImageChannels_RGBA ? ImGuiColorEditFlags_AlphaBar : ImGuiColorEditFlags_NoAlpha);
    options.shown    = &c;
    options.tooltip  = name;
    options.exposure = &exposure;
    return ImGui::ColorSwatch(name, color, ImGui::GetFrameHeight(), options);
}

/// Draw fields for the values of the custom color and a swatch that opens its picker.
void NewImageDialog::draw_custom_color()
{
    const float left = ImGui::GetCursorPosX(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - gap);
    ImGui::ColorEdit4("##values", &m_custom.x,
                      ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_NoSmallPreview |
                          (m_desc.channels == NewImageChannels_RGBA ? 0 : ImGuiColorEditFlags_NoAlpha));
    ImGui::Tooltip("Linear values in the image's color gamut, which may exceed 1.");

    // We keep what the picker edits, since a dark color with a high exposure has the same values as a brighter one
    // with a lower exposure. We derive it from the values again only when the user edits them.
    if (m_custom != m_custom_picker.value())
    {
        m_custom_picker.color    = m_custom;
        m_custom_picker.exposure = extract_exposure(m_custom_picker.color);
        m_custom                 = m_custom_picker.value();
    }
    ImGui::SameLine(0.f, gap);
    if (swatch("Custom color", m_custom_picker.color, m_custom_picker.exposure))
        m_custom = m_custom_picker.value();
    side_label(left, "Color");
}

/// Draw the gradient's options, apart from the swatches of four corner colors.
void NewImageDialog::draw_gradient()
{
    if (!m_has_gradient)
    {
        const PaintColors &paint = hdrview()->toolbox().colors;
        m_start                  = {paint.foreground, paint.foreground_exposure};
        m_end                    = {paint.background, paint.background_exposure};
        m_has_gradient           = true;
    }

    const float left = ImGui::GetCursorPosX(), width = ImGui::CalcItemWidth();
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;

    int type = m_linear ? 0 : 1;
    if (ImGui::Combo("Gradient", &type, "Linear\0Four corners\0"))
        m_linear = type == 0;
    ImGui::Tooltip("Four corners starts from the linear gradient's colors.");

    ImGui::Combo("Blend in", &m_desc.blend_space,
                 "Linear light\0sRGB (most other apps)\0Perceptual\0Stops (logarithmic)\0");
    ImGui::Tooltip("The space in which to blend the colors. Linear light mixes them as real light mixes, sRGB and "
                   "perceptual blends look more even, and stops change the exposure at a constant rate.");

    if (m_linear)
    {
        swatch("Start color", m_start.color, m_start.exposure);
        ImGui::SameLine(0.f, gap);
        if (ImGui::IconButton(ICON_MY_FLIP_HORIZ "##Swap"))
            std::swap(m_start, m_end);
        ImGui::Tooltip("Swap the two colors.");
        ImGui::SameLine(0.f, gap);
        swatch("End color", m_end.color, m_end.exposure);
        ImGui::SameLine(0.f, gap);
        ImGui::SetNextItemWidth(left + width - ImGui::GetCursorPosX());
        ImGui::SliderFloat("##angle", &m_degrees, -180.f, 180.f, "Angle: %.0f\xc2\xb0");
        ImGui::Tooltip("The direction from the first color to the second, counterclockwise from left to right.");
        side_label(left, "Colors");
        set_linear_gradient(m_desc, m_start.value(), m_end.value(), m_degrees);
    }

    const float half_width = 0.5f * (width - gap);
    ImGui::SetNextItemWidth(half_width);
    ImGui::SliderInt("##levels", &m_desc.levels, 1, 256, m_desc.levels > 1 ? "%d levels" : "Off",
                     ImGuiSliderFlags_AlwaysClamp);
    ImGui::Tooltip("Round each channel to this many evenly spaced levels between 0 and 1.");
    ImGui::SameLine(0.f, gap);
    ImGui::BeginDisabled(m_desc.levels <= 1);
    ImGui::SetNextItemWidth(left + width - ImGui::GetCursorPosX());
    ImGui::SliderFloat("##dither", &m_desc.dither, 0.f, 1.f, "Dither: %.2f");
    ImGui::Tooltip("The amount of dither to add before rounding, which hides the steps between levels.");
    ImGui::EndDisabled();
    side_label(left, "Quantize");
}

/// Draw the new image scaled down, with the swatches of a gradient's four corner colors over its corners.
/**
    We fit it into \p largest, and center it there. Without \p fixed_height, we leave no space above and below it.
*/
void NewImageDialog::draw_preview(const float2 &largest, bool fixed_height)
{
    const float  gap = ImGui::GetStyle().ItemInnerSpacing.x, button = ImGui::GetFrameHeight();
    const float2 size{m_desc.size};
    const float  ratio = hdrview()->pixel_ratio();
    const float  scale = std::min(largest.x / size.x, largest.y / size.y);

    // We compute the preview at the resolution of the screen, with the function that computes the new image.
    NewImage small = m_desc;
    small.size     = la::max(int2(la::round(size * scale * ratio)), int2{1});
    if (!m_preview || appearance(small) != appearance(m_previewed))
    {
        if (!m_preview || m_preview->size() != small.size)
            m_preview = make_unique<Texture>(Texture::PixelFormat::RGBA, Texture::ComponentFormat::Float16, small.size,
                                             Texture::InterpolationMode::Nearest, Texture::InterpolationMode::Nearest);
        Image colors(int2{1}, 3);
        colors.chromaticities = m_desc.gamut;
        colors.compute_color_transform(); // for luminance_weights

        vector<half> data(4 * size_t(small.size.x) * size_t(small.size.y));
        for_each_pixel(small.size,
                       [&, pixel = pixel_function(small, colors.luminance_weights)](int2 p)
                       {
                           // as the viewport shows it, over the viewport's background
                           float4 v = pixel(p);
                           if (m_desc.channels != NewImageChannels_RGBA)
                               v.w = 1.f;
                           const float4 t          = hdrview()->tonemap_value({la::mul(m_to_sRGB, v.xyz()) * v.w, v.w});
                           const float3 background = shader::background_at(
                               hdrview()->background_mode(), hdrview()->background_color().xyz(), float2(p));
                           v = float4{linear_to_sRGB(t.xyz() + background * (1.f - v.w)), 1.f};
                           for (int c = 0; c < 4; ++c)
                               data[4 * (size_t(p.y) * size_t(small.size.x) + size_t(p.x)) + size_t(c)] = v[c];
                       });
        m_preview->upload(reinterpret_cast<const uint8_t *>(data.data()));
        m_previewed = small;
    }

    const bool corner_colors = m_desc.pattern == NewImagePattern_Gradient && !m_linear;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(corner_colors ? "Corner colors" : "Preview");

    const float2 pos        = ImGui::GetCursorScreenPos();
    const float2 shown_size = float2(small.size) / ratio;
    const float2 swatches   = la::max(shown_size, float2{2.f * button + 3.f * gap}); // the area with one at each corner
    const float2 box{largest.x, fixed_height ? largest.y : swatches.y};
    const float2 lo = la::round((pos + 0.5f * (box - shown_size)) * ratio) / ratio, hi = lo + shown_size;
    ImDrawList  *dl = ImGui::GetWindowDrawList();
    dl->AddImage((ImTextureID)(intptr_t)m_preview->texture_handle(), lo, hi);
    // a faded text color, since ImGuiCol_Border is nearly black in our dark themes
    dl->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Text, 0.4f), 0.f, 1.f, ImDrawFlags_StrokeOutside);
    ImGui::Dummy(box);

    if (corner_colors)
    {
        static constexpr const char *names[] = {"Top-left color", "Top-right color", "Bottom-left color",
                                                "Bottom-right color"};
        const float2                 first = pos + 0.5f * (box - swatches) + gap, step = swatches - button - 2.f * gap;
        for (size_t i = 0; i < 4; ++i)
        {
            ImGui::SetCursorScreenPos(first + step * float2(i % 2, i / 2));
            swatch(names[i], m_desc.corners[i], m_desc.corner_exposures[i]);
        }
        ImGui::SetCursorScreenPos(pos);
        ImGui::Dummy(box);
    }
}

void NewImageDialog::draw_dither_pattern()
{
    ImGui::DragFloatRange2("Range", &m_desc.range.min.x, &m_desc.range.max.x, 0.01f, -FLT_MAX, FLT_MAX, "min: %.3f",
                           "max: %.3f");
    ImGui::CompactCheckbox("Tent distribution", &m_desc.tent);
    ImGui::Tooltip("Values near the middle of the range occur more often, instead of all equally often.");
}

void NewImageDialog::draw(bool &open)
{
    // before BeginModalDialog(), which resets `open`
    if (open)
    {
        const auto img = hdrview()->current_image();
        m_desc.size    = img ? img->size() : k_presets[0].size;
        m_desc.gamut   = img && img->chromaticities ? *img->chromaticities : Chromaticities{};
        m_desc.name    = "Untitled";
    }

    if (!ImGui::BeginModalDialog("New image...", open, ImGui::DialogPosition::Center))
    {
        m_preview.reset();
        return;
    }

    ImGui::BeginGroup();
    ImGui::PushItemWidth(EmSize(15.f));
    ImGui::InputText("Name", &m_desc.name);

    preset_combo(m_desc.size);
    if (ImGui::InputInt2("Size", &m_desc.size.x))
        m_desc.size = la::max(m_desc.size, int2{1});
    ImGui::Tooltip("Width and height, in pixels.");

    if (ImGui::Combo("Channels", &m_desc.channels, "Gray\0RGB\0RGBA\0") && m_desc.channels != NewImageChannels_RGBA &&
        m_fill == Fill_Transparent)
        m_fill = Fill_White;

    if (ImGui::BeginCombo("Color gamut", color_gamut_name(named_color_gamut(m_desc.gamut)),
                          ImGuiComboFlags_HeightLargest))
    {
        for (ColorGamut n = ColorGamut_FirstNamed; n <= ColorGamut_LastNamed; ++n)
            if (ImGui::Selectable(color_gamut_name(ColorGamut_(n)), named_color_gamut(m_desc.gamut) == n))
                m_desc.gamut = gamut_chromaticities(ColorGamut_(n));
        ImGui::EndCombo();
    }
    color_conversion_matrix(m_to_sRGB, m_desc.gamut, Chromaticities{});

    static const char *fill_names[] = {"White",  "Black",    "Transparent",   "Foreground color", "Background color",
                                       "Custom", "Gradient", "Dither pattern"};
    if (ImGui::BeginCombo("Fill", fill_names[m_fill]))
    {
        for (Fill f = 0; f < Fill_COUNT; ++f)
        {
            ImGui::BeginDisabled(f == Fill_Transparent && m_desc.channels != NewImageChannels_RGBA);
            if (ImGui::Selectable(fill_names[f], f == m_fill))
                m_fill = f;
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    m_desc.pattern = m_fill == Fill_Gradient ? NewImagePattern_Gradient
                     : m_fill == Fill_Dither ? NewImagePattern_Dither
                                             : NewImagePattern_Solid;

    // We indent the options of the fill, and shorten them so that their labels line up with the others.
    const float indent = EmSize(1.f);
    ImGui::Indent(indent);
    ImGui::PushItemWidth(ImGui::CalcItemWidth() - indent);
    if (m_fill == Fill_Custom)
        draw_custom_color();
    else if (m_fill == Fill_Gradient)
        draw_gradient();
    else if (m_fill == Fill_Dither)
        draw_dither_pattern();
    ImGui::PopItemWidth();
    ImGui::Unindent(indent);

    if (m_desc.pattern == NewImagePattern_Solid)
    {
        const PaintColors &paint    = hdrview()->toolbox().colors;
        const float4       colors[] = {float4{1.f},     float4{0.f, 0.f, 0.f, 1.f}, float4{0.f},
                                       paint.exposed(), paint.exposed(true),        m_custom};
        m_desc.color                = colors[m_fill];
    }
    ImGui::PopItemWidth();
    ImGui::EndGroup();

    // The preview is beside the options, as tall as the rows that every fill has, or below them on a narrow screen.
    const ImGuiStyle &style   = ImGui::GetStyle();
    const float       row     = ImGui::GetFrameHeightWithSpacing();
    float2            largest = {EmSize(16.f), 5.f * row - style.ItemSpacing.y};
    const float       gap     = 2.f * style.ItemSpacing.x;
    const bool        beside =
        ImGui::GetItemRectSize().x + gap + largest.x + 2.f * style.WindowPadding.x <= ImGui::GetMainViewport()->Size.x;
    if (beside)
        ImGui::SameLine(0.f, gap);
    else
        largest.x = EmSize(15.f); // the width of the options
    ImGui::BeginGroup();
    draw_preview(largest, beside);
    ImGui::EndGroup();
    ImGui::Spacing();

    const auto result = ImGui::DialogButtons("Create");
    if (result == ImGui::DialogResult::Confirm)
    {
        if (m_desc.name.empty())
            m_desc.name = "Untitled";
        try
        {
            auto img = make_new_image(m_desc);
            hdrview()->add_image_beside_current(img, "");
            img->history = CommandHistory{}; // not unsaved, since the user can easily create it again
        }
        catch (const exception &e)
        {
            spdlog::error("Could not create the image: {}", e.what());
        }
    }
    if (result != ImGui::DialogResult::None)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
