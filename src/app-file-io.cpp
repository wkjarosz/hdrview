#include "app.h"
#include "common.h"
#include "imageio/save_options.h"

#include "image.h"
#include "version.h"
#include <algorithm>
#include <fstream>
#include <hello_imgui/dpi_aware.h>
#include <miniz.h>
#include <sstream>
#include <string>

#include "imageio/exr.h"
#include "imageio/hdr_metadata.h"
#include "imageio/heif.h"
#include "imageio/j2k.h"
#include "imageio/jpg.h"
#include "imageio/jxl.h"
#include "imageio/pfm.h"
#include "imageio/png.h"
#include "imageio/qoi.h"
#include "imageio/stb.h"
#include "imageio/tiff.h"
#include "imageio/uhdr.h"
#include "imageio/webp.h"
#include "imgui.h"
#include "imgui_ext.h"

#include "platform_utils.h"
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten_browser_file.h>
#endif

using namespace std;

namespace
{

// Stable, lowercase snake_case identifiers for enum values as stored in .hsess session files. They are
// independent of the GUI's display strings (blend_mode_names()/channel_names() in common.cpp), so relabeling a
// dropdown cannot change the meaning of an existing session file.
const char *const g_blend_mode_ids[BlendMode_COUNT] = {
    "normal",     "multiply",           "divide", "add", "average", "subtract", "relative_subtract",
    "difference", "relative_difference"};
const char *const g_tonemap_ids[Tonemap_COUNT]  = {"gamma", "false_color", "positive_negative"};
const char *const g_channel_ids[Channels_COUNT] = {"rgba", "rgb", "red", "green", "blue", "alpha", "y"};
const char *const g_bg_mode_ids[BackgroundMode_COUNT] = {"black", "white", "dark_checker", "light_checker",
                                                         "custom_color"};
// A session records the alpha override the user chose, not the resulting interpretation, so without an override
// we interpret the file again, and a corrected loader or an edited file takes effect. The last entry is the
// "no override" case, so this table is one longer than the enum.
const char *const g_transparency_type_ids[TransparencyType_COUNT + 1] = {"none", "premultiplied-linear",
                                                                         "premultiplied-nonlinear", "straight", ""};

template <typename Enum, size_t N>
string enum_to_id(Enum value, const char *const (&ids)[N])
{
    size_t i = (size_t)value;
    return ids[i < N ? i : 0];
}

template <typename Enum, size_t N>
Enum id_to_enum(const json &j, const char *key, const char *const (&ids)[N], Enum default_value)
{
    if (!j.contains(key))
        return default_value;
    string id = j.value<string>(key, ids[(size_t)default_value]);
    for (size_t i = 0; i < N; ++i)
        if (id == ids[i])
            return (Enum)i;
    spdlog::warn("Unrecognized '{}' value '{}' in session file; using default.", key, id);
    return default_value;
}

// The alpha override of an image entry, empty when it uses the file's own interpretation.
optional<TransparencyType> transparency_override_from_id(const json &j)
{
    auto at = id_to_enum(j, "transparency_override", g_transparency_type_ids, TransparencyType_COUNT);
    return at == TransparencyType_COUNT ? optional<TransparencyType>{} : at;
}

// Checks "type"/"version" on a parsed session manifest (`source_name` is a filename or zip archive name, for the
// log message only). False means `j` is not a session, which callers should treat as such, not as a failure.
bool validate_session_manifest(const json &j, const string &source_name)
{
    if (j.value<string>("type", "") != "HDRView session")
    {
        spdlog::error("'{}' does not look like an HDRView session.", source_name);
        return false;
    }

    if (auto v = parse_version(j.value<string>("version", "")))
    {
        if (v->combined() > version_combined())
            spdlog::warn("'{}' was saved by a newer version of HDRView ({}.{}.{}) than this one ({}.{}.{}); some "
                         "things may not load correctly.",
                         source_name, v->major, v->minor, v->patch, version_major(), version_minor(), version_patch());
    }
    else
        spdlog::warn("'{}' has an unrecognized version; attempting to load anyway.", source_name);

    return true;
}

/// Whether a rendition of \p img, blended with \p reference, has alpha, that is, whether either displayed group does.
bool rendition_has_alpha(const ConstImagePtr &img, const ConstImagePtr &reference)
{
    auto has_alpha = [](const ConstImagePtr &i, Target_ target)
    { return i && group_has_alpha(i->groups[i->active_group_index(target)].type); };
    return has_alpha(img, Target_Primary) || has_alpha(reference, Target_Secondary);
}

} // namespace

void HDRViewApp::draw_save_dialog(bool &open, SaveMode mode)
{
    const bool  rendition = mode == SaveMode_Rendition;
    static bool folded    = false;
    // the title bar's close button acts like Cancel, which only closes the dialog
    if (begin_navigable_dialog(rendition ? "Export rendition..." : "Save as...", open, folded))
    {
        // Define enum for save formats
        enum Format_
        {
            Format_BMP_STB = 0,
            Format_HDR_STB,
            Format_HEIF,
            Format_AVIF,
            Format_JPEG_LIBJPEG,
            Format_JPEG_STB,
            Format_JPEG_UHDR,
            Format_JPEG_XL,
            Format_JPEG2000,
            Format_WEBP,
            Format_EXR,
            Format_PFM,
            Format_PNG_LIBPNG,
            Format_PNG_STB,
            Format_QOI,
            Format_TGA_STB,
            Format_TIFF,
            Format_Last = Format_TIFF
        };
        static Format_ save_format = Format_EXR;

        static bool format_enabled[Format_Last + 1] = {true, true,
#if HDRVIEW_ENABLE_LIBHEIF
                                                       true, true,
#else
                                                       false, false,
#endif
#if HDRVIEW_ENABLE_LIBJPEG
                                                       true,
#else
                                                       false,
#endif
                                                       true,
#if HDRVIEW_ENABLE_LIBUHDR
                                                       true,
#else
                                                       false,
#endif
#if HDRVIEW_ENABLE_LIBJXL
                                                       true,
#else
                                                       false,
#endif
#if HDRVIEW_ENABLE_J2K
                                                       true,
#else
                                                       false,
#endif
#if HDRVIEW_ENABLE_LIBWEBP
                                                       true,
#else
                                                       false,
#endif
                                                       true, true,
#if HDRVIEW_ENABLE_LIBPNG
                                                       true,
#else
                                                       false,
#endif
                                                       true, true, true,
#if HDRVIEW_ENABLE_LIBTIFF
                                                       true
#else
                                                       false
#endif
        };

        // Array of format names
        // clang-format off
        static const char *save_format_names[Format_Last + 1] = {
            "BMP (stb)",
            "HDR (stb)",
            "HEIF",
            "AVIF",
            "JPEG (libjpeg)",
            "JPEG (stb)",
            "JPEG (UltraHDR)",
            "JPEG-XL",
            "JPEG 2000",
            "WebP",
            "OpenEXR",
            "PFM",
            "PNG (libpng)",
            "PNG (stb)",
            "QOI",
            "TGA (stb)",
            "TIFF"
            };
        // clang-format on

        // filename extensions for each of the above
        // clang-format off
        static const char *save_format_extensions[Format_Last + 1] = {
            ".bmp",
            ".hdr",
            ".heif",
            ".avif",
            ".jpg",
            ".jpg",
            ".jpg",
            ".jxl",
            ".jp2",
            ".webp",
            ".exr",
            ".pfm",
            ".png",
            ".png",
            ".qoi",
            ".tga",
            ".tiff"
        };
        // clang-format on

        // ImGui::PushItemWidth(-HelloImGui::EmSize(10));

        // Ultra HDR stores two renditions of the view, so Save as, which writes the data, does not offer it
        const auto offered = [&](int i)
        { return format_enabled[i] && (mode == SaveMode_Rendition || i != Format_JPEG_UHDR); };
        if (!offered(save_format))
            save_format = Format_EXR;

        // the image properties passed to the format's options, and the options' report on the chosen encoding
        SaveContext ctx;
        // every format's options and the rendition's share a table ID, so their columns have the same widths
        ctx.table     = "##save options";
        ctx.rendition = mode == SaveMode_Rendition;
        if (auto img = current_image())
            ctx.wide_gamut = img->chromaticities && named_color_gamut(*img->chromaticities) != ColorGamut_sRGB_BT709;

        ImGui::BeginGroup();

        ImGui::PushFont(font("sans bold"), 0.f);
        ImGui::TextUnformatted("File format:");
        ImGui::PopFont();
        // ImGui::SetNextItemWidth(HelloImGui::EmSize(10.f));
        // the list and the options beside it share one height, tall enough for most formats' options; each
        // scrolls when its content does not fit
        const float column_height = HelloImGui::EmSize(17.f) + 3 * ImGui::GetFrameHeightWithSpacing();
        if (ImGui::BeginListBox("##File format", ImVec2{HelloImGui::EmSize(8.f), column_height}))
        {
            for (int i = 0; i <= Format_Last; ++i)
            {
                if (!offered(i))
                    continue;
                bool is_selected = (save_format == i);
                // keyboard navigation moves the focus, and the selection follows the focus
                if (ImGui::Selectable(save_format_names[i], is_selected) || (ImGui::IsItemFocused() && !is_selected))
                    save_format = (Format_)i;
                if (is_selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndListBox();
        }
        ImGui::EndGroup();

        // ImGui::Spacing();
        // ImGui::Indent();
        ImGui::SameLine();

        ImGui::BeginGroup();
        ImGui::PushFont(font("sans bold"), 0.f);
        ImGui::TextUnformatted("Options:");
        ImGui::PopFont();
        ImGui::BeginChild("##Options", ImVec2{HelloImGui::EmSize(28.f), column_height}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground);

        // the image to save, and for a gain map the SDR rendition it also needs
        std::function<void(const Image &, std::ostream &, const std::string_view, const Image *)> save_func;
        // the format's default output, unless one of its options overrides it
        std::string save_extension = save_format_extensions[save_format];

        switch (save_format)
        {
        case Format_JPEG_LIBJPEG:
        {
            auto opts = jpg_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_jpg_image(img, os, filename, opts); };
        }
        break;

        // two entries, so the file's extension always matches its codec: AVIF is AV1 by definition, while a
        // .heif may contain HEVC, JPEG or JPEG 2000
        case Format_HEIF:
        case Format_AVIF:
        {
            auto opts = heif_parameters_gui(save_format == Format_AVIF ? HEIFCodec::AV1 : HEIFCodec::HEIF, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_heif_image(img, os, filename, opts); };
        }
        break;

        case Format_JPEG_UHDR:
        {
            auto opts = uhdr_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename,
                               const Image *sdr_base) { save_uhdr_image(img, os, filename, opts, sdr_base); };
        }
        break;

        case Format_JPEG_XL:
        {
            auto opts = jxl_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *sdr)
            { save_jxl_image(img, os, filename, opts, sdr); };
        }
        break;

        case Format_JPEG2000:
        {
            auto opts = j2k_parameters_gui(ctx);
            // the container is one of its options, so the extension follows that choice
            save_extension = j2k_extension(opts);
            save_func      = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_j2k_image(img, os, filename, opts); };
        }
        break;

        case Format_WEBP:
        {
            auto opts = webp_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_webp_image(img, os, filename, opts); };
        }
        break;

        case Format_EXR:
        {
            // A rendition is a single color group, which the options list instead of the image's own groups. We pass
            // one of these in its place, since we build the rendition only after the user chooses the file.
            static const auto stand_in = [](int channels)
            {
                auto img = make_shared<Image>(int2{1, 1}, channels);
                img->finalize();
                return img;
            };
            static const ImagePtr rgb = stand_in(3), rgba = stand_in(4);
            auto                  opts = exr_parameters_gui(
                rendition ? (rendition_has_alpha(current_image(), reference_image()) ? rgba : rgb) : current_image(),
                ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_exr_image(img, os, filename, opts); };
        }
        break;

        case Format_PFM:
        {
            auto opts = pfm_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_pfm_image(img, os, filename, opts); };
        }
        break;

        case Format_PNG_LIBPNG:
        {
            auto opts = png_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_png_image(img, os, filename, opts); };
        }
        break;

        case Format_QOI:
        {
            auto opts = qoi_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_qoi_image(img, os, filename, opts); };
        }
        break;

        case Format_JPEG_STB:
        {
            auto opts = stb_parameters_gui(false, true, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_stb_jpg(img, os, filename, opts); };
        }
        break;

        case Format_BMP_STB:
        {
            auto opts = stb_parameters_gui(false, false, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_stb_bmp(img, os, filename, opts); };
        }
        break;

        case Format_HDR_STB:
        {
            auto opts = stb_parameters_gui(true, false, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_stb_hdr(img, os, filename, opts); };
        }
        break;

        case Format_PNG_STB:
        {
            auto opts = stb_parameters_gui(false, false, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_stb_png(img, os, filename, opts); };
        }
        break;

        case Format_TGA_STB:
        {
            auto opts = stb_parameters_gui(false, false, ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_stb_tga(img, os, filename, opts); };
        }
        break;

        case Format_TIFF:
        {
            auto opts = tiff_parameters_gui(ctx);
            save_func = [opts](const Image &img, std::ostream &os, const std::string_view filename, const Image *)
            { save_tiff_image(img, os, filename, opts); };
        }
        break;
        }

        // We write a rendition for a target display: SDR white when the format's encoding cannot exceed it
        // (ctx.hdr), else a chosen peak. The view's highlight mode uses that display's peak instead of this one's.
        // Where the format records primaries, we can also write the rendition in other primaries.
        float          target_ceiling = 0.f; // in stops above SDR white
        Chromaticities rendition_primaries;
        bool           use_rendition_primaries = false; // else the image's own
        if (rendition)
        {
            ImGui::Spacing();
            ImGui::PushFont(font("sans bold"), 0.f);
            ImGui::TextUnformatted("Rendition:");
            ImGui::PopFont();
            static int   target = 0;
            static float nits   = 1000.f;
            static int   gamut  = 0;
            if (begin_options_table(ctx))
            {
                // the display only for an encoding that can exceed SDR white
                if (ctx.hdr)
                {
                    ImGui::PE::Combo("Written for", &target,
                                     "1000 cd/m\xc2\xb2 display\0"
                                     "2000 cd/m\xc2\xb2 display\0"
                                     "4000 cd/m\xc2\xb2 display\0"
                                     "This display\0Custom\0",
                                     -1,
                                     "The display the rendition's highlights are fitted to. The peaks are in "
                                     "cd/m\xc2\xb2, with SDR white at the 203 cd/m\xc2\xb2 of BT.2408.");
                    if (target == 4)
                        ImGui::PE::Entry(
                            "Peak",
                            [&]
                            {
                                return ImGui::DragFloat("##Peak", &nits, 10.f, HDR_REFERENCE_WHITE_NITS, 10000.f,
                                                        "%.0f cd/m\xc2\xb2", ImGuiSliderFlags_AlwaysClamp);
                            },
                            "The custom display's peak.");
                    const float peak_nits = target == 0 ? 1000.f : target == 1 ? 2000.f : target == 2 ? 4000.f : nits;
                    target_ceiling = target == 3 ? m_rolloff.display_ceiling
                                                 : std::log2(std::max(1.f, peak_nits / HDR_REFERENCE_WHITE_NITS));
                }
                // the primaries only where the format can record them
                if (ctx.records_primaries)
                {
                    const auto  source  = current_image() && current_image()->chromaticities
                                              ? named_color_gamut(*current_image()->chromaticities)
                                              : ColorGamut_sRGB_BT709;
                    const auto  name    = fmt::format("Source ({})", color_gamut_name(source));
                    const char *items[] = {name.c_str(), color_gamut_name(ColorGamut_sRGB_BT709),
                                           color_gamut_name(ColorGamut_Display_P3_SMPTE432),
                                           color_gamut_name(ColorGamut_BT2020_2100)};
                    ImGui::PE::Entry(
                        "Primaries",
                        [&]
                        {
                            ImGui::SetNextItemWidth(-FLT_MIN);
                            return ImGui::Combo("##Primaries", &gamut, items, IM_ARRAYSIZE(items));
                        },
                        "The primaries the rendition is written in. Colors outside them clip, in a format that stores "
                        "no negative values.");
                }
                // the view's highlight mode at the target; a colormap has no highlights to process
                if (m_tonemap == Tonemap_Gamma)
                {
                    auto level = [](float stops)
                    {
                        return stops < 0.01f
                                   ? std::string("SDR white")
                                   : fmt::format("{:.0f} cd/m\xc2\xb2", HDR_REFERENCE_WHITE_NITS * std::exp2(stops));
                    };
                    const int   highlights = highlight_mode();
                    const float ceiling    = rolloff_for(target_ceiling).ceiling;
                    const auto outcome = highlights == 0
                                             ? std::string("Written unchanged; a display clips what it cannot show.")
                                         : highlights == 1 ? std::string("Values above SDR white clip.")
                                                           : fmt::format("Compressed to fit under {}.", level(ceiling));
                    ImGui::PE::Entry(
                        "Highlights",
                        [&]
                        {
                            ImGui::BeginDisabled();
                            ImGui::TextWrapped("%s: %s", highlight_mode_name(), outcome.c_str());
                            ImGui::EndDisabled();
                            return false;
                        },
                        "The view's highlight mode, applied for the display the rendition is written for.");
                }
                ImGui::PE::End();
            }
            constexpr ColorGamut_ k_gamuts[] = {ColorGamut_sRGB_BT709, ColorGamut_sRGB_BT709,
                                                ColorGamut_Display_P3_SMPTE432, ColorGamut_BT2020_2100};
            rendition_primaries              = gamut_chromaticities(k_gamuts[gamut]);
            use_rendition_primaries          = ctx.records_primaries && gamut != 0;
        }

        ImGui::EndChild();
        ImGui::EndGroup();

        ImGui::Spacing();

        // the scope of the save beside the buttons: the whole image or only the selection on the left, Cancel
        // and Save on the right
        static bool selection_only = false;
        ImGui::BeginDisabled(!m_roi.has_volume());
        ImGui::Checkbox("Selection only", &selection_only);
        ImGui::EndDisabled();
        ImGui::Tooltip("Save only the part of the image under the selection.");
        const bool cropping = selection_only && m_roi.has_volume();

        static string save_as_name;
        save_as_name          = fmt::format("Save as {}...", save_format_names[save_format]).c_str();
        const auto &style     = ImGui::GetStyle();
        // the Save button is as wide as its longest label over all formats, so neither it nor Cancel moves when
        // the format changes
        float save_w = 0.f;
        for (int i = 0; i <= Format_Last; ++i)
            if (offered(i))
                save_w =
                    std::max(save_w, ImGui::CalcTextSize(fmt::format("Save as {}...", save_format_names[i]).c_str()).x);
        save_w += 2 * style.FramePadding.x;
        const float buttons_w =
            ImGui::CalcTextSize("Cancel").x + 2 * style.FramePadding.x + style.ItemSpacing.x + save_w;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - buttons_w));

        if (ImGui::Button("Cancel") ||
            (!ImGui::GetIO().NavVisible &&
             (ImGui::Shortcut(ImGuiKey_Escape) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Period))))
            ImGui::CloseCurrentPopup();

        ImGui::SameLine();

        // the native file dialog is unavailable (see init_file_dialogs())
        bool no_dialog = !file_dialog_problem().empty();
#if defined(HDRVIEW_ENABLE_GUI_TEST_ENGINE)
        no_dialog = no_dialog && m_test_save_path.empty();
#endif
        string filename;
        ImGui::BeginDisabled(no_dialog);
        const bool save_clicked = ImGui::Button(save_as_name.c_str(), ImVec2{save_w, 0.f});
        ImGui::EndDisabled();
        if (no_dialog)
            ImGui::Tooltip(fmt::format("File dialogs are unavailable: {}.", file_dialog_problem()).c_str());
        if (save_clicked)
        {
            filename = current_image()->path.stem().u8string() + save_extension;
#if defined(HDRVIEW_ENABLE_GUI_TEST_ENGINE)
            if (!m_test_save_path.empty())
                filename = m_test_save_path;
            else
#endif
#if !defined(__EMSCRIPTEN__)
                filename = save_file_path(save_as_name.c_str(), filename,
                                          {{string(save_format_names[save_format]) + " images",
                                            save_extension.substr(save_extension.rfind('.') + 1)}},
                                          m_params.backendPointers.glfwWindow);
#endif
        }

        ImGui::SetItemDefaultFocus();

        if (!filename.empty())
        {
            ImGui::CloseCurrentPopup();
            try
            {
                ostringstream os;

                ConstImagePtr img = image_to_save(mode, cropping, target_ceiling,
                                                  use_rendition_primaries ? &rendition_primaries : nullptr);
                if (!img)
                    throw runtime_error("the selection does not cover any of the image");

                // the SDR rendition a gain map requires: the same view, rendered for SDR white
                ConstImagePtr sdr_base =
                    ctx.sdr_base
                        ? image_to_save(mode, cropping, 0.f, use_rendition_primaries ? &rendition_primaries : nullptr)
                        : nullptr;

                if (save_func)
                    save_func(*img, os, filename, sdr_base.get());
                else
                    throw runtime_error("No save function defined for this format.");

                string buffer = os.str();

#if !defined(__EMSCRIPTEN__)
                ofstream ofs{filename, ios_base::binary};
                ofs.write(buffer.data(), buffer.size());
#else
                emscripten_browser_file::download(
                    filename,                   // the default filename for the browser to save.
                    "application/octet-stream", // the MIME type of the data, treated as if it were a webserver
                                                // serving a file
                    string_view(buffer.data(), buffer.length()) // a buffer describing the data to download
                );
#endif

                // The file now matches the image, so its edits are saved. This does not apply to part of the image
                // or to a rendition, since reopening those would not restore the image.
                if (!rendition && !cropping)
                    current_image()->history.mark_saved();
            }
            catch (const exception &e)
            {
                spdlog::error("An error occurred while saving to '{}':\n\t{}.", filename, e.what());
            }
            catch (...)
            {
                spdlog::error("An unknown error occurred while saving to '{}'.", filename);
            }
        }

        ImGui::EndPopup();
    }
}

ConstImagePtr HDRViewApp::image_to_save(SaveMode mode, bool selection_only, float target_ceiling,
                                        const Chromaticities *primaries) const
{
    auto img = current_image();
    if (!img)
        return nullptr;
    const Box2i region = selection_only && m_roi.has_volume() ? m_roi : Box2i{};
    if (mode == SaveMode_Data)
        return region.has_volume() ? img->duplicate(region) : img;

    // A new image of the view, blended with the reference when there is one, over the image's data window or the
    // selected part of it, which keeps its position in the frame, as in duplicate().
    Box2i bounds = img->data_window;
    if (region.has_volume())
        bounds.intersect(region);
    if (!bounds.has_volume())
        return nullptr;
    const int num_channels = rendition_has_alpha(img, reference_image()) ? 4 : 3;
    auto      out          = make_shared<Image>(bounds.size(), num_channels);
    // pixel_value() is linear BT.709; we convert the result to the chosen primaries or else back to the current
    // image's, labeled with them, so a format that can record a wide gamut preserves it
    out->chromaticities = primaries ? *primaries : img->chromaticities.value_or(Chromaticities{});
    out->finalize();
    if (bounds != img->data_window)
        out->data_window = out->display_window = bounds;
    const float3x3 M_from_sRGB = inverse(out->M_to_sRGB);

    // mastered for the target display, with SDR white at 203 cd/m^2, which the savers record where a format can
    json &header = out->metadata["header"];
    add_mastering_display(header, *out->chromaticities, k_mastering_display_min_nits,
                          HDR_REFERENCE_WHITE_NITS * std::exp2(target_ceiling), "rendition's target display");
    add_white_luminance(header, HDR_REFERENCE_WHITE_NITS, "rendition's target display");

    // We process the highlights for the target display. Only Clip at SDR white clips, as on screen, bounding the
    // straight color so premultiplied values stay below alpha. Pass through writes the values unchanged, leaving
    // the bound to the file's encoding or the reader's display, and a rolloff ends at its own ceiling.
    const Rolloff rolloff = rolloff_for(target_ceiling);
    const int     width   = bounds.size().x;
    parallel_for(blocked_range<int>(0, bounds.size().y, std::max(1, 1024 * 1024 / width)),
                 [&](int begin_y, int end_y, int, int)
                 {
                     for (int y = begin_y; y < end_y; ++y)
                         for (int x = 0; x < width; ++x)
                         {
                             float4 v = tonemap_value(pixel_value(int2{x, y} + bounds.min, true, 2), rolloff);
                             if (m_clamp_to_LDR)
                             {
                                 const float a = v.w > k_small_alpha ? v.w : 1.f;
                                 for (int c = 0; c < 3; ++c) v[c] = std::min(v[c], a);
                             }
                             v.xyz() = mul(M_from_sRGB, v.xyz());
                             for (int c = 0; c < num_channels; ++c) out->channels[c](x, y) = v[c];
                         }
                 });
    return out;
}

void HDRViewApp::load_images(const vector<string> &filenames)
{
    ImageLoadOptions opts = load_image_options();
    for (size_t i = 0; i < filenames.size(); ++i)
    {
        if (filenames[i].empty())
            continue;

        if (filenames[i][0] == ':')
        {
            opts.channel_selector = filenames[i].substr(1);
            spdlog::debug("Channel selector set to: {}", opts.channel_selector);
            continue;
        }

        if (to_lower(fs::path(filenames[i]).extension().string()) == ".hsess")
        {
            // a session file arrives through the same paths as an image (drag-and-drop, CLI args, Finder
            // "Open With", the "Open image..." dialog), so we pass it to session loading
            load_session(filenames[i]);
            continue;
        }

        // a .zip might be a session bundle, which background_load() checks once it has the bytes
        load_image(filenames[i], std::nullopt, i == 0, opts);
    }
}

void HDRViewApp::open_image()
{
#if defined(__EMSCRIPTEN__)

    // due to this bug, we just allow all file types on safari:
    // https://stackoverflow.com/questions/72013027/safari-cannot-upload-file-w-unknown-mime-type-shows-tempimage,
    string extensions = host_is_safari() ? "*"
                                         : fmt::format(".{},.zip", fmt::join(Image::loadable_formats(), ",.")) +
                                               ",image/*" + ",application/zip";

    // open the browser's file selector, and pass the file to the upload handler
    spdlog::debug("Requesting file from user...");
    emscripten_browser_file::upload(
        extensions,
        [](const string &filename, const string &mime_type, string_view buffer, void *my_data = nullptr)
        {
            if (buffer.empty())
                spdlog::debug("User canceled upload.");
            else
            {
                spdlog::debug("User uploaded a {:.0h} file with filename '{}' of mime-type '{}'",
                              human_readible{buffer.size()}, filename, mime_type);

                // a zip might be a session bundle; background_load() checks
                hdrview()->load_image(filename, buffer, true, load_image_options());
            }
        });
#else
    // all formats in one filter first, then one at a time, since the Linux dialogs list each filter's extensions
    // in its name, which for all formats together is long
    vector<FileFilter> filters{{"All images", fmt::format("{},zip", fmt::join(Image::loadable_formats(), ","))}};
    for (const auto &[name, extensions] : Image::loadable_format_groups())
        filters.push_back({name, fmt::format("{}", fmt::join(extensions, ","))});
    filters.push_back({"Zip archives", "zip"});
    load_images(open_file_paths("Open image(s)", filters, true, m_params.backendPointers.glfwWindow));
#endif
}

void HDRViewApp::open_folder()
{
#if !defined(__EMSCRIPTEN__)
    if (const string folder = folder_path("Open images in folder", m_params.backendPointers.glfwWindow);
        !folder.empty())
        load_images({folder});
#endif
}

void HDRViewApp::open_session_bundle()
{
#if defined(__EMSCRIPTEN__)
    spdlog::debug("Requesting a session bundle from user...");
    emscripten_browser_file::upload(
        ".zip,application/zip",
        [](const string &filename, const string &mime_type, string_view buffer, void *my_data = nullptr)
        {
            if (buffer.empty())
            {
                spdlog::debug("User canceled upload.");
                return;
            }
            spdlog::debug("User uploaded a {:.0h} file with filename '{}' of mime-type '{}'",
                          human_readible{buffer.size()}, filename, mime_type);

            // the explicit "load a session" entry point reports an error, instead of loading plain images, if
            // the uploaded zip is not a session bundle
            if (!hdrview()->try_load_zip_as_session(buffer, filename))
                spdlog::error("'{}' does not contain a session manifest at its root.", filename);
        });
#endif
}

// Note: the filename is passed by value in case its an element of m_recent_files, which we modify
void HDRViewApp::load_image(const string filename, std::optional<string_view> buffer, bool should_select,
                            const ImageLoadOptions &opts, ImagePtr to_replace)
{
    m_image_loader.background_load(filename, buffer, should_select, to_replace, opts);
}

void HDRViewApp::load_url(string_view url, bool should_select, ImagePtr to_replace, const ImageLoadOptions &opts)
{
    if (url.empty())
        return;

#if !defined(__EMSCRIPTEN__)
    spdlog::error("load_url only supported via emscripten");
#else
    spdlog::info("Entered URL: {}", url);

    // we pass everything the callbacks need through the payload, since emscripten takes them as plain function
    // pointers, which cannot capture
    struct Payload
    {
        string           url;
        HDRViewApp      *hdrview;
        bool             should_select;
        ImagePtr         to_replace;
        ImageLoadOptions opts;
    };
    auto data = new Payload{string(url), this, should_select, to_replace, opts};

    m_remaining_download = 100;
    emscripten_async_wget2_data(
        data->url.c_str(), "GET", nullptr, data, true,
        (em_async_wget2_data_onload_func)[](unsigned, void *data, void *buffer, unsigned buffer_size) {
            auto payload = reinterpret_cast<Payload *>(data);
            // copy everything needed before the payload is freed
            string           url           = payload->url;
            bool             should_select = payload->should_select;
            ImagePtr         to_replace    = payload->to_replace;
            ImageLoadOptions opts          = payload->opts;
            delete payload;

            auto filename    = get_filename(url);
            auto char_buffer = reinterpret_cast<const char *>(buffer);
            spdlog::info("Downloaded file '{}' with size {} from url '{}'", filename, buffer_size, url);
            hdrview()->m_remaining_download = 0; // the last progress callback may not have reported it
            hdrview()->load_image(url, string_view{char_buffer, (size_t)buffer_size}, should_select, opts, to_replace);
        },
        (em_async_wget2_data_onerror_func)[](unsigned, void *data, int err, const char *desc) {
            auto   payload                         = reinterpret_cast<Payload *>(data);
            string url                             = payload->url; // copy the url
            payload->hdrview->m_remaining_download = 0;
            delete payload;

            spdlog::error("Downloading the file '{}' failed; {}: '{}'.", url, err, desc);
        },
        (em_async_wget2_data_onprogress_func)[](unsigned, void *data, int bytes_loaded, int total_bytes) {
            auto payload = reinterpret_cast<Payload *>(data);

            payload->hdrview->m_remaining_download = download_percent_remaining(bytes_loaded, total_bytes);
        });

    // emscripten_async_wget_data(
    //     data->url.c_str(), data,
    //     (em_async_wget_onload_func)[](void *data, void *buffer, int buffer_size) {
    //         auto   payload = reinterpret_cast<Payload *>(data);
    //         string url     = payload->url; // copy the url
    //         delete payload;

    //         auto filename    = get_filename(url);
    //         auto char_buffer = reinterpret_cast<const char *>(buffer);
    //         spdlog::info("Downloaded file '{}' with size {} from url '{}'", filename, buffer_size, url);
    //         hdrview()->load_image(url, {char_buffer, (size_t)buffer_size}, true);
    //     },
    //     (em_arg_callback_func)[](void *data) {
    //         auto   payload = reinterpret_cast<Payload *>(data);
    //         string url     = payload->url; // copy the url
    //         delete payload;

    //         spdlog::error("Downloading the file '{}' failed.", url);
    //     });
#endif
}

bool HDRViewApp::can_reload(const ConstImagePtr &image) const
{
    if (!image)
        return false;

    // another process sends a live image's pixels, so there is no file to read again
    if (image->is_live)
        return false;

#if defined(__EMSCRIPTEN__)
    // we can fetch a URL again; bytes the browser provided have only a display name
    return is_url(image->filename);
#else
    // Every source reads from disk, so there is always a file to read again. reload_image() handles a file that
    // no longer exists; this enables a shortcut, whose enabled() runs every frame for every image.
    return true;
#endif
}

void HDRViewApp::reload_image(ImagePtr image, bool should_select)
{
    if (!image)
    {
        spdlog::warn("Tried to reload a null image");
        return;
    }

    if (!can_reload(image))
    {
        spdlog::warn("Cannot reload '{}': it was loaded from data with no source to read again.", image->filename);
        return;
    }

    spdlog::info("Reloading file '{}' with channel selector '{}'...", image->filename, image->channel_selector);
    auto opts                  = load_image_options();
    opts.channel_selector      = image->channel_selector;
    opts.override_transparency = image->transparency_override.has_value();
    if (image->transparency_override)
        opts.transparency_override = *image->transparency_override;

#if defined(__EMSCRIPTEN__)
    // a URL has no file to read again, so we fetch it again
    if (is_url(image->filename))
    {
        load_url(image->filename, should_select, image, opts);
        return;
    }
#endif

    m_image_loader.background_load(image->filename, std::nullopt, should_select, image, opts);
}

void HDRViewApp::duplicate_image()
{
    auto img = current_image();
    if (!img)
        return;

    // with a selection, we duplicate the selection; the menu label states which
    auto copy = img->duplicate(m_roi);
    if (!copy)
        return;

    // a duplicate is not its source file; the part name distinguishes the two in the Images panel, while the
    // file name still identifies the source
    copy->partname = m_roi.has_volume() ? "selection" : "copy";

    // annotations are in image coordinates, so they are positioned correctly only on a copy of the whole image;
    // a duplicated selection is a different region and starts without annotations
    if (!m_roi.has_volume())
        copy->annotations = img->annotations;

    // no file stores this image, so it is unsaved from the start, and closing it prompts the user
    copy->history = CommandHistory{true};

    // not finalize(): duplicate() has already built the layers, and these samples come from an image that was
    // already finalized, so premultiplying again would darken the copy

    add_image_beside_current(copy, copy->partname);
}

void HDRViewApp::add_image_beside_current(ImagePtr img, const string &partname)
{
    if (!img)
        return;

    img->partname = partname;

    // no file stores this image, so it is unsaved from the start, and closing it prompts the user
    img->history = CommandHistory{true};

    const int index = current_image_index();
    if (is_valid(index))
        m_images.insert(m_images.begin() + index + 1, img);
    else
        m_images.push_back(img);

    set_current_image_index(is_valid(index) ? index + 1 : int(m_images.size()) - 1);

    update_visibility();
}

void HDRViewApp::close_image_immediately(int index)
{
    if (!is_valid(index))
        index = current_image_index();

    // If index is not valid, do nothing
    if (!is_valid(index) || m_images.empty())
        return;

    // Determine if the image being closed is current or reference
    bool closing_current   = (index == m_current);
    bool closing_reference = (index == m_reference);

    fs::path parent_path = fs::path(m_images[index]->filename).parent_path();
    auto     filename    = m_images[index]->filename;
    m_images.erase(m_images.begin() + index);

    try
    {
        parent_path = fs::weakly_canonical(parent_path);
    }
    catch (const std::exception &)
    {
        // path probably doesn't exist anymore
        parent_path = fs::path();
    }

    if (!parent_path.empty())
    {
#if !defined(__EMSCRIPTEN__)
        if (!m_active_directories.empty())
        {
            spdlog::debug("Active directories before closing image in '{}'.", parent_path.u8string());
            for (const auto &dir : m_active_directories) spdlog::debug("Active directory: {}", dir.u8string());
        }

        // Remove the parent directory from m_active_directories if no other images are from the same directory
        bool others_in_same_directory = false;
        for (const auto &img : m_images)
        {
            std::error_code ec;
            if (fs::equivalent(fs::path(img->filename).parent_path(), parent_path, ec))
            {
                others_in_same_directory = true;
                break;
            }
        }

        if (!others_in_same_directory)
            m_active_directories.erase(parent_path);

        if (!m_active_directories.empty())
        {
            spdlog::debug("Active directories after closing image in '{}'.", parent_path.u8string());
            for (const auto &dir : m_active_directories) spdlog::debug("Active directory: {}", dir.u8string());
        }

        spdlog::debug("Watched directories after closing image:");
        m_image_loader.remove_watched_directories(
            [this](const fs::path &path)
            {
                spdlog::debug("{} watched directory: {}",
                              m_active_directories.count(path) == 0 ? "Removing" : "Keeping", path.u8string());
                return m_active_directories.count(path) == 0;
            },
            /* keep_explicit */ true);
#endif
    }

    // Adjust indices after erasing the image
    if (closing_current)
    {
        // select the next image down the list
        int next = next_visible_image_index(index, Direction_Forward);
        if (next < index) // there is no visible image after this one, go to previous visible
            next = next_visible_image_index(index, Direction_Backward);
        set_current_image_index(next < index ? next : next - 1);
    }
    else if (m_current > index && m_current > 0)
    {
        // If current image index was after the erased image, decrement it
        set_current_image_index(m_current - 1);
    }
    // else: current image index remains unchanged

    if (closing_reference)
    {
        int next_ref = next_visible_image_index(index, Direction_Forward);
        if (next_ref < index)
            next_ref = next_visible_image_index(index, Direction_Backward);
        set_reference_image_index(next_ref < index ? next_ref : next_ref - 1);
    }
    else if (m_reference > index && m_reference > 0)
    {
        // If reference image index was after the erased image, decrement it
        set_reference_image_index(m_reference - 1);
    }
    // else: reference image index remains unchanged

    update_visibility(); // this also calls set_image_textures();
}

void HDRViewApp::close_all_images_immediately()
{
    // no image remains for a queued filter
    m_filter_queue.clear();

    m_images.clear();
    m_current   = -1;
    m_reference = -1;
    m_active_directories.clear();
    // only the folders opened with these images; a folder the user chose to watch stays watched, since it is
    // for files that do not exist yet
    m_image_loader.remove_watched_directories([](const fs::path &) { return true; }, /* keep_explicit */ true);
    update_visibility(); // this also calls set_image_textures();
}

json HDRViewApp::build_session_manifest(const std::function<string(ConstImagePtr)> &path_of) const
{
    json j;
    j["type"]    = "HDRView session";
    j["version"] = fmt::format("{}.{}.{}", version_major(), version_minor(), version_patch());

    // A live image's pixels come from a running process, so a session, which records where to find its images,
    // omits it. Omitting it renumbers the remaining entries, so we map image indices to manifest entries for the
    // current and reference indices below.
    json             images = json::array();
    std::vector<int> entry_of_image(m_images.size(), -1);
    for (size_t i = 0; i < m_images.size(); ++i)
    {
        const auto &img = m_images[i];
        if (img->is_live)
            continue;

        entry_of_image[i] = int(images.size());

        json entry;
        entry["path"]             = path_of(img);
        entry["channel_selector"] = img->channel_selector;
        if (img->transparency_override)
            entry["transparency_override"] = enum_to_id(*img->transparency_override, g_transparency_type_ids);
        entry["selected_group"]  = img->selected_group;
        entry["reference_group"] = img->reference_group;

        // the multi-selection, by channel name, since the rebuild after loading may renumber the groups, while
        // the grouping is derived from the names
        json selected_channels = json::array();
        for (const auto &c : img->channels)
            if (c.selected)
                selected_channels.push_back(c.name);
        entry["selected_channels"] = selected_channels;

        // the user's annotations, in draw order; omitted when empty
        if (!img->annotations.empty())
            entry["annotations"] = img->annotations;

        images.push_back(entry);
    }
    j["images"] = images;
    // Indices into "images", not paths, since the same file can be listed more than once, and a path alone
    // cannot identify the current or reference occurrence; -1 when there is no such image.
    auto entry_index = [&](int idx) { return idx >= 0 && idx < (int)entry_of_image.size() ? entry_of_image[idx] : -1; };
    j["current"]     = entry_index(image_index(current_image()));
    j["reference"]   = entry_index(image_index(reference_image()));

    j["blend_mode"] = enum_to_id(m_blend_mode, g_blend_mode_ids);

    json view;
    view["exposure"]           = m_exposure;
    view["gamma"]              = m_gamma;
    view["offset"]             = m_offset;
    view["tonemap"]            = enum_to_id(m_tonemap, g_tonemap_ids);
    view["channel"]            = enum_to_id(m_channel, g_channel_ids);
    view["colormap_index"]     = m_colormap_index;
    view["reverse_colormap"]   = m_reverse_colormap;
    view["clamp_to_LDR"]       = m_clamp_to_LDR;
    view["highlight_rolloff"]  = m_rolloff_settings.to_json();
    view["dither"]             = m_dither;
    view["bg_mode"]            = enum_to_id(m_bg_mode, g_bg_mode_ids);
    view["bg_color"]           = m_bg_color.xyz();
    view["zoom"]               = m_zoom;
    view["translate"]          = m_translate;
    view["flip"]               = m_flip;
    view["auto_fit_display"]   = m_auto_fit_display;
    view["auto_fit_data"]      = m_auto_fit_data;
    view["auto_fit_selection"] = m_auto_fit_selection;
    view["draw_grid"]          = m_draw_grid;
    view["draw_pixel_info"]    = m_draw_pixel_info;
    view["clip_warnings"]      = m_clip_warnings;
    view["clip_range"]         = m_clip_range;
    view["roi"]                = json::array();
    view["roi"].push_back(m_roi.min);
    view["roi"].push_back(m_roi.max);
    j["view"] = view;

    return j;
}

void HDRViewApp::save_session()
{
    if (m_images.empty())
        return;

#if !defined(__EMSCRIPTEN__)
    string filename = save_file_path("Save session", "session.hsess", {{"HDRView session", "hsess"}},
                                     m_params.backendPointers.glfwWindow);
    if (filename.empty())
        return;

    fs::path dir = fs::path(filename).parent_path();

    json j = build_session_manifest(
        [&dir](ConstImagePtr img) -> string
        {
            if (!img)
                return "";
            std::error_code ec;
            fs::path        rel = fs::relative(img->path, dir, ec);
            return (ec ? img->path : rel).generic_u8string();
        });

    try
    {
        ofstream ofs{filename};
        ofs << j.dump(4);
        spdlog::info("Saved session to '{}'.", filename);
    }
    catch (const exception &e)
    {
        spdlog::error("Failed to save session to '{}': {}.", filename, e.what());
    }
#endif
}

void HDRViewApp::export_session_bundle()
{
    if (m_images.empty())
        return;

#if !defined(__EMSCRIPTEN__)
    string filename = save_file_path("Export session bundle", "session.hsess.zip", {{"HDRView session bundle", "zip"}},
                                     m_params.backendPointers.glfwWindow);
    if (filename.empty())
        return;

    // we store every image as "images/<index>_<original filename>" inside the bundle; the index prefix prevents
    // collisions between source images that share a filename
    vector<string> archive_paths(m_images.size());
    for (size_t i = 0; i < m_images.size(); ++i)
        archive_paths[i] = fmt::format("images/{:03d}_{}", i, m_images[i]->path.filename().u8string());

    json j = build_session_manifest([&](ConstImagePtr img) -> string { return archive_paths[image_index(img)]; });

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_writer_init_file(&zip, filename.c_str(), 0))
    {
        spdlog::error("Failed to create '{}'.", filename);
        return;
    }

    string manifest_text = j.dump(4);
    bool   ok =
        mz_zip_writer_add_mem(&zip, "session.hsess", manifest_text.data(), manifest_text.size(), MZ_DEFAULT_LEVEL);
    for (size_t i = 0; ok && i < m_images.size(); ++i)
    {
        if (m_images[i]->is_live)
            continue; // it has no file, and build_session_manifest() also omits it

        string source = m_images[i]->path.u8string();
        string source_zip, entry_path;
        if (split_zip_entry(source, source_zip, entry_path) && !entry_path.empty())
        {
            // this image's source is an entry inside another zip, not a file on disk, so we extract its bytes
            // from that zip again and embed them
            ifstream ifs{fs::u8path(source_zip), std::ios::binary};
            string   zip_bytes{std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
            auto     bytes = ifs ? zip_extract_entry(zip_bytes, entry_path) : std::nullopt;
            if (!bytes)
            {
                spdlog::warn("Could not re-extract '{}' from '{}'; omitting it from the exported bundle.", entry_path,
                             source_zip);
                continue;
            }
            ok = mz_zip_writer_add_mem(&zip, archive_paths[i].c_str(), bytes->data(), bytes->size(), MZ_DEFAULT_LEVEL);
            continue;
        }

        if (!fs::exists(m_images[i]->path))
        {
            spdlog::warn("'{}' no longer exists; omitting it from the exported bundle.", source);
            continue;
        }
        ok = mz_zip_writer_add_file(&zip, archive_paths[i].c_str(), m_images[i]->path.string().c_str(), nullptr, 0,
                                    MZ_DEFAULT_LEVEL);
    }
    if (ok)
        ok = mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);

    if (ok)
        spdlog::info("Exported session bundle to '{}'.", filename);
    else
    {
        spdlog::error("Failed to write '{}'.", filename);
        std::error_code ec;
        fs::remove(filename, ec); // don't leave a corrupt/partial zip behind
    }
#endif
}

/// A parsed session file awaiting the user's confirmation to close the open images.
struct HDRViewApp::UnconfirmedSession
{
    json     j;
    fs::path dir;       ///< The directory a plain .hsess's entries are relative to
    string   zip_bytes; ///< Empty for a plain .hsess; begin_session_load() uses these after the confirmation
    string   zip_name;
};

/// A session whose images the loader is loading asynchronously.
struct HDRViewApp::LoadingSession
{
    struct Entry
    {
        fs::path                    path;
        string                      channel_selector;
        optional<TransparencyType>  transparency_override; ///< Empty when we used the file's own interpretation
        int                         selected_group = 0, reference_group = 0;
        vector<string>              selected_channels; ///< The multi-selection, by channel name; see Channel::selected
        vector<Annotation>          annotations;       ///< The user's annotations on this image, in draw order
        ImagePtr loaded; ///< Set once this entry's image arrives; still null => not yet arrived, or failed
    };
    vector<Entry> entries;                                  ///< One per saved "images" entry, in file order
    int           current_index = -1, reference_index = -1; ///< Index into entries, or -1 if unset
    BlendMode     blend_mode;
    json          view; ///< The session file's "view" sub-object, applied verbatim once loading completes

    // An arriving image fills the earliest entry with the same load options. Entries with the same key request
    // identical content, so any one-to-one assignment is correct in whatever order the loads finish.
    using Key =
        std::tuple<fs::path, string, optional<TransparencyType>>; ///< path, channel_selector, transparency_override
    map<Key, deque<int>> unresolved;
};

void HDRViewApp::load_session()
{
#if !defined(__EMSCRIPTEN__)
    const auto selected =
        open_file_paths("Load session", {{"HDRView session", "hsess,zip"}}, false, m_params.backendPointers.glfwWindow);
    if (!selected.empty())
        load_session(selected.front());
#endif
}

void HDRViewApp::load_session(const string &filename)
{
#if !defined(__EMSCRIPTEN__)
    if (to_lower(fs::path(filename).extension().string()) == ".zip")
    {
        // the explicit "load a session" action reports an error if the zip is not a bundle, unlike a zip opened
        // via drag-and-drop or "Open image...", which loads plain images instead
        ifstream ifs{filename, ios::binary};
        string   bytes;
        if (ifs)
            bytes.assign((istreambuf_iterator<char>(ifs)), istreambuf_iterator<char>());
        if (bytes.empty() || !try_load_zip_as_session(bytes, filename))
            spdlog::error("'{}' does not contain a session manifest at its root.", filename);
        return;
    }

    spdlog::info("Loading session from '{}'...", filename);

    json j;
    try
    {
        ifstream ifs{filename};
        if (!ifs)
            throw runtime_error("could not open file");
        ifs >> j;
    }
    catch (const exception &e)
    {
        spdlog::error("Failed to parse session file '{}': {}.", filename, e.what());
        return;
    }

    if (!validate_session_manifest(j, filename))
        return;

    m_image_loader.add_recent_file(filename);

    fs::path dir = fs::path(filename).parent_path();

    UnconfirmedSession load{j, dir, {}, {}};

    if (!m_images.empty())
    {
        m_unconfirmed_session           = std::make_shared<UnconfirmedSession>(std::move(load));
        dialog("Replace session?").open = true;
        return;
    }

    begin_session_load(load);
#endif
}

bool HDRViewApp::try_load_zip_as_session(string_view zip_bytes, const string &zip_name)
{
    auto candidates = zip_root_entries_with_suffix(zip_bytes, ".hsess");
    if (candidates.empty())
        return false;

    if (candidates.size() > 1)
    {
        string names;
        for (auto &c : candidates) names += (names.empty() ? "" : ", ") + c.first;
        spdlog::warn("'{}' contains multiple session manifests at its root ({}); using '{}'.", zip_name, names,
                     candidates.front().first);
    }

    json j;
    try
    {
        j = json::parse(candidates.front().second);
    }
    catch (const exception &e)
    {
        spdlog::error("Found '{}' at the root of '{}', but failed to parse it as a session: {}.",
                      candidates.front().first, zip_name, e.what());
        return false;
    }

    if (!validate_session_manifest(j, zip_name))
        return false;

    spdlog::info("'{}' is a session bundle (manifest '{}'); loading it as a session, not as a folder of images.",
                 zip_name, candidates.front().first);
    m_image_loader.add_recent_file(zip_name);

    UnconfirmedSession load{j, {}, string(zip_bytes), zip_name};

    if (!m_images.empty())
    {
        m_unconfirmed_session           = std::make_shared<UnconfirmedSession>(std::move(load));
        dialog("Replace session?").open = true;
        return true;
    }

    begin_session_load(load);
    return true;
}

void HDRViewApp::begin_session_load(const UnconfirmedSession &load)
{
    // the user already confirmed loading the session, in the prompt that warned it would replace the open
    // images; prompting again here would stall a load in progress
    close_all_images_immediately();

    const json &j        = load.j;
    const bool  from_zip = !load.zip_bytes.empty();

    auto resolve = [&load](const string &rel) -> fs::path
    {
        if (rel.empty())
            return {};
        std::error_code ec;
        fs::path        abs = fs::weakly_canonical(load.dir / fs::u8path(rel), ec);
        return ec ? (load.dir / fs::u8path(rel)) : abs;
    };

    LoadingSession pending;
    pending.blend_mode = id_to_enum(j, "blend_mode", g_blend_mode_ids, BlendMode_Normal);
    pending.view       = j.value("view", json::object());

    for (auto &entry : j.value("images", json::array()))
    {
        string rel = entry.value<string>("path", "");
        if (rel.empty())
            continue;

        // A bundled entry gets the same synthetic "zip_name/entry_path" identity as regular zip-loaded images
        // (see extract_and_schedule() in image_loader.cpp), so "reveal in file manager" and reload_image() need
        // no session-specific handling.
        LoadingSession::Entry e;
        e.path                  = from_zip ? fs::path(load.zip_name) / fs::u8path(rel) : resolve(rel);
        e.channel_selector      = entry.value<string>("channel_selector", "");
        e.transparency_override = transparency_override_from_id(entry);
        e.selected_group        = entry.value<int>("selected_group", 0);
        e.reference_group       = entry.value<int>("reference_group", 0);
        e.selected_channels     = entry.value<vector<string>>("selected_channels", {});
        e.annotations           = entry.value<vector<Annotation>>("annotations", {});

        int idx = (int)pending.entries.size();
        pending.entries.push_back(e);

        optional<string> bytes;
        if (from_zip)
        {
            bytes = zip_extract_entry(load.zip_bytes, rel);
            if (!bytes)
            {
                // we never pass it to the loader, so it stays unresolved and finish_loading_session() reports a
                // load failure, as for a missing file on disk
                spdlog::warn("Session bundle '{}' references '{}', but it isn't present in the zip.", load.zip_name,
                             rel);
                continue;
            }
        }

        pending.unresolved[{e.path, e.channel_selector, e.transparency_override}].push_back(idx);

        ImageLoadOptions opts;
        opts.channel_selector      = e.channel_selector;
        opts.override_transparency = e.transparency_override.has_value();
        if (e.transparency_override)
            opts.transparency_override = *e.transparency_override;
        if (from_zip)
            m_image_loader.background_load(e.path.string(), *bytes, false, nullptr, opts);
        else
            load_image(e.path.string(), {}, false, opts);
    }

    int n                   = (int)pending.entries.size();
    pending.current_index   = clamp(j.value<int>("current", -1), -1, n - 1);
    pending.reference_index = clamp(j.value<int>("reference", -1), -1, n - 1);

    m_loading_session                 = std::make_shared<LoadingSession>(std::move(pending));
    dialog("Loading session...").open = true;
}

void HDRViewApp::resolve_loading_session_image(const ImagePtr &new_image)
{
    if (!m_loading_session)
        return;

    // we assign this image to the earliest unfilled entry with the same load options; see LoadingSession for
    // why that key is correct
    auto key = LoadingSession::Key{new_image->path, new_image->channel_selector, new_image->transparency_override};
    auto it  = m_loading_session->unresolved.find(key);
    if (it == m_loading_session->unresolved.end())
        return;

    if (!it->second.empty())
    {
        int entry_idx = it->second.front();
        it->second.pop_front();
        m_loading_session->entries[entry_idx].loaded = new_image;
    }
    if (it->second.empty())
        m_loading_session->unresolved.erase(it);
}

void HDRViewApp::finish_loading_session()
{
    if (!m_loading_session)
        return;

    auto &entries = m_loading_session->entries;

    for (auto &e : entries)
        if (!e.loaded)
            spdlog::warn("Session referenced '{}', but it failed to load.", e.path.u8string());
        else
        {
            // The group indices come from the file, and we can check them only now that the image has loaded.
            // We leave reference_group unchecked, since every reader checks it with is_valid_group(), and -1 is
            // the "no reference group" state update_visibility() assigns.
            e.loaded->selected_group  = clamp(e.selected_group, 0, std::max(0, (int)e.loaded->groups.size() - 1));
            e.loaded->reference_group = e.reference_group;

            // A name the image no longer has selects nothing, and a session without "selected_channels" leaves
            // every channel unselected; update_visibility() below then reduces the selection to each image's
            // displayed group.
            for (auto &c : e.loaded->channels)
                c.selected = std::find(e.selected_channels.begin(), e.selected_channels.end(), c.name) !=
                             e.selected_channels.end();

            // in image coordinates, so they are positioned correctly without any information from the image
            e.loaded->annotations = e.annotations;
        }

    // We rebuild m_images in the saved order, since images arrive in the order their background loads finish,
    // and the same path can appear more than once; the mapping from entries to loaded images preserves order
    // and identity.
    m_images.clear();
    for (auto &e : entries)
        if (e.loaded)
            m_images.push_back(e.loaded);

    // current_index/reference_index index into `entries`, not m_images, so we check bounds against `entries`
    // instead of with is_valid()
    auto entry_loaded = [&entries](int idx) -> ImagePtr
    { return (idx >= 0 && idx < (int)entries.size()) ? entries[idx].loaded : nullptr; };

    m_current = m_reference = -1;
    if (auto img = entry_loaded(m_loading_session->current_index))
        m_current = image_index(img);
    if (auto img = entry_loaded(m_loading_session->reference_index))
        m_reference = image_index(img);

    m_blend_mode = m_loading_session->blend_mode;

    const json &view = m_loading_session->view;
    m_exposure_live = m_exposure = view.value<float>("exposure", m_exposure);
    // Only a lower bound; see MIN_GAMMA. Exposure and offset have no unsafe values, and a session must restore
    // any value that Ctrl+click entry and the keyboard shortcuts can set.
    m_gamma_live = m_gamma = std::max(MIN_GAMMA, view.value<float>("gamma", m_gamma));
    m_offset_live = m_offset = view.value<float>("offset", m_offset);
    m_tonemap                = id_to_enum(view, "tonemap", g_tonemap_ids, m_tonemap);
    m_channel                = id_to_enum(view, "channel", g_channel_ids, m_channel);
    m_colormap_index =
        clamp<int>(view.value<int>("colormap_index", m_colormap_index), 0, (int)std::size(m_colormaps) - 1);
    m_reverse_colormap = view.value<bool>("reverse_colormap", m_reverse_colormap);
    m_clamp_to_LDR     = view.value<bool>("clamp_to_LDR", m_clamp_to_LDR);
    if (view.contains("highlight_rolloff"))
        m_rolloff_settings.from_json(view["highlight_rolloff"]);
    m_dither           = view.value<bool>("dither", m_dither);
    m_bg_mode          = id_to_enum(view, "bg_mode", g_bg_mode_ids, m_bg_mode);
    m_bg_color.xyz()   = view.value<float3>("bg_color", m_bg_color.xyz());
    set_zoom(view.value<float>("zoom", m_zoom));
    m_translate          = view.value<float2>("translate", m_translate);
    m_flip               = view.value<bool2>("flip", m_flip);
    m_auto_fit_display   = view.value<bool>("auto_fit_display", m_auto_fit_display);
    m_auto_fit_data      = view.value<bool>("auto_fit_data", m_auto_fit_data);
    m_auto_fit_selection = view.value<bool>("auto_fit_selection", m_auto_fit_selection);
    m_draw_grid          = view.value<bool>("draw_grid", m_draw_grid);
    m_draw_pixel_info    = view.value<bool>("draw_pixel_info", m_draw_pixel_info);
    // "draw_clip_warnings" is the older key, a single toggle for both ends; we read it as a fallback so that
    // sessions from an earlier version still restore their clip warnings
    bool both       = view.value<bool>("draw_clip_warnings", false);
    m_clip_warnings = view.value<bool2>("clip_warnings", bool2{both, both});
    m_clip_range    = view.value<float2>("clip_range", m_clip_range);
    if (view.contains("roi") && view["roi"].is_array() && view["roi"].size() == 2)
    {
        view["roi"][0].get_to(m_roi.min);
        view["roi"][1].get_to(m_roi.max);
        // Deselect leaves the inverted box, which make_valid() would turn into one covering everything, so corners
        // in the wrong order mean no selection
        if (m_roi.is_empty())
            m_roi = Box2i{int2{0}};
    }
    m_roi_live = m_roi;

    m_request_sort = true;
    m_loading_session.reset();

    // we rebuilt m_images above, and m_visible_images indexes into it, so the old indices could exceed the new
    // vector's bounds
    update_visibility();
}

void HDRViewApp::draw_confirm_load_session_dialog(bool &open)
{
    auto result = ImGui::ConfirmDialog("Replace session?", open,
                                       "Loading this session will close all currently open images.", "Replace");
    if (result == ImGui::DialogResult::Cancel)
        m_unconfirmed_session.reset();
    else if (result == ImGui::DialogResult::Confirm)
    {
        if (m_unconfirmed_session)
            begin_session_load(*m_unconfirmed_session);
        m_unconfirmed_session.reset();
    }
}

void HDRViewApp::draw_loading_session_dialog(bool &open)
{
    if (ImGui::BeginModalDialog("Loading session...", open, ImGui::DialogPosition::Center,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar))
    {
        if (m_loading_session)
        {
            int total = (int)m_loading_session->entries.size();
            int done  = 0;
            for (auto &e : m_loading_session->entries)
                if (e.loaded)
                    ++done;
            ImGui::Text("Loading session... (%d/%d)", done, total);
        }
        else
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }
}
