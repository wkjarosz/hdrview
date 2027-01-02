/** \file welcome.cpp
    \author Wojciech Jarosz
*/

#include "welcome.h"

#include "app.h"
#include "imgui_ext.h"
#include "version.h"

#include <hello_imgui/hello_imgui.h>

using namespace std;
using HelloImGui::EmSize;

static constexpr float k_name_size = 24.f / 14.f; ///< Font size of HDRView's name, relative to the text below it

/// Draw HDRView's icon, name and version, centered in the current window.
static void draw_title(float icon_size)
{
    ImGui::AlignCursor(icon_size, 0.5f);
    ImGui::Image(HelloImGui::ImTextureIdFromAsset("app_settings/icon-320.png"), ImVec2(icon_size, icon_size),
                 ImVec2(0.f, 0.f), ImVec2(1.f, 1.f));
    ImGui::PushFont(hdrview()->font("sans bold"), ImGui::GetStyle().FontSizeBase * k_name_size);
    ImGui::TextAligned2(0.5f, -FLT_MIN, "HDRView");
    ImGui::PopFont();
    ImGui::TextAligned2(0.5f, -FLT_MIN, "%s", version().c_str());
}

/// Draw one row of the welcome screen's table, and return whether the user clicked it.
static bool command_row(const string &name, ImGuiKeyChord chord, bool enabled, bool show_keys, ImU32 key_text)
{
    const float height = 1.5f * ImGui::GetFontSize(); // the height of KeyCaps()
    ImGui::BeginDisabled(!enabled);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    const bool clicked =
        ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns, ImVec2(0.f, height));
    if (show_keys)
    {
        ImGui::TableNextColumn();
        if (chord)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, key_text);
            ImGui::KeyCaps(chord, 1.f);
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndDisabled();
    return clicked;
}

void draw_welcome_screen(const Box2f &area, bool has_recent_files)
{
    const char *commands[] = {"New image...", "Open image...", "Paste", "Command palette...", "Show help"};
#if defined(__EMSCRIPTEN__)
    constexpr bool offers_recent = false; // the browser gives us files without their paths
#else
    constexpr bool offers_recent = true;
#endif

    const float2    available  = area.size();
    constexpr float icon_size  = 160.f; // the image has twice as many pixels, for high-density displays
    const float     gap        = EmSize(2.f);
    const float     full_width = EmSize(15.5f); // the width of a row with its shortcut
    const float     spacing    = ImGui::GetStyle().ItemSpacing.y;
    const float     rows =
        (1.5f * EmSize() + 2.f * ImGui::GetStyle().CellPadding.y) * (std::size(commands) + offers_recent);
    const float2 title{std::max(icon_size, ImGui::CalcTextSize(version().c_str()).x),
                       icon_size + k_name_size * EmSize() + EmSize() + 3.f * spacing};

    // the space each layout takes up, with a margin around it
    const float2 stacked{full_width + gap, title.y + gap + rows + gap};
    const float2 beside{title.x + gap + full_width + gap, std::max(title.y, rows) + gap};
    const auto fit = [&available](const float2 &size) { return std::min(available.x / size.x, available.y / size.y); };

    // In a narrow area we shorten the rows of the stacked layout, so we test only its height.
    const bool  prefer_beside = fit(beside) > fit(stacked);
    const bool  show_title    = prefer_beside ? fit(beside) >= 1.f : available.y >= stacked.y;
    const bool  side_by_side  = show_title && prefer_beside;
    const float row_width     = std::min(full_width, available.x - gap);
    const bool  show_keys     = row_width >= full_width;
    if (row_width < EmSize(8.f) || available.y < rows + EmSize())
        return;

    ImGui::SetNextWindowPos(area.center(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(side_by_side ? title.x + gap + row_width : row_width, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::Begin("##Welcome", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    // The empty viewport is dark gray in every theme, so we use the same text and highlight colors in all of them.
    const ImU32 key_text = ImGui::GetColorU32(ImGuiCol_Text); // for the keys, which have the theme's button color
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(200, 200, 200, 255));
    const float top = ImGui::GetCursorPosY(), height = std::max(title.y, rows);
    if (show_title)
    {
        if (side_by_side)
            ImGui::SetCursorPosY(top + 0.5f * (height - title.y));
        ImGui::BeginChild("##Title", ImVec2(side_by_side ? title.x : 0.f, title.y), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground);
        draw_title(icon_size);
        ImGui::EndChild();
        if (side_by_side)
        {
            ImGui::SameLine(0.f, gap);
            ImGui::SetCursorPosY(top + 0.5f * (height - rows));
        }
        else
            ImGui::SetCursorPosY(top + title.y + gap);
    }

    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(255, 255, 255, 25));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(255, 255, 255, 45));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableRounding, ImGui::GetStyle().MenuItemRounding);
    if (ImGui::BeginTable("##Commands", show_keys ? 2 : 1, ImGuiTableFlags_PadOuterX))
    {
        ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch);
        if (show_keys)
            ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthFixed, EmSize(6.5f));

        for (const char *name : commands)
        {
            const ImGui::Action &a = hdrview()->action(name);
            if (command_row(name, a.chord, a.enabled(), show_keys, key_text))
            {
                if (a.p_selected)
                    *a.p_selected = !*a.p_selected;
                a.callback();
            }
            if (offers_recent && name == commands[1] &&
                command_row("Open recent", ImGuiKey_None, has_recent_files, show_keys, key_text))
                hdrview()->open_command_palette("Open recent");
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    ImGui::End();
}
