//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/toolbox.h"

#include "edit/tools.h"
#include "imgui_ext.h"
#include "imgui_internal.h"

void Toolbox::select(MouseMode m)
{
    if (m != mode)
        finish();
    mode = m;
    for (int i = 0; i < MouseMode_COUNT; ++i) selected[i] = (i == m);
}

void Toolbox::finish()
{
    if (!tools.empty())
        current().finish();
}

void Toolbox::save(json &j) const
{
    j["tool palette wide"] = wide;
    j["paint colors"]      = {{"foreground", colors.foreground},
                              {"background", colors.background},
                              {"foreground exposure", colors.foreground_exposure},
                              {"background exposure", colors.background_exposure}};
    // only the tools that have settings
    for (const auto &tool : tools)
        if (json settings; tool->save(settings), !settings.is_null())
            j["tools"][tool->info().name] = std::move(settings);
}

void Toolbox::load(const json &j)
{
    wide = j.value<bool>("tool palette wide", wide);
    if (const auto c = j.find("paint colors"); c != j.end() && c->is_object())
    {
        colors.foreground          = c->value<float4>("foreground", colors.foreground);
        colors.background          = c->value<float4>("background", colors.background);
        colors.foreground_exposure = c->value<float>("foreground exposure", colors.foreground_exposure);
        colors.background_exposure = c->value<float>("background exposure", colors.background_exposure);
    }
    if (const auto saved = j.find("tools"); saved != j.end() && saved->is_object())
        for (const auto &tool : tools)
            if (const auto it = saved->find(tool->info().name); it != saved->end() && it->is_object())
                tool->load(*it);
}

bool space_pans()
{
    const auto &io = ImGui::GetIO();
    return ImGui::IsKeyDown(ImGuiKey_Space) && !io.WantTextInput &&
           ImGui::GetKeyData(ImGuiKey_Space)->DownDuration >= io.MouseDownDuration[ImGuiMouseButton_Left];
}

bool tool_shortcut(ImGuiKeyChord chord, ImGuiInputFlags flags)
{
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        return false;
    return ImGui::Shortcut(chord, flags | ImGuiInputFlags_RouteGlobal, ImHashStr("HDRView tool"));
}

void draw_tool_palette_contents(Toolbox &box, bool vertical, bool open,
                                const std::function<void(MouseMode)> &button,
                                const std::function<float4(float4)> &tonemap)
{
    // A button at the start of the title bar widens the palette to two buttons across and narrows it again: a
    // pair of chevrons pointing the way the palette would grow or shrink. It is put together from Dear ImGui's
    // internals as its own collapse button is, since an ordinary item cannot sit in a title bar.
    {
        ImGuiWindow *w   = ImGui::GetCurrentWindow();
        const ImRect bar = w->TitleBarRect();
        const float  r   = 0.5f * bar.GetHeight();
        const ImVec2 c(bar.Min.x + ImGui::GetStyle().FramePadding.x + 0.6f * r, bar.Min.y + r);
        const ImRect bb(c.x - r, bar.Min.y, c.x + r, bar.Max.y);
        const ImGuiID id = w->GetID("#WIDEN");

        ImGui::PushClipRect(bar.Min, bar.Max, false);
        bool hovered = false, held = false;
        if (ImGui::ItemAdd(bb, id) && ImGui::ButtonBehavior(bb, id, &hovered, &held))
            box.wide = !box.wide;
        if (hovered || held)
            w->DrawList->AddCircleFilled(c, 0.8f * r,
                                         ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered));

        // across the palette: outward to widen it, back to narrow it
        const float  sign = box.wide ? -1.f : 1.f, s = 0.3f * r;
        const ImVec2 out = vertical ? ImVec2(sign, 0.f) : ImVec2(0.f, sign), side(out.y, out.x);
        for (float at : {-0.5f, 0.5f})
        {
            const ImVec2 tip(c.x + out.x * s * (at + 0.5f), c.y + out.y * s * (at + 0.5f));
            const ImVec2 points[3] = {ImVec2(tip.x - (out.x + side.x) * s, tip.y - (out.y + side.y) * s), tip,
                                      ImVec2(tip.x - (out.x - side.x) * s, tip.y - (out.y - side.y) * s)};
            w->DrawList->AddPolyline(points, 3, ImGui::GetColorU32(ImGuiCol_Text), 1.5f);
        }
        ImGui::PopClipRect();
        if (hovered)
            ImGui::SetTooltip(box.wide ? "Narrow the palette to one button across."
                                       : "Widen the palette to two buttons across.");
    }

    if (!open)
        return;

    // Whole pixels: ImGui truncates the layout cursor to integers as it stacks items, so a fractional gap drifts
    // out of step with the auto-fit size. The same gap whichever way the buttons run; ItemSpacing supplies it down
    // a column.
    const float gap = ImTrunc(ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));

    // The buttons run along the palette, one or two across it, with the color wells after them, as large as the
    // palette is across.
    const int across = box.wide ? 2 : 1;
    const int along  = (MouseMode_COUNT + across - 1) / across;
    ImGui::BeginGroup();
    for (int i = 0; i < MouseMode_COUNT; ++i)
    {
        if (i % (vertical ? across : along))
            ImGui::SameLine(0.f, gap);
        button(i);
        if (box[i].draw_flyout(vertical))
            box.select(i);
    }
    ImGui::EndGroup();
    if (!vertical)
        ImGui::SameLine(0.f, gap);
    // with a button to swap the two in the corner they leave free, once there is room for one
    draw_paint_color_wells(box.colors, tonemap, across * ImGui::IconButtonSize().y + (across - 1) * gap, box.wide);
    ImGui::PopStyleVar();
}
