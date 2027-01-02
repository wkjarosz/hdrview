#include "app.h"

#include <algorithm>

#include "colormap.h"
#include "fonts.h"
#include "image.h"
#include "imageio/icc.h"
#include "imcmd_command_palette.h"
#include "imgui.h"
#include "imgui_ext.h"
#include "imgui_internal.h"
#include "texture.h"
#include "version.h"
#include <hello_imgui/dpi_aware.h>
#include <hello_imgui/hello_imgui.h>
#include <imgui_touch/imgui_touch.h>

#include <OpenEXRConfig.h>

#include "imageio/heif.h"
#include "imageio/j2k.h"
#include "imageio/jpg.h"
#include "imageio/jxl.h"
#include "imageio/png.h"
#include "imageio/raw.h"
#include "imageio/tiff.h"
#include "imageio/uhdr.h"
#include "imageio/webp.h"

#include "platform_utils.h"

// Macro to convert a boolean to a "yes" or "no" string
#define YESNO(x) ((x) ? "ON" : "OFF")

// Macro to format a feature flag with its name and value
// Usage: info += PRINT_FEATURE("{:32s} : {}", HDRVIEW_ENABLE_LIBJPEG);
// Output: "HDRVIEW_ENABLE_LIBJPEG        : ON"
#define PRINT_FEATURE(format_str, feature) fmt::format(format_str, #feature, YESNO(feature))

using namespace std;
using namespace HelloImGui;

void HDRViewApp::pixel_color_widget(const int2 &pixel, int &color_mode, int which_image, bool allow_copy, float width,
                                    const string &trailing_label, const std::function<void()> &extra_popup_items) const
{
    // Shares ImGui::ChannelValuesRow with Image::draw_channel_stats(). Pixel rows offer every mode, since a
    // "displayed color" is well defined for any channel selection here: rgba_pixel() reconstructs each group
    // before tonemapping.
    float4 raw           = pixel_value(pixel, true, which_image);
    float4 displayed     = linear_to_sRGB(pixel_value(pixel, false, which_image));
    float  exposure_gain = powf(2.f, m_exposure_live);

    int  components  = 4;
    bool show_swatch = true;
    bool inside      = false;
    if (which_image == 0)
    {
        if (!current_image())
            return;
        auto &group = current_image()->groups[current_image()->selected_group];
        components  = group.num_channels;
        show_swatch = group_is_rgb(group.type);
        inside      = current_image()->contains(pixel);
    }
    else if (which_image == 1)
    {
        // Unlike Current, this does not return early when absent; the row stays visible but disabled, since a
        // null reference_image() makes `inside` false below, as an out-of-bounds pixel does.
        if (reference_image())
        {
            auto &group = reference_image()->groups[reference_image()->active_group_index(Target_Secondary)];
            components  = group.num_channels;
            show_swatch = group_is_rgb(group.type);
            inside      = reference_image()->contains(pixel);
        }
        else
            show_swatch = false;
    }
    else
        // Composite is always the 4-channel blended buffer, for any channel groups of the current image.
        inside = (current_image() && current_image()->contains(pixel)) ||
                 (reference_image() && reference_image()->contains(pixel));

    // content_disabled, not an outer BeginDisabled, so the row's popup (mode switching, copy) stays clickable
    // when the sample itself is meaningless, and only the displayed values are grayed out.
    ImGui::ChannelValuesRow(fmt::format("##pixel_color_{}", which_image).c_str(), &raw.x, &displayed.x, components,
                            ImGuiDataType_Float, "%g", exposure_gain, &color_mode, ImGui::ChannelDisplayMode_AllMask,
                            allow_copy, show_swatch, ImVec4{displayed.x, displayed.y, displayed.z, displayed.w},
                            trailing_label, width, /*content_disabled=*/!inside, /*show_color_markers=*/false,
                            extra_popup_items);
}

void HDRViewApp::draw_status_bar()
{
    // HelloImGui applies the theme's default WindowPadding.y (8px, see theme.cpp) to this window before this
    // callback runs, so we set the starting cursor position from our own top margin.
    const float top_margin = HelloImGui::EmSize(0.25f);

    const float item_spacing = ImGui::GetStyle().ItemSpacing.x;
    float       badge_x, reserved_w; // set inside the badge block below, used by the zones that follow it

    auto fpy = ImGui::GetStyle().FramePadding.y;
    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 1.f);
    ImGui::SetCursorPosY(top_margin + fpy);
    {
        // drawn first so it has a fixed position at the far left, regardless of the content that follows
        auto badge      = ImGui::GlobalSpdLogWindow().badge_state();
        bool has_unseen = badge.count > 0;
        // the bar shows only warnings and above; lower levels still count toward the tooltip and the click's
        // scroll target
        bool show_badge  = has_unseen && badge.level >= spdlog::level::warn;
        bool log_visible = m_log_window && m_log_window->isVisible;

        const float inner_spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float max_msg_w     = EmSize(15.f);

        string message;
        ImU32  msg_color = 0;
        if (show_badge)
        {
            msg_color = ImGui::GlobalSpdLogWindow().get_level_color(badge.level, ImGuiCol_WindowBg);

            // truncated to a fixed width, not to the space remaining on the line, so the message's width depends
            // only on the badge's state
            string shown = badge.message;
            string ellipsis;
            while (!shown.empty() && ImGui::CalcTextSize((shown + ellipsis).c_str()).x > max_msg_w)
            {
                shown.pop_back();
                ellipsis = "...";
            }
            message = fmt::format("{} {}{}", ImGui::LogLevelIcon(badge.level), badge.count,
                                  shown.empty() ? "" : (" " + shown + ellipsis));
        }

        // The status bar is shorter than a frame, and so is the toggle. The message after it is a second button.
        const float  pad = 2.f * ImGui::GetStyle().FramePadding.x;
        const ImVec2 toggle_size(ImGui::CalcTextSize(ICON_MY_LOG_WINDOW).x + pad, ImGui::GetFrameHeight());

        // reserve room for the widest case (an icon-prefixed count plus a full-width message), so the content
        // after it stays at the same x as the badge's state changes
        badge_x    = ImGui::GetCursorPosX();
        reserved_w =
            toggle_size.x + inner_spacing + ImGui::CalcTextSize(ICON_MY_LOG_LEVEL_ERROR " 999").x + max_msg_w + pad;

        const string unseen = fmt::format("{} unseen log message{}.", badge.count, badge.count > 1 ? "s" : "");
        bool         show   = log_visible;
        bool         open   = ImGui::IconButton(ICON_MY_LOG_WINDOW "##log_badge", &show, toggle_size) && show;
        ImGui::Tooltip(fmt::format("{} Click to {} the Log window.", has_unseen ? unseen : "No new log messages.",
                                   log_visible ? "hide" : "show")
                           .c_str());
        if (show_badge)
        {
            ImGui::SameLine(0.f, inner_spacing);
            ImGui::PushStyleColor(ImGuiCol_Text, msg_color);
            open |= ImGui::FlatButton((message + "###log_message").c_str(), false, ImVec2(0.f, toggle_size.y));
            ImGui::PopStyleColor();
            ImGui::Tooltip((unseen + " Click to view in the Log window.").c_str());
        }

        if (open && m_log_window)
        {
            m_log_window->isVisible              = true;
            m_log_window->focusWindowAtNextFrame = true;
            if (has_unseen)
                ImGui::GlobalSpdLogWindow().scroll_to(badge.seq);
        }
        else if (!show && m_log_window)
            m_log_window->isVisible = false;

        ImGui::SameLine(badge_x + reserved_w);
    }

    // fixed zone right after the badge, reserved whether or not a progress bar is active
    const float progress_w = EmSize(15.f);
    const float progress_x = badge_x + reserved_w + item_spacing;

    if (auto num = m_image_loader.num_pending_images())
    {
        ImGui::SetCursorPosX(progress_x);
        ImGui::ProgressBar(-1.0f * (float)ImGui::GetTime(), ImVec2(progress_w, 0.f),
                           fmt::format("Loading {} image{}", num, num > 1 ? "s" : "").c_str());
    }
    else if (m_remaining_download > 0)
    {
        ImGui::SetCursorPosX(progress_x);
        ImGui::ScopedFont f{nullptr, 4.0f};
        ImGui::ProgressBar((100 - m_remaining_download) / 100.f, ImVec2(progress_w, 0.f), "Downloading image");
    }

    // fixed zone right after the progress bar; drawn only if it fits before the right-aligned zone below,
    // which it would otherwise overlap in a narrow window
    const float hover_x = progress_x + progress_w + item_spacing;

    // right-aligned zone: zoom info, plus (if shown) the idling checkbox and FPS counter
    const float right_zone_x = ImGui::GetIO().DisplaySize.x - EmSize(11.f) - (m_show_FPS ? EmSize(14.f) : EmSize(0.f));

    auto sized_text = [&](float &x, float em_size, const string &text, float align = 1.f)
    {
        float item_width = EmSize(em_size);
        float text_width = ImGui::CalcTextSize(text.c_str()).x;
        float spacing    = ImGui::GetStyle().ItemInnerSpacing.x;

        ImGui::SameLine(x + align * (item_width - text_width));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        x += item_width + spacing;
    };

    if (current_image())
    {
        // sized_text() right-aligns the zoom text within its EmSize(10.f) column, so the hover info must end
        // before the text's visual start, not the column's (right_zone_x)
        float  real_zoom     = m_zoom * pixel_ratio();
        int    numer         = (real_zoom < 1.0f) ? 1 : (int)round(real_zoom);
        int    denom         = (real_zoom < 1.0f) ? (int)round(1.0f / real_zoom) : 1;
        string zoom_str      = fmt::format("{:7.2f}% ({:d}:{:d})", real_zoom * 100, numer, denom);
        float  zoom_visual_x = right_zone_x + EmSize(10.f) - ImGui::CalcTextSize(zoom_str.c_str()).x;

        // Left of the zoom, we show a button for each axis the view mirrors, so a mirrored view is not mistaken for
        // flipped pixels; clicking one stops mirroring that axis.
        struct Mirror
        {
            bool       &on;
            const char *icon, *tooltip;
        };
        const Mirror mirrors[] = {
            {m_flip.x, ICON_MY_MIRROR_VIEW_HORIZ,
             "The view is mirrored horizontally; the image itself is not. Click to stop mirroring."},
            {m_flip.y, ICON_MY_MIRROR_VIEW_VERT,
             "The view is mirrored vertically; the image itself is not. Click to stop mirroring."}};
        for (int i = 1; i >= 0; --i)
            if (mirrors[i].on)
            {
                const float2 size =
                    float2{ImGui::CalcTextSize(mirrors[i].icon)} + 2.f * float2{ImGui::GetStyle().FramePadding};
                zoom_visual_x -= size.x + item_spacing;
                ImGui::SameLine(zoom_visual_x);
                ImGui::PushID(i);
                if (ImGui::FlatButton(mirrors[i].icon, true, size))
                    mirrors[i].on = false;
                ImGui::PopID();
                ImGui::Tooltip(mirrors[i].tooltip);
            }

        const float drag_size = EmSize(5.f);
        const float inner_sp  = ImGui::GetStyle().ItemInnerSpacing.x;
        // the color row's width below; the fit test also uses it, so we draw the zone only when the
        // coordinates, "=" and color row together fit before the right-aligned zoom text
        const float color_w = EmSize(18.f);
        const float hover_w = 2.f * drag_size + 2.f * inner_sp + EmSize(0.5f) + inner_sp + color_w;

        // last_hovered_pixel() keeps the last hovered pixel, so the color widget below stays usable while the
        // cursor moves to it
        if (hover_x + hover_w + item_spacing <= zoom_visual_x)
        {
            if (auto hp = last_hovered_pixel())
            {
                auto hovered_pixel = *hp;

                ImGui::SameLine(hover_x);
                // ReadOnly blocks only keyboard entry, not DragInt's drag gesture, and these coordinates
                // follow the hover position.
                ImGui::BeginDisabled();
                ImGui::SetNextItemWidth(drag_size);
                ImGui::DragInt("##pixel x coordinates", &hovered_pixel.x, 1.f, 0, 0, "X: %d",
                               ImGuiInputTextFlags_ReadOnly);
                ImGui::SameLine(0.f, inner_sp);
                ImGui::SetNextItemWidth(drag_size);
                ImGui::DragInt("##pixel y coordinates", &hovered_pixel.y, 1.f, 0, 0, "Y: %d",
                               ImGuiInputTextFlags_ReadOnly);
                ImGui::EndDisabled();

                float x = hover_x + 2.f * drag_size + 2.f * inner_sp;
                sized_text(x, 0.5f, "=", 0.5f);

                // the choice of reported pixel is in the popup the numbers open for their format; see
                // m_status_pixel_target
                static const char *target_names[] = {"Current", "Reference", "Composite"};
                auto               choose_target  = [this]
                {
                    ImGui::SeparatorText("Show:");
                    for (int t = 0; t < IM_ARRAYSIZE(target_names); ++t)
                    {
                        ImGui::BeginDisabled(t == 1 && !reference_image());
                        if (ImGui::Selectable(target_names[t], m_status_pixel_target == t))
                            m_status_pixel_target = t;
                        ImGui::EndDisabled();
                    }
                };

                ImGui::PushID("status pixel");
                ImGui::SameLine(x);
                pixel_color_widget(hovered_pixel, m_status_color_mode, m_status_pixel_target, false, color_w, {},
                                   choose_target);

                ImGui::PopID();
            }
        }

        float zoom_x = right_zone_x;
        sized_text(zoom_x, 10.f, zoom_str);
    }

    if (m_show_FPS)
    {
        ImGui::SameLine(ImGui::GetIO().DisplaySize.x - 14.f * ImGui::GetFontSize());
        ImGui::CompactCheckbox("Enable idling", &m_params.fpsIdling.enableIdling);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("FPS: %.1f%s", FrameRate(), m_params.fpsIdling.isIdling ? " (Idling)" : "");
    }
    ImGui::PopStyleVar();
}

void HDRViewApp::draw_menus()
{
    if (ImGui::BeginMenu("File"))
    {
        MenuItem(action("New image..."));
        MenuItem(action("Open image..."));
        MenuItem(action("From clipboard"));
        MenuItem(action("Image loading options..."));
#if defined(__EMSCRIPTEN__)
        MenuItem(action("Open URL..."));
        MenuItem(action("Load session bundle..."));
#else

        // // ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 0));
        // ImGui::SetNextItemAllowOverlap();
        // ImGui::Selectable(ICON_MY_OPEN_IMAGE "##Open image selectable", false);
        // // ImGui::TextUnformatted(ICON_MY_OPEN_IMAGE);
        // ImGui::SameLine();
        // ImGui::TextUnformatted("Open image...");
        // ImGui::SameLine(ImGui::GetContentRegionAvail().x - 2.f * ImGui::GetTextLineHeight());
        // // ImGui::TextUnformatted("Clip warnings");
        // // ImGui::SameLine();
        // ImGui::SmallButton(ICON_MY_ZEBRA_STRIPES "##Open options");
        // // ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
        // // ImGui::BeginDisabled(!m_draw_clip_warnings);
        // // ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemInnerSpacing.x);
        // // ImGui::DragFloatRange2("##Clip warnings", &m_clip_range.x, &m_clip_range.y, 0.01f, 0.f, 0.f, "min: %.01f",
        // //    "max: %.01f");
        // // ImGui::EndDisabled();
        // // ImGui::PopStyleVar();

        MenuItem(action("Open folder..."));

        ImGui::BeginDisabled(m_image_loader.recent_files().empty());
        if (ImGui::BeginMenuEx("Open recent", ICON_MY_OPEN_IMAGE))
        {
            auto recents = m_image_loader.recent_files_short(47, 50);
            int  i       = 0;
            for (auto f = recents.begin(); f != recents.end(); ++f, ++i)
            {
                if (ImGui::MenuItem(fmt::format("{}##File{}", *f, i).c_str()))
                {
                    load_images({m_image_loader.recent_file(i)});
                    break;
                }
            }

            ImGui::Separator();

            if (ImGui::MenuItem("Clear recently opened"))
                m_image_loader.clear_recent_files();
            ImGui::EndMenu();
        }
        ImGui::EndDisabled();

        MenuItem(action("Add watched folder..."));
#endif

        ImGui::Separator();

        // We also offer reloading on the web, where it downloads a URL-loaded image again; the actions are
        // disabled for images the browser provided as bytes.
        MenuItem(action("Reload image"));
        MenuItem(action("Reload all images"));

        ImGui::Separator();

        // The label names the effect, since with a selection it copies only the selection. The "###" fixes the
        // item's id, as for Undo below, so the label can change without changing the id.
        MenuItem(action("Duplicate image"), m_roi.has_volume() ? string{"Duplicate selection###Duplicate image"}
                                                               : string{"Duplicate image###Duplicate image"});

#if !defined(__EMSCRIPTEN__)
        MenuItem(action("Watch for changes"));

        ImGui::Separator();
        MenuItem(action(reveal_in_file_manager_text()));
#endif

        ImGui::Separator();

        MenuItem(action("Save as..."));
        MenuItem(action("Export rendition..."));

#if !defined(__EMSCRIPTEN__)
        ImGui::Separator();

        MenuItem(action("Save session..."));
        MenuItem(action("Load session..."));
        MenuItem(action("Export session bundle..."));
#endif

        ImGui::Separator();

        MenuItem(action("Close"));
        MenuItem(action("Close all"));

        ImGui::Separator();

        MenuItem(action("Quit"));

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edit"))
    {
        // Undo/Redo name the edit they would reverse or reapply; the Action keeps its own name, which the
        // registry and the command palette use as the key.
        auto img = current_image();

        // "###Undo" fixes the item's ImGui id to the part after it, so the visible part can name the edit without
        // changing the id and losing the item's hover and keyboard-navigation state.
        MenuItem(action("Undo"), action("Undo").enabled()
                                     ? fmt::format("Undo {}###Undo", img->history.undo_name())
                                     : string{"Undo###Undo"});
        MenuItem(action("Redo"), action("Redo").enabled()
                                     ? fmt::format("Redo {}###Redo", img->history.redo_name())
                                     : string{"Redo###Redo"});

        ImGui::SeparatorText("Clipboard");

        MenuItem(action("Cut"));
        MenuItem(action("Copy"));
        MenuItem(action("Copy as SDR"));
        MenuItem(action("Paste"));
        MenuItem(action("Seamless paste..."));

        ImGui::SeparatorText("Selection");

        MenuItem(action("Select all"));
        MenuItem(action("Deselect"));

        // the rest in submenus, which keep the menu short
        ImGui::SeparatorText("Filters");

        for (const auto &submenu : edit_submenus())
            if (ImGui::BeginMenu(submenu.title))
            {
                for (const char *name : submenu.commands)
                    if (std::string_view{name} == "Delete channel group")
                        MenuItem(action(name), delete_channels_label(img, target_groups(img)));
                    else
                        MenuItem(action(name));
                ImGui::EndMenu();
            }

        ImGui::Separator();

        if (ImGui::BeginMenu("Apply to"))
        {
            const bool matters = can_edit(img) && scope_matters(img);

            for (int i = 0; i < EditSubject::Scope_COUNT; ++i)
                if (ImGui::MenuItem(edit_scope_name(i), nullptr, m_edit_subject.scope == i))
                    m_edit_subject.scope = EditSubject::Scope(i);

            if (!matters && img)
                ImGui::Tooltip("This image has a single channel group, so all three choices cover the same "
                               "channels.");

            ImGui::Separator();

            ImGui::MenuItem("Selection only", nullptr, &m_edit_subject.selection_only);
            if (!m_roi.has_volume())
                ImGui::Tooltip("There is no selection, so edits cover the whole image.");

            ImGui::EndMenu();
        }

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View"))
    {
        MenuItem(action("Zoom in"));
        MenuItem(action("Zoom out"));
        MenuItem(action("Center"));
        MenuItem(action("100%"));
        for (bool fill : {false, true})
            if (ImGui::BeginMenu(fill ? "Fill" : "Fit"))
            {
                for (ViewWindow w = 0; w < ViewWindow_COUNT; ++w)
                {
                    MenuItem(action(ViewFit::action_name(false, fill, w)));
                    MenuItem(action(ViewFit::action_name(true, fill, w)));
                }
                ImGui::EndMenu();
            }
        MenuItem(action("Mirror view horizontally"));
        MenuItem(action("Mirror view vertically"));

        ImGui::Separator();

        MenuItem(action("Draw pixel grid"));
        MenuItem(action("Draw pixel values"));
        MenuItem(action("Draw data window"));
        MenuItem(action("Draw display window"));

        ImGui::Separator();

        MenuItem(action("Increase exposure"));
        MenuItem(action("Decrease exposure"));
        MenuItem(action("Normalize exposure"));

        ImGui::Separator();

        MenuItem(action("Increase gamma/Next colormap"));
        MenuItem(action("Decrease gamma/Previous colormap"));

        ImGui::Separator();

        MenuItem(action("Reset tonemapping"));
        if (supports_hdr())
            MenuItem(action("Clamp to LDR"));
        if (m_tonemap == Tonemap_Gamma && ImGui::BeginMenu("Highlights"))
        {
            draw_highlight_settings();
            ImGui::EndMenu();
        }
        MenuItem(action("Dither"));

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 0));
        ImGui::TextUnformatted(ICON_MY_ZEBRA_STRIPES);
        ImGui::SameLine();
        ImGui::TextUnformatted("Clip warnings");
        ImGui::SameLine();
        // Each end's checkbox is followed by its own bound, so enabling one end shows only that end's drag
        // control. The two bounds still cannot cross.
        const float inner_sp = ImGui::GetStyle().ItemInnerSpacing.x;
        const float drag_w   = ImMax(
            0.5f * (ImGui::GetContentRegionAvail().x - 2.f * ImGui::GetFrameHeight() - 4.f * inner_sp), EmSize(4.f));

        ImGui::CompactCheckbox("##Shadow clipping", &m_clip_warnings.x);
        ImGui::SetItemTooltip("Zebra-stripe values below the low clip bound.");
        ImGui::SameLine(0.f, inner_sp);
        ImGui::BeginDisabled(!m_clip_warnings.x);
        ImGui::SetNextItemWidth(drag_w);
        if (ImGui::DragFloat("##Low clip bound", &m_clip_range.x, 0.01f, 0.f, 0.f, "min: %.3f"))
            m_clip_range.x = std::min(m_clip_range.x, m_clip_range.y);
        ImGui::EndDisabled();

        ImGui::SameLine(0.f, inner_sp);
        ImGui::CompactCheckbox("##Highlight clipping", &m_clip_warnings.y);
        ImGui::SetItemTooltip("Zebra-stripe values above the high clip bound.");
        ImGui::SameLine(0.f, inner_sp);
        ImGui::BeginDisabled(!m_clip_warnings.y);
        ImGui::SetNextItemWidth(drag_w);
        if (ImGui::DragFloat("##High clip bound", &m_clip_range.y, 0.01f, 0.f, 0.f, "max: %.3f"))
            m_clip_range.y = std::max(m_clip_range.y, m_clip_range.x);
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Tools"))
    {
        for (int i = 0; i < MouseMode_COUNT; ++i) MenuItem(action(mouse_mode_action_name(i)));

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Windows"))
    {
        MenuItem(action("Command palette..."));

        ImGui::Separator();

        MenuItem(action("Restore default layout"));

        if (!m_params.alternativeDockingLayouts.empty() && ImGui::BeginMenuEx("Layout", ICON_MY_SHOW_ALL_WINDOWS))
        {
            auto current = HelloImGui::CurrentLayoutName();
            if (ImGui::MenuItem(m_params.dockingParams.layoutName.c_str(), nullptr,
                                current == m_params.dockingParams.layoutName))
                HelloImGui::SwitchLayout(m_params.dockingParams.layoutName);
            for (auto &layout : m_params.alternativeDockingLayouts)
                if (ImGui::MenuItem(layout.layoutName.c_str(), nullptr, current == layout.layoutName))
                    HelloImGui::SwitchLayout(layout.layoutName);
            ImGui::EndMenu();
        }

        ImGui::Separator();

        MenuItem(action("Show entire GUI"));
        MenuItem(action("Hide entire GUI"));

        MenuItem(action("Show all windows"));
        MenuItem(action("Hide all windows"));

        ImGui::Separator();

        for (auto &dockableWindow : m_params.dockingParams.dockableWindows)
        {
            if (!dockableWindow.includeInViewMenu)
                continue;

            MenuItem(action(fmt::format("Show {} window", dockableWindow.label)));
        }

        ImGui::Separator();

        MenuItem(action("Show top toolbar"));
        MenuItem(action("Show tool palette"));
        MenuItem(action("Show status bar"));
        MenuItem(action("Show FPS in status bar"));

        if (ImGui::BeginMenuEx("Theme", ICON_MY_THEME))
        {
            if (ImGui::MenuItemEx("Theme tweak window", ICON_MY_TWEAK_THEME, nullptr, m_show_tweak_window))
                m_show_tweak_window = !m_show_tweak_window;

            ImGui::Separator();

            int start = m_theme == Theme::CUSTOM_THEME ? Theme::CUSTOM_THEME : Theme::LIGHT_THEME;
            for (int t = start; t < ImGuiTheme::ImGuiTheme_Count; ++t)
                if (ImGui::MenuItem(Theme::name(t), nullptr, t == m_theme))
                    m_theme.set(t);

            ImGui::EndMenu();
        }

        ImGui::Separator();

        MenuItem(action("Reset settings..."));

        ImGui::EndMenu();
    }

    if (m_show_developer_menu && ImGui::BeginMenu("Developer"))
    {
        ImGui::MenuItem(action("Show Dear ImGui demo window"));
        ImGui::MenuItem(action("Show debug window"));
        ImGui::MenuItem(action("Show developer menu"));
        ImGui::MenuItem(action("Locate settings file"));

        ImGui::EndMenu();
    }

    auto  a      = action("Show help");
    float text_w = ImGui::CalcTextSize(a.icon.c_str()).x;

    auto pos_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 1.f * text_w -
                 2.0f * ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().WindowPadding.x - 2.f;
    if (pos_x > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(pos_x);

    ImGui::MenuItem(a, false);
}

void HDRViewApp::draw_top_toolbar()
{
    static constexpr float2 EXPOSURE_RANGE{-9.f, 9.f}, OFFSET_RANGE{-1.f, 1.f}, GAMMA_RANGE{0.02f, 9.f};

    auto img = current_image();

    // the selected tool's settings, if it has any, replace the view's controls
    if (ToolContext ctx = tool_context(); m_toolbox.current().draw_options(ctx))
        return;

    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(ICON_MY_EXPOSURE);
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(EmSize(8));
    ImGui::SliderFloat("##ExposureSlider", &m_exposure_live, EXPOSURE_RANGE[0], EXPOSURE_RANGE[1], "Exposure: %+5.2f");
    if (ImGui::IsItemDeactivatedAfterEdit())
        m_exposure = m_exposure_live;
    ImGui::EndGroup();
    ImGui::Tooltip("Increasing (Shift+E) or decreasing (e) the exposure. The displayed brightness of "
                   "the image is multiplied by 2^exposure.");

    ImGui::SameLine();

    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(ICON_MY_OFFSET);
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(EmSize(6));
    ImGui::SliderFloat("##OffsetSlider", &m_offset_live, OFFSET_RANGE[0], OFFSET_RANGE[1], "Offset: %+1.2f");
    if (ImGui::IsItemDeactivatedAfterEdit())
        m_offset = m_offset_live;
    ImGui::EndGroup();
    ImGui::Tooltip("Increase/decrease the blackpoint offset. The offset is added to the pixel value after "
                   "exposure is applied.");

    ImGui::SameLine();

    IconButton(action("Normalize exposure"));

    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);

    IconButton(action("Reset tonemapping"));

    ImGui::SameLine();

    ImGui::SetNextItemWidth(EmSize(4));
    static const char *items[] = {ICON_MY_TONEMAPPING ": γ", ICON_MY_TONEMAPPING ": +", ICON_MY_TONEMAPPING ": ±"};
    if (ImGui::BeginCombo("##Tonemapping", items[m_tonemap]))
    {
        static const char *items2[] = {"Gamma", "Colormap [0,1]", "Colormap [-1,1]"};
        for (int n = 0; n < IM_ARRAYSIZE(items2); n++)
        {
            const bool is_selected = (m_tonemap == n);
            if (ImGui::Selectable(items2[n], is_selected))
                m_tonemap = (Tonemap_)n;

            // Set the initial focus when opening the combo (scrolling + keyboard navigation focus)
            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::OptionsTooltip(
        "How we display the pixel values, after applying the exposure and the offset.",
        {{"Gamma", "raise the values to the power 1/gamma, with the gamma at right"},
         {"Colormap [0,1]", "show values from 0 to 1 in false color"},
         {"Colormap [-1,1]", "show values from -1 to 1 in false color (a diverging colormap, such as IceFire, "
                             "distinguishes negative from positive values)"}});

    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);

    const auto tonemap_width = EmSize(7);
    switch (m_tonemap)
    {
    default: [[fallthrough]];
    case Tonemap_Gamma:
    {
        ImGui::SetNextItemWidth(tonemap_width);
        ImGui::SliderFloat("##GammaSlider", &m_gamma_live, GAMMA_RANGE[0], GAMMA_RANGE[1], "Gamma: %5.3f");
        if (ImGui::IsItemDeactivatedAfterEdit())
            m_gamma = m_gamma_live;
        ImGui::SetItemTooltip("Set the exponent for gamma correction.");

        // The handling of values above SDR white, behind one button whose icon shows only whether the output
        // exceeds SDR white. The colormaps never do, so only the gamma tonemap has the button.
        ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
        const bool sdr = m_clamp_to_LDR || (m_rolloff_settings.enabled && m_rolloff.ceiling < 0.05f);
        // While the Highlights panel is open, the button brings it to the front; otherwise it is a combo, which
        // opens, highlights and closes like the log panel's verbosity button.
        const char *icon = sdr ? ICON_MY_HDR_OFF : ICON_MY_HDR_ON;
        if (m_highlights_window && m_highlights_window->isVisible)
        {
            if (ImGui::IconButton(fmt::format("{}##Highlights", icon).c_str()))
                m_highlights_window->focusWindowAtNextFrame = true;
            ImGui::Tooltip(fmt::format("Highlights: {}. Click to show the Highlights panel.", highlight_mode_name())
                               .c_str());
        }
        else if (ImGui::BeginComboButton("##Highlights", icon))
        {
            draw_highlight_settings();
            ImGui::EndCombo();
        }
        else
            ImGui::Tooltip(fmt::format("Highlights: {}", highlight_mode_name()).c_str());
    }
    break;
    case Tonemap_FalseColor: [[fallthrough]];
    case Tonemap_PositiveNegative:
    {
        // as wide as the gamma slider, so the buttons after it stay in place across the modes
        ImGui::SetNextItemWidth(tonemap_width);
        ImGuiComboFlags combo_flags = ImGuiComboFlags_HeightLargest | ImGuiComboFlags_NoArrowButton;

        auto colormap = m_colormaps[m_colormap_index];
        auto ret      = ImGui::BeginCombo("##Colormap", "", combo_flags);
        ImGui::SetItemTooltip("Click to choose a colormap.");
        if (ret)
        {
            for (int n = 0; n < (int)std::size(m_colormaps); n++)
            {
                const bool  is_selected = (m_colormap_index == n);
                const float width       = ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable((string("##") + Colormap::name(m_colormaps[n])).c_str(), is_selected, 0,
                                      ImVec2(0, ImGui::GetFrameHeight())))
                    m_colormap_index = n;
                ImGui::SameLine(0.f, 0.f);

                ImPlot::ColormapButton(Colormap::name(m_colormaps[n]), ImVec2(width, ImGui::GetFrameHeight()),
                                       m_colormaps[n]);

                // Set the initial focus when opening the combo (scrolling + keyboard navigation focus)
                if (is_selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        const auto bb_min = float2{ImGui::GetItemRectMin()} + ImGui::GetStyle().FrameRounding;
        const auto bb_max = float2{ImGui::GetItemRectMax()} - float2(combo_flags & ImGuiComboFlags_NoArrowButton
                                                                         ? ImGui::GetStyle().FrameRounding
                                                                         : ImGui::GetFrameHeight(),
                                                                     ImGui::GetStyle().FrameRounding);
        const float cmap_size = (float)Colormap::values(colormap).size();
        ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)Colormap::texture(colormap)->texture_handle(),
                                             bb_min, bb_max, ImVec2(0.5f / cmap_size, 0.5f),
                                             ImVec2((cmap_size - 0.5f) / cmap_size, 0.5f));

        const auto text_c = contrasting_color(Colormap::sample(colormap, 0.5f));
        ImGui::AddTextAligned(ImGui::GetWindowDrawList(), (bb_min + bb_max) / 2.f, ImColor(text_c),
                              Colormap::name(m_colormaps[m_colormap_index]), ImVec2{0.5f, 0.5f});

        ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);

        IconButton(action("Reverse colormap"));
    }
    break;
    }

    ImGui::SameLine();

    IconButton(action("Draw pixel grid"));
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);

    IconButton(action("Draw pixel values"));
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
}

void HDRViewApp::draw_command_palette(bool &open)
{
    if (open)
        ImGui::OpenPopup("Command palette...");

    static int  last_used   = 0;
    static bool can_go_back = false; // as of the previous frame, since the help row comes before the palette

    auto viewport = ImGui::GetMainViewport();

    ImGui::SetNextDialogPos("Command palette...", ImGui::DialogPosition::TopCenter);
    // narrower in a window that is too small for it, such as on a phone held upright
    ImGui::SetNextWindowSize(ImVec2{min(EmSize(30), viewport->Size.x - EmSize(1)), 0}, ImGuiCond_Always);

    // We limit the height so that the palette ends above the bottom of the viewport and a phone's on-screen keyboard.
    // If SetNextDialogPos() sets a position in this frame, we measure from that, and otherwise from the current one.
    const auto        &next   = ImGui::GetCurrentContext()->NextWindowData;
    const ImGuiWindow *window = ImGui::FindWindowByName("Command palette...");
    const bool         moved  = (next.HasFlags & ImGuiNextWindowDataFlags_HasPos) && next.PosCond == ImGuiCond_Always;
    const bool         positioned = moved || !window || !window->WasActive || window->Hidden;
    const float        top        = positioned ? next.PosVal.y : window->Pos.y;
    const float        bottom     = viewport->Pos.y + viewport->Size.y -
                                    max(EmSize(6.5f), ImGuiTouch::GetKeyboardInsets().Bottom + 0.5f * EmSize());
    ImGui::SetNextWindowSizeConstraints(ImVec2{0, 0}, ImVec2{FLT_MAX, max(EmSize(10), bottom - top)});

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    // half the usual padding, since the list of commands has its own
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, 0.5f * float2{ImGui::GetStyle().WindowPadding});
    const bool visible = ImGui::BeginPopupModal("Command palette...", nullptr,
                                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar |
                                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (visible)
    {
        ImGui::DrawWindowShadow();
        if (ImGui::IsWindowAppearing())
        {
            spdlog::trace("Creating ImCmd context");
            if (ImCmd::GetCurrentContext())
            {
                ImCmd::RemoveAllCaches();
                ImCmd::DestroyContext();
            }
            ImCmd::CreateContext();
            can_go_back = false;
            ImCmd::SetStyleFont(ImCmdTextType_Regular, m_sans_regular);
            ImCmd::SetStyleFont(ImCmdTextType_Highlight, m_sans_bold);
            ImCmd::SetStyleFlag(ImCmdTextType_Highlight, ImCmdTextFlag_Underline, true);
            ImCmd::SetStyleColor(ImCmdTextType_Highlight, ImGui::GetColorU32(ImGuiCol_Text));

            for (auto &a : m_actions)
            {
                if (a.second.enabled())
                    ImCmd::AddCommand({
                        a.second.names,
                        a.second.p_selected ? [&a](){
                            *a.second.p_selected = !*a.second.p_selected;
                            a.second.callback();
                        } : a.second.callback,
                        nullptr,
                        nullptr,
                        nullptr,
                        [&a](){ a.second.last_used = ++last_used; },
                        a.second.icon,
                        ImGui::GetKeyChordNameTranslated(a.second.chord),
                        a.second.p_selected,
                        a.second.last_used
                    });
            }

#if !defined(__EMSCRIPTEN__)
            // add a two-step command to list and open recent files
            if (!m_image_loader.recent_files().empty())
            {
                static int open_recent_last_used = 0;
                ImCmd::AddCommand({{"Open recent"},
                                   [this]()
                                   {
                                       ImCmd::Prompt(m_image_loader.recent_files_short());
                                       ImCmd::SetNextCommandPaletteSearchBoxFocused();
                                   },
                                   [this](int selected_option)
                                   { load_images({m_image_loader.recent_file(selected_option)}); },
                                   nullptr,
                                   nullptr,
                                   []() { open_recent_last_used = ++last_used; },
                                   ICON_MY_OPEN_IMAGE,
                                   "",
                                   nullptr,
                                   open_recent_last_used});
            }

#endif
            // set logging verbosity. This is a two-step command
            static int set_logging_last_used = 0;
            ImCmd::AddCommand({{"Set logging verbosity"},
                               []()
                               {
                                   ImCmd::Prompt(vector<string>{"0: trace", "1: debug", "2: info", "3: warn", "4: err",
                                                                "5: critical", "6: off"});
                                   ImCmd::SetNextCommandPaletteSearchBoxFocused();
                               },
                               [](int selected_option)
                               {
                                   ImGui::SetLogVerbosity(spdlog::level::level_enum(selected_option));
                                   spdlog::info("Setting verbosity threshold to level {:d}.", selected_option);
                               },
                               nullptr,
                               nullptr,
                               []() { set_logging_last_used = ++last_used; },
                               ICON_MY_LOG_LEVEL,
                               "",
                               nullptr,
                               set_logging_last_used});

            // set background color. This is a two-step command, or three-step if custom color is chosen
            static int  set_background_last_used = 0;
            static bool first_frame_bg           = true;
            // the picker edits a copy, so leaving the step without applying it changes nothing
            static float4 picked_bg_color;
            ImCmd::AddCommand(
                {{"Set background color", "background", "bg color", "change background"},
                 []()
                 {
                     vector<string> options;
                     for (const auto &name : background_mode_names())
                         options.push_back(fmt::format("{}: {}", options.size(), name));
                     ImCmd::Prompt(options);
                     ImCmd::SetNextCommandPaletteSearchBoxFocused();
                 },
                 [this](int selected_option)
                 {
                     if (selected_option == BackgroundMode_Custom_Color)
                     {
                         // Custom color - show color picker widget
                         first_frame_bg  = true;
                         picked_bg_color = m_bg_color;

                         ImCmd::PromptWidget(
                             [this]() -> bool
                             {
                                 ImGui::Text("Select a custom background color:");
                                 ImGui::Spacing();

                                 // ColorPicker4 with HDR support - allows keyboard entry
                                 // Focus the Red input field on first frame (need to call SetKeyboardFocusHere before
                                 // the picker)
                                 if (first_frame_bg)
                                 {
                                     // The picker has: SV square, Hue bar, then R,G,B inputs
                                     // Skip to the R input (typically offset 0 or 2 depending on whether square/hue are
                                     // focusable)
                                     ImGui::SetKeyboardFocusHere(2);
                                     first_frame_bg = false;
                                 }

                                 // Calculate width to make the picker fill available space
                                 // ColorPicker4 renders: sv_picker + spacing + hue_bar + spacing +
                                 // side_preview(square_sz*3) The internal calculation is: sv_picker = width - (hue_bar
                                 // + spacing) Total width = width + spacing + (square_sz * 3) So to fill
                                 // available_width: width = available_width - spacing - (square_sz * 3)
                                 float available    = ImGui::GetContentRegionAvail().x;
                                 float square_sz    = ImGui::GetFrameHeight();
                                 float spacing      = ImGui::GetStyle().ItemInnerSpacing.x;
                                 float picker_width = available - spacing - (square_sz * 3);

                                 ImGui::SetNextItemWidth(picker_width);
                                 ImGui::ColorPicker4("##Custom background color", (float *)&picked_bg_color,
                                                     ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float |
                                                         ImGuiColorEditFlags_NoAlpha,
                                                     (float *)&m_bg_color);

                                 return ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsItemActive();
                             },
                             "Use the color picker or type RGB values. Press Enter to apply or Escape to cancel.");
                     }
                     else
                     {
                         // Set predefined background mode
                         m_bg_mode = clamp(selected_option, 0, BackgroundMode_COUNT - 1);
                     }
                 },
                 nullptr,
                 [this]()
                 {
                     // Only called when custom color is accepted
                     m_bg_mode  = BackgroundMode_Custom_Color;
                     m_bg_color = picked_bg_color;
                     spdlog::info("Background color set to: ({:.3f}, {:.3f}, {:.3f})", m_bg_color.x, m_bg_color.y,
                                  m_bg_color.z);
                 },
                 []() { set_background_last_used = ++last_used; },
                 ICON_MY_BLANK,
                 "",
                 nullptr,
                 set_background_last_used});

#if HDRVIEW_ENABLE_IPC
            // A two-step command for the port the image-update listener binds. PromptInt's buffer starts
            // empty and cannot be initialized, so the user would have to retype the port; a widget can show the
            // current value.
            static int  set_ipc_port_last_used = 0;
            static bool first_frame_port       = true;
            ImCmd::AddCommand({{"Set image update port", "Set IPC port", "Set listening port"},
                               []()
                               {
                                   first_frame_port = true;
                                   // captures nothing, since the widget outlives this callback and a
                                   // reference would dangle
                                   ImCmd::PromptWidget(
                                       []() -> bool
                                       {
                                           static int port = 0;
                                           if (first_frame_port)
                                           {
                                               port = int(hdrview()->ipc_port());
                                               ImGui::SetKeyboardFocusHere();
                                               first_frame_port = false;
                                           }

                                           ImGui::SetNextItemWidth(HelloImGui::EmSize(8.f));
                                           const bool entered = ImGui::InputInt(
                                               "Port", &port, 0, 0,
                                               ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);

                                           if (!entered)
                                               return false;

                                           hdrview()->set_ipc_port(uint16_t(std::clamp(port, 1, 65535)));
                                           return true;
                                       },
                                       "Enter the port to listen on. 14158 is the one renderers connect to by "
                                       "default. Press Enter to apply or Escape to cancel.");
                               },
                               nullptr,
                               nullptr,
                               nullptr,
                               []() { set_ipc_port_last_used = ++last_used; },
                               ICON_MY_WATCH_CHANGES,
                               "",
                               nullptr,
                               set_ipc_port_last_used});
#endif

            // add two-step theme selection command
            static int set_theme_last_used = 0;
            ImCmd::AddCommand({{"Set theme", "Set style", "Set appearance", "Change colors"},
                               []()
                               {
                                   vector<string> theme_names;
                                   for (int t = Theme::LIGHT_THEME; t < ImGuiTheme::ImGuiTheme_Count; ++t)
                                       theme_names.push_back(Theme::name(t));

                                   ImCmd::Prompt(theme_names);
                                   ImCmd::SetNextCommandPaletteSearchBoxFocused();
                               },
                               [this](int selected_option) { m_theme.set(Theme::LIGHT_THEME + selected_option); },
                               nullptr,
                               nullptr,
                               []() { set_theme_last_used = ++last_used; },
                               ICON_MY_THEME,
                               "",
                               nullptr,
                               set_theme_last_used});

            // // Example: Free-form text input
            // static int text_input_last_used = 0;
            // ImCmd::AddCommand({"Enter custom text",
            //                    []()
            //                    {
            //                        ImCmd::PromptText(
            //                            "Type some text...",
            //                            [](const char *input) -> std::string
            //                            {
            //                                if (strlen(input) == 0)
            //                                    return "Enter any text you'd like";
            //                                return fmt::format("You typed: '{}'", input);
            //                            },
            //                            ImCmd::ValidateNotEmpty());
            //                    },
            //                    nullptr, [](const std::string &text) { spdlog::info("User entered text: '{}'", text);
            //                    }, nullptr, []() { text_input_last_used = ++last_used; }, ICON_MY_TEXT_WRAP_ON, "",
            //                    nullptr, text_input_last_used});

            // // Example: Integer input with range validation
            // static int int_input_last_used = 0;
            // ImCmd::AddCommand(
            //     {"Set image quality (1-100)",
            //      []()
            //      {
            //          ImCmd::PromptInt(
            //              "Enter quality (1-100)...",
            //              [](const char *input) -> std::string
            //              {
            //                  if (strlen(input) == 0)
            //                      return "Enter a quality value between 1 and 100";
            //                  return fmt::format("Quality will be set to: {}", input);
            //              },
            //              ImCmd::ValidateIntRange(1, 100));
            //      },
            //      nullptr, [](const std::string &text) { spdlog::info("Quality set to: {}", std::stoi(text)); },
            //      nullptr,
            //      []() { int_input_last_used = ++last_used; }, ICON_MY_SETTINGS_WINDOW, "", nullptr,
            //      int_input_last_used});

            // // Example: Float input with range validation
            // static int float_input_last_used = 0;
            // ImCmd::AddCommand({"Set custom exposure",
            //                    []()
            //                    {
            //                        ImCmd::PromptFloat(
            //                            "Enter exposure value...",
            //                            [](const char *input) -> std::string
            //                            {
            //                                if (strlen(input) == 0)
            //                                    return "Enter an exposure value between -9.0 and 9.0";
            //                                return fmt::format("Exposure will be set to: {}", input);
            //                            },
            //                            ImCmd::ValidateFloatRange(-9.0f, 9.0f));
            //                    },
            //                    nullptr,
            //                    [](const std::string &text)
            //                    {
            //                        float val = std::stof(text);
            //                        spdlog::info("Would set exposure to: {}", val);
            //                    },
            //                    nullptr, []() { float_input_last_used = ++last_used; }, ICON_MY_EXPOSURE, "", nullptr,
            //                    float_input_last_used});

            // // Example: Complex validation with combined validators
            // static int filename_input_last_used = 0;
            // ImCmd::AddCommand(
            //     {"Save with custom filename",
            //      []()
            //      {
            //          auto validate =
            //              ImCmd::CombineValidators({ImCmd::ValidateNotEmpty(), [](const char *input) -> std::string
            //                                        {
            //                                            std::string s(input);
            //                                            // Check for invalid filename characters
            //                                            if (s.find_first_of("/\\:*?\"<>|") != std::string::npos)
            //                                                return "Filename contains invalid characters";
            //                                            return "";
            //                                        }});

            //          ImCmd::PromptText(
            //              "Enter filename...",
            //              [](const char *input) -> std::string
            //              {
            //                  if (strlen(input) == 0)
            //                      return "Enter a filename without extension";
            //                  return fmt::format("Will save as: {}.png", input);
            //              },
            //              validate);
            //      },
            //      nullptr, [](const std::string &text) { spdlog::info("Would save as: {}.png", text); }, nullptr,
            //      []() { filename_input_last_used = ++last_used; }, ICON_MY_SAVE_AS, "", nullptr,
            //      filename_input_last_used});

            ImCmd::SetNextCommandPaletteSearchBoxFocused();
            ImCmd::SetNextCommandPaletteSearch(m_palette_command.c_str());
        }

        bool prev_clicked = false, next_clicked = false, use_clicked = false, esc_clicked = false;

        // Backspace goes back unless there is text for it to delete. We check this before the palette's text field
        // processes the key, and ignore key repeats, so holding the key to clear a field does not go back.
        const auto *text_field = ImGui::GetInputTextState(ImGui::GetActiveID());
        bool back_clicked      = ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && !(text_field && text_field->TextLen);

        if (ImGui::BeginTable("PaletteHelp", can_go_back ? 4 : 3,
                              ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_ContextMenuInBody))
        {
            if (can_go_back)
                ImGui::TableSetupColumn("navigate", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableNextColumn();
            prev_clicked = ImGui::Button(ICON_MY_ARROW_UP);
            ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
            next_clicked = ImGui::Button(ICON_MY_ARROW_DOWN);
            // the button that goes back takes this label's space
            if (!can_go_back)
            {
                ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::Text("to navigate");
            }

            ImGui::TableNextColumn();
            ImGui::AlignCursor(HelloImGui::EmSize(5.f), 0.5f);
            use_clicked = ImGui::Button(ICON_MY_KEY_RETURN " to use", HelloImGui::EmToVec2(5.f, 0.f));

            if (can_go_back)
            {
                ImGui::TableNextColumn();
                ImGui::AlignCursor(HelloImGui::EmSize(7.f), 0.5f);
                back_clicked |= ImGui::Button(ICON_MY_KEY_BACKSPACE " to go back", HelloImGui::EmToVec2(7.f, 0.f));
            }

            ImGui::TableNextColumn();
            ImGui::AlignCursor(HelloImGui::EmSize(7.f), 1.f);
            esc_clicked = ImGui::Button(ICON_MY_KEY_ESC " to dismiss ", HelloImGui::EmToVec2(7.f, 0.f));

            ImGui::EndTable();
        }

        // we style the list like a menu's popup window
        const ImGuiStyle &style = ImGui::GetStyle();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, style.Colors[ImGuiCol_PopupBg]);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.PopupRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, style.PopupBorderSize);
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableRounding, style.MenuItemRounding);
        ImCmd::CommandPalette("Command palette", "Filter commands...");
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();

        if (!m_palette_command.empty())
        {
            ImCmd::Submit(); // runs the first match, which is the command whose full name we searched for
            m_palette_command.clear();
        }
        else if (!ImCmd::IsAnyItemSelected())
        {
            if (ImGui::Shortcut(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat) || prev_clicked)
                ImCmd::FocusPreviousItem();
            else if (ImGui::Shortcut(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat) || next_clicked)
                ImCmd::FocusNextItem();
            else if (ImGui::IsKeyPressed(ImGuiKey_Enter) || use_clicked)
                ImCmd::Submit();
            else if (back_clicked)
                ImCmd::GoBack();
        }
        can_go_back = ImCmd::CanGoBack();

        ImCmd::EndCommandPalette();

        // Close window when we select an item, hit escape
        if (ImCmd::IsAnyItemSelected() || esc_clicked ||
            ImGui::GlobalShortcut(ImGuiKey_Escape, ImGuiInputFlags_RouteOverActive) ||
            ImGui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Period, ImGuiInputFlags_RouteOverActive))
        {
            ImGui::CloseCurrentPopup();
            open = false;
        }

        ImGui::EndPopup();
    }
}

void HDRViewApp::draw_about_dialog(bool &open)
{
    // work around HelloImGui rendering a couple frames to figure out sizes
    if (open && ImGui::GetFrameCount() > 2)
        ImGui::OpenPopup("About");

    auto &io = ImGui::GetIO();

    // Center window horizontally, align near top vertically
    auto pos = ImVec2(io.DisplaySize.x / 2, min(5.f * EmSize(), 0.1f * io.DisplaySize.y));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, ImVec2(0.5f, 0.0f));

    ImGui::SetNextWindowFocus();
    constexpr float icon_size            = 128.f;
    float           icon_col_width       = icon_size + EmSize();
    constexpr float min_window_width     = 2.f * icon_size;
    const float     desired_window_width = icon_size + 33 * EmSize();

    // Choose a width for the About popup: prefer desired, but clamp to the
    // application's display width (down to min_window_width). Also set
    // window size constraints so ImGui lays out text properly and wrapping
    // will occur at the window content width.
    {
        ImGuiStyle &style             = ImGui::GetStyle();
        float       padding           = style.WindowPadding.x;
        float       max_window_width  = io.DisplaySize.x - 2.f * padding;
        float       max_window_height = io.DisplaySize.y - 2.f * padding - pos.y;
        float       target_width      = clamp(desired_window_width, min_window_width, max_window_width);

        ImGui::SetNextWindowSizeConstraints(ImVec2(min_window_width, 0.f), ImVec2(max_window_width, max_window_height));
        ImGui::SetNextWindowSize(ImVec2(target_width, 0.f), ImGuiCond_Always);
    }

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    const bool visible = ImGui::BeginPopup("About", ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleColor();
    if (visible)
    {
        ImGui::DrawWindowShadow();
        open = false;
        ImGui::Spacing();

        auto platform_backend = [](PlatformBackendType type)
        {
            using T = PlatformBackendType;
            switch (type)
            {
            case T::FirstAvailable: return "FirstAvailable";
            case T::Glfw: return "GLFW 3";
            case T::Sdl: return "SDL 2";
            case T::Null: return "Null";
            default: return "Unknown";
            }
        }(m_params.platformBackendType);

        auto renderer_backend = [](RendererBackendType type)
        {
            using T = RendererBackendType;
            switch (type)
            {
            case T::FirstAvailable: return "FirstAvailable";
            case T::OpenGL3: return "OpenGL3";
            case T::Metal: return "Metal";
            case T::Vulkan: return "Vulkan";
            case T::DirectX11: return "DirectX11";
            case T::DirectX12: return "DirectX12";
            case T::Null: return "Null";
            default: return "Unknown";
            }
        }(m_params.rendererBackendType);

        if (ImGui::BeginTable("about_table1", 2))
        {
            ImGui::TableSetupColumn("icon", ImGuiTableColumnFlags_WidthFixed, icon_col_width);
            ImGui::TableSetupColumn("description", ImGuiTableColumnFlags_WidthStretch, 1.f);

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            // right align the image
            ImGui::AlignCursor(icon_size + 0.5f * EmSize(), 1.f);
            ImageFromAsset("app_settings/icon-256.png", {icon_size, icon_size}); // show the app icon

            ImGui::TableNextColumn();

            ImGui::PushTextWrapPos(0.f);
            {
                ImGui::ScopedFont sf{m_sans_bold, 30};
                ImGui::HyperlinkText("HDRView", "https://github.com/wkjarosz/hdrview");
            }

            ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
            ImGui::TextUnformatted(version());
            ImGui::PopFont();
            ImGui::PushFont(m_sans_regular, ImGui::GetStyle().FontSizeBase * 10.f / 14.f);
            ImGui::TextFmt("Built on {} for {} using the {} backend with {}.", build_timestamp(), architecture(),
                           platform_backend, renderer_backend);
            ImGui::PopFont();
            ImGui::PopTextWrapPos();

            ImGui::Spacing();

            {
                ImGui::PushTextWrapPos(0.f);
                ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 16.f / 14.f);
                ImGui::TextUnformatted(
                    "HDRView is a simple research-oriented tool for examining, comparing, manipulating, and "
                    "converting high-dynamic range images.");
                ImGui::PopFont();

                ImGui::PopTextWrapPos();
            }

            ImGui::Spacing();

            ImGui::EndTable();
        }

        ImGui::Spacing();

        {
            ImGui::PushTextWrapPos(0.f);
            ImGui::TextUnformatted(
                "It is developed by Wojciech Jarosz, and is available under a 3-clause BSD license.");
            ImGui::PopTextWrapPos();
        }

        ImGui::Spacing();

        // side by side, or below each other in a narrow window such as on a phone
        const int columns = ImGui::GetContentRegionAvail().x > EmSize(33.f) ? 3 : 1;
        if (ImGui::BeginTable("about_navigation", columns, ImGuiTableFlags_SizingStretchSame))
        {
            // with this padding, AlignTextToFramePadding() centers text beside the keys
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, EmToVec2(0.f, 0.25f));
            const auto column = [this](const char *name, const function<void()> &draw_keys)
            {
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding(); // in every column, since a table reuses the previous one's offset
                ImGui::PushFont(m_sans_bold, 0.f);
                ImGui::TextAligned2(0.5f, -FLT_MIN, "%s", name);
                ImGui::PopFont();

                // centered using the width that the keys had in the previous frame
                float &width = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(name));
                ImGui::AlignCursor(width, 0.5f);
                ImGui::BeginGroup();
                ImGui::AlignTextToFramePadding();
                draw_keys();
                ImGui::EndGroup();
                width = ImGui::GetItemRectSize().x;
            };
            const float space  = ImGui::CalcTextSize(" ").x;
            const auto  scroll = [space](bool with_shift, const string &after = "")
            {
                if (with_shift)
                {
                    ImGui::KeyCaps(ImGuiMod_Shift);
                    ImGui::SameLine(0.f, space);
                }
                ImGui::TextUnformatted((with_shift ? "+ scroll" : "scroll") + after);
            };
            column("All commands", [this] { ImGui::KeyCaps(action("Command palette...").chord); });
            column("Pan",
                   [&]
                   {
                       ImGui::TextUnformatted("drag, or");
                       ImGui::SameLine(0.f, space);
                       scroll(!m_toolbox.scroll_pans);
                   });
            column("Zoom", [&] { scroll(m_toolbox.scroll_pans, k_reads_trackpad_pinch ? ", or pinch" : ""); });
            ImGui::PopStyleVar();
            ImGui::EndTable();
        }

        ImGui::Spacing();

        if (ImGui::BeginTabBar("AboutTabBar", ImGuiTabBarFlags_DrawSelectedOverline))
        {
            if (ImGui::BeginTabItem("Credits"))
            {
                ImVec2 child_size = ImVec2(0, EmSize(18.f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
                ImGui::BeginChild(ImGui::GetID("cfg_infos"), child_size, ImGuiChildFlags_AlwaysUseWindowPadding);

                ImGui::PushTextWrapPos(0.f);

                ImGui::Spacing();
                ImGui::TextUnformatted(
                    "HDRView additionally makes use of the following external libraries and techniques (in "
                    "alphabetical order):\n\n");

                // calculate left column based on the longest library name
                ImGui::PushFont(hdrview()->font("sans bold"), ImGui::GetStyle().FontSizeBase);
#ifndef __EMSCRIPTEN__
                float col_width = ImGui::CalcTextSize("nativefiledialog-extended").x;
#else
                float col_width = ImGui::CalcTextSize("emscripten-browser-file").x;
#endif
                ImGui::PopFont();

                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));

                if (ImGui::PE::Begin("about_table2", 0))
                {
                    ImGui::TableSetupColumn("one", ImGuiTableColumnFlags_WidthFixed, col_width);

                    ImGui::PE::Hyperlink("Dear ImGui", "Omar Cornut's immediate-mode graphical user interface for C++.",
                                         "https://github.com/ocornut/imgui");
#ifdef __EMSCRIPTEN__
                    ImGui::PE::Hyperlink("emscripten", "An MIT-licensed LLVM-to-WebAssembly compiler.",
                                         "https://github.com/emscripten-core/emscripten");
                    ImGui::PE::Hyperlink("emscripten-browser-file",
                                         "Armchair Software's MIT-licensed header-only C++ library "
                                         "to open and save files in the browser.",
                                         "https://github.com/Armchair-Software/emscripten-browser-file");
#endif
                    ImGui::PE::Hyperlink("{fmt}", "A modern formatting library.", "https://github.com/fmtlib/fmt");
                    ImGui::PE::Hyperlink("Hello ImGui", "Pascal Thomet's cross-platform starter-kit for Dear ImGui.",
                                         "https://github.com/pthom/hello_imgui");
                    if (ICCProfile::lcms_version() != 0)
                        ImGui::PE::Hyperlink("lcms2", "LittleCMS color management engine.",
                                             "https://github.com/mm2/Little-CMS");
                    if (HDRVIEW_ENABLE_AVIF)
                        ImGui::PE::Hyperlink("aom", "For encoding and decoding AV1/AVIF/AVIFS-compressed HEIF images.",
                                             "https://aomedia.googlesource.com/aom");
                    if (HDRVIEW_ENABLE_HEIC)
                        ImGui::PE::Hyperlink("libde265", "For decoding HEIC/HEVC/H265-compressed HEIF images.",
                                             "https://github.com/strukturag/libde265");
                    if (HDRVIEW_ENABLE_LIBHEIF)
                        ImGui::PE::Hyperlink("libheif", "For loading HEIF images.",
                                             "https://github.com/strukturag/libheif");
                    if (HDRVIEW_ENABLE_LIBJXL)
                        ImGui::PE::Hyperlink("libjxl", "For loading & saving JPEG-XL images.",
                                             "https://github.com/libjxl/libjxl");
                    if (HDRVIEW_ENABLE_LIBJPEG)
                        ImGui::PE::Hyperlink("libjpeg (turbo)", "For loading & saving JPEG images.",
                                             "https://github.com/libjpeg-turbo/libjpeg-turbo");
                    if (HDRVIEW_ENABLE_LIBPNG)
                        ImGui::PE::Hyperlink("libpng", "For loading & saving PNG images.",
                                             "https://github.com/pnggroup/libpng");
                    if (HDRVIEW_ENABLE_LIBRAW)
                        ImGui::PE::Hyperlink("libraw", "For loading RAW images.", "https://github.com/LibRaw/LibRaw");

                    if (HDRVIEW_ENABLE_LIBUHDR)
                        ImGui::PE::Hyperlink("libuhdr", "For loading Ultra HDR JPEG images.",
                                             "https://github.com/google/libultrahdr");
                    if (HDRVIEW_ENABLE_LIBWEBP)
                        ImGui::PE::Hyperlink("libwebp", "For loading & saving WebP images.",
                                             "https://github.com/webmproject/libwebp");
                    ImGui::PE::Hyperlink(
                        "linalg", "Sterling Orsten's public domain, single header short vector math library for C++.",
                        "https://github.com/sgorsten/linalg");
                    ImGui::PE::Hyperlink("NanoGUI", "Bits of code from Wenzel Jakob's BSD-licensed NanoGUI library.",
                                         "https://github.com/mitsuba-renderer/nanogui");
#ifndef __EMSCRIPTEN__
                    ImGui::PE::Hyperlink(
                        "nativefiledialog-extended",
                        "Bernard Teo's zlib-licensed native file dialogs for Windows, macOS and Linux.",
                        "https://github.com/btzy/nativefiledialog-extended");
#endif
                    ImGui::PE::Hyperlink("OpenEXR", "High Dynamic-Range (HDR) image file format.",
                                         "https://github.com/AcademySoftwareFoundation/openexr");
                    if (HDRVIEW_ENABLE_AVCI)
                        ImGui::PE::Hyperlink("OpenH264", "For decoding AVC/AVCI/AVCS/H264 files.",
                                             "https://github.com/cisco/openh264");
                    if (HDRVIEW_ENABLE_J2K)
                        ImGui::PE::Hyperlink("OpenJPEG",
                                             "For encoding/decoding J2K and HTJ2K codestreams, in native JPEG 2000 "
                                             "files and HEIF containers.",
                                             "https://github.com/uclouvain/openjpeg");
                    if (HDRVIEW_ENABLE_HTJ2K)
                        ImGui::PE::Hyperlink("OpenJPH", "For encoding HTJ2K-compressed HEIF images.",
                                             "https://github.com/aous72/OpenJPH");
                    ImGui::PE::Hyperlink("smalldds", "Single-header library for loading DDS images.",
                                         "https://github.com/wkjarosz/smalldds");
                    ImGui::PE::Hyperlink("sokol-shdc", "For cross-compiling shaders from a single source.",
                                         "https://github.com/floooh/sokol-tools");
                    ImGui::PE::Hyperlink("stb_image/write",
                                         "Single-header libraries for loading/saving various image formats.",
                                         "https://github.com/nothings/stb");
                    ImGui::PE::Hyperlink("tev", "Some code is adapted from Thomas Müller's tev.",
                                         "https://github.com/Tom94/tev");
                    ImGui::PE::Hyperlink("TinyXML2", "For parsing XMP metadata.",
                                         "https://github.com/leethomason/tinyxml2");
                    if (HDRVIEW_ENABLE_HEIC)
                        ImGui::PE::Hyperlink("x265", "For encoding HEIC/HEVC/H265 files.",
                                             "https://www.videolan.org/developers/x265.html");

                    ImGui::PE::End();
                }

                ImGui::PopStyleVar();
                ImGui::PopTextWrapPos();
                ImGui::EndChild();
                ImGui::PopStyleColor();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Build info"))
            {
                // Build the info text string for display and clipboard
                auto build_info_text = [&]()
                {
                    auto heif_info = get_heif_info();
                    auto j2k_info  = get_j2k_info();
                    auto jpg_info  = get_jpg_info();
                    auto png_info  = get_png_info();
                    auto jxl_info  = get_jxl_info();
                    auto raw_info  = get_raw_info();
                    auto uhdr_info = get_uhdr_info();
                    auto webp_info = get_webp_info();
                    auto tiff_info = get_tiff_info();

                    string info;
                    info += fmt::format("{:<16} : {}\n", "HDRView version", version());
                    info += fmt::format("{:<16} : {}\n", "Build timestamp", build_timestamp());
                    info += fmt::format("{:<16} : {}\n", "Architecture", architecture());
                    info += fmt::format("{:<16} : {}\n", "Build type", HDRVIEW_BUILD_TYPE);
                    info += fmt::format("{:<16} : {}\n", "Platform backend", platform_backend);
                    info += fmt::format("{:<16} : {}\n", "Renderer backend", renderer_backend);

                    info += fmt::format("{:<16} : {}\n", "ImGui version", ImGui::GetVersion());
                    info += fmt::format("{:<16} : {}\n", "HDR support", supports_hdr() ? "yes" : "no");
                    info += fmt::format("{:<16} : {}\n", "Display", m_display_cs.name());
                    // shown although the histogram also draws it, since it is the only display property
                    // that changes without user action
                    const float headroom = display_headroom();
                    info += fmt::format("{:<16} : {}\n", "Display headroom",
                                        headroom > 0.f ? fmt::format("{:.3g}x SDR white", headroom) : "unknown");

                    info += fmt::format("{:<16} : {}\n", "__EMSCRIPTEN__",
#ifdef __EMSCRIPTEN__
                                        "yes"
#else
                                        "(not defined)"
#endif
                    );
                    info += fmt::format("{:<16} : {}\n", "ASSETS_LOCATION",
#ifdef ASSETS_LOCATION
                                        ASSETS_LOCATION
#else
                                        "(not defined)"
#endif
                    );
                    info += fmt::format("{:<16} : {}\n", "HDRVIEW_ICONSET",
#ifdef HDRVIEW_ICONSET_FA6
                                        "Font Awesome 6"
#elif defined(HDRVIEW_ICONSET_LC)
                                        "Lucide Icons"
#elif defined(HDRVIEW_ICONSET_MS)
                                        "Material Symbols"
#elif defined(HDRVIEW_ICONSET_MD)
                                        "Material Design"
#elif defined(HDRVIEW_ICONSET_MDI)
                                        "Material Design Icons"
#endif
                    );

                    info += "\nBuild flag\n";
                    info += fmt::format("{:=<28}\n", "");

                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBPNG);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBJPEG);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBUHDR);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBJXL);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBHEIF);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_J2K);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_HTJ2K);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_AVIF);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_DAV1D);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_HEIC);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_AVCI);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBWEBP);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBTIFF);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_LIBRAW);
                    info += PRINT_FEATURE("{:22} : {}\n", HDRVIEW_ENABLE_X3F);
                    info += "\n";

                    info += fmt::format("{:<8} {:<15}\n", "Library", "Version");
                    info += fmt::format("{:=<8} {:=<15}\n", "", "");
                    info += fmt::format(
                        "{:<8} {:<15}\n", "OpenEXR",
                        fmt::format("{}.{}.{}", OPENEXR_VERSION_MAJOR, OPENEXR_VERSION_MINOR, OPENEXR_VERSION_PATCH));

                    info +=
                        fmt::format("{:<8} {:<15}\n", "lcms2",
                                    ICCProfile::lcms_version() ? to_string(ICCProfile::lcms_version()) : "not found");

                    info += fmt::format("{:<8} {:<15}\n", "libheif", heif_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libjpeg", jpg_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libjxl", jxl_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libpng", png_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libraw", raw_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libtiff", tiff_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libuhdr", uhdr_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "libwebp", webp_info.value("version", "not enabled"));
                    info += fmt::format("{:<8} {:<15}\n", "openjpeg", j2k_info.value("version", "not enabled"));

                    if (png_info.value("enabled", false))
                    {
                        info += "\nlibpng features:\n";
                        info += fmt::format("{:=<23}\n", "");
                        for (auto &it : png_info["features"].items())
                        {
                            auto key = it.key();
                            bool val = it.value().get<bool>();
                            info += fmt::format("{:<16} : {}\n", key, val ? "yes" : "no");
                        }
                    }

                    if (heif_info.value("enabled", false))
                    {
                        info += "\nlibheif compression support:\n";
                        info += fmt::format("{:<13} {:<8} {:<8} {}\n", "Format", "decoding", "encoding", "decoder");
                        info += fmt::format("{:=<13} {:=<8} {:=<8} {:=<24}\n", "", "", "", "");
                        if (heif_info.contains("features") && heif_info["features"].contains("compression"))
                        {
                            for (auto &it : heif_info["features"]["compression"].items())
                            {
                                auto codec = it.key();
                                auto val   = it.value();
                                bool dec   = val.value("decoder", false);
                                bool enc   = val.value("encoder", false);
                                // The decoding plugin matters where several can decode: dav1d decodes AVIF
                                // when available, and libaom otherwise, several times slower.
                                info += fmt::format("{:<13} {:<8} {:<8} {}\n", codec, dec ? "yes" : "no",
                                                    enc ? "yes" : "no", val.value("decoder_used", ""));
                            }
                        }
                    }
                    return info;
                };

                string build_info = build_info_text();

                ImVec2 child_size = ImVec2(0, EmSize(18.f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
                ImGui::BeginChild(ImGui::GetID("cfg_infos"), child_size, ImGuiChildFlags_AlwaysUseWindowPadding,
                                  ImGuiWindowFlags_HorizontalScrollbar);

                // ImGui::PushTextWrapPos(0.f);

                ImGui::PushFont(m_mono_regular, 0.f);
                ImGui::TextUnformatted(build_info.c_str());
                ImGui::PopFont();
                ImGui::Tooltip("Click to copy to clipboard.");
                if (ImGui::IsItemClicked())
                    ImGui::SetClipboardText(build_info.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                // ImGui::PopTextWrapPos();
                ImGui::EndChild();
                ImGui::PopStyleColor();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        if (ImGui::Button("Dismiss", EmToVec2(8.f, 0.f)) || ImGui::Shortcut(ImGuiKey_Escape) ||
            ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_Space) ||
            ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_Slash))
            ImGui::CloseCurrentPopup();

        ImGui::ScrollWhenDraggingOnVoid(ImVec2(0.0f, -ImGui::GetIO().MouseDelta.y), ImGuiMouseButton_Left);
        ImGui::EndPopup();
    }
}
