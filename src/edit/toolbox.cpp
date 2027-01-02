//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/toolbox.h"

#include "colorspace.h"
#include "imgui_ext.h"
#include "imgui_internal.h"

#include <cfloat>
#include <cmath>
#include <hello_imgui/hello_imgui.h>
#include <optional>
#include <spdlog/fmt/fmt.h>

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
    j["show tool palette"]     = palette.shown;
    j["tool palette vertical"] = palette.vertical;
    j["tool palette columns"]  = palette.columns;
    j["tool palette corner"]   = palette.corner;
    j["scroll pans"]           = scroll_pans;
    j["paint colors"]          = {{"foreground", colors.foreground},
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
    palette.shown    = j.value<bool>("show tool palette", palette.shown);
    palette.vertical = j.value<bool>("tool palette vertical", palette.vertical);
    palette.columns  = std::clamp(j.value<int>("tool palette columns", palette.columns), 0, 2);
    scroll_pans      = j.value<bool>("scroll pans", scroll_pans);
    palette.corner   = std::clamp(j.value<int>("tool palette corner", palette.corner), 0, 3);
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

namespace
{
/// Convert \p v between a vertical palette's layout and the palette's own; a horizontal palette is the transpose.
float2 oriented(float2 v, bool vertical) { return vertical ? v : float2{v.y, v.x}; }

/// Draw the foreground and background color wells, each opening an HDR color picker.
/**
    Each well shows its color as the viewport would, through \p tonemap. One small button swaps the two colors, and
    another resets them to black and white. In a palette \p across buttons wide, the wells are as large as a button and
    follow each other along the palette if \p across is one, after the two small buttons side by side. Otherwise, the
    wells overlap in a square as wide as the palette, with the small buttons in the two corners they leave free.
*/
void draw_color_wells(PaintColors &colors, const std::function<float4(float4)> &tonemap, int across, bool vertical,
                      float gap)
{
    const bool  overlap = across > 1;
    const float button  = ImGui::IconButtonSize().y;
    const float size    = across * button + (across - 1) * gap; // the palette's width
    // Overlapping wells are two thirds of the palette wide, as in ImGui::StrokeFillSwatches().
    const float  sw   = overlap ? std::floor(size * 2.f / 3.f) : button;
    const float2 step = overlap ? float2{size - sw} : oriented({0.f, sw + gap}, vertical);
    const float2 pos  = ImGui::GetCursorScreenPos();

    const float  small      = overlap ? size - sw : std::floor(0.5f * size);
    const float2 default_at = overlap ? pos + float2{0.f, sw} : pos;
    const float2 swap_at    = pos + (overlap ? float2{sw, 0.f} : oriented({size - small, 0.f}, vertical));
    const float2 wells      = overlap ? pos : pos + oriented({0.f, small + gap}, vertical);

    auto well = [&tonemap, sw](const char *id, const char *name, float2 at, float4 &color, float &exposure)
    {
        // the color as the viewport would show it, with its exposure applied
        const float4 t =
            linear_to_sRGB(tonemap(float4{float3{color.x, color.y, color.z} * std::pow(2.f, exposure), 1.f}));
        const ImVec4 shown(t.x, t.y, t.z, color.w);

        ImGui::ColorSwatchOptions options;
        options.picker_flags =
            ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoSidePreview;
        options.shown       = &shown;
        options.tooltip     = name;
        options.exposure    = &exposure;
        ImGui::SetCursorScreenPos(at);
        ImGui::ColorSwatch(id, color, sw, options);
    };

    ImGui::BeginGroup();
    // the background first, so that the foreground is drawn over its corner and gets the clicks there
    ImGui::SetNextItemAllowOverlap();
    well("background", "Background color", wells + step, colors.background, colors.background_exposure);
    well("foreground", "Foreground color", wells, colors.foreground, colors.foreground_exposure);

    ImGui::SetCursorScreenPos(swap_at);
    if (ImGui::InvisibleButton("##swap", ImVec2(small, small)))
        colors.swap();

    // a quarter-circle arc with an arrowhead at each end
    ImDrawList  *dl   = ImGui::GetWindowDrawList();
    const ImU32  col  = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const float  head = 0.13f * small;
    const float  r    = 0.3f * small;
    const float2 c    = swap_at + float2{0.4f * small, 0.6f * small};
    const float2 up = c + float2{0.f, -r}, right = c + float2{r, 0.f};
    dl->PathArcTo(c, r, -1.5707963f, 0.f);
    dl->PathStroke(col, std::max(1.f, 0.08f * small));
    dl->AddTriangleFilled(up + float2{-head, 0.f}, up + float2{0.f, -head}, up + float2{0.f, head}, col);
    // both triangles have the same winding, since the antialiased fill's size depends on it
    dl->AddTriangleFilled(right + float2{0.f, head}, right + float2{-head, 0.f}, right + float2{head, 0.f}, col);
    ImGui::Tooltip("Swap the foreground and background colors (X).");

    ImGui::SetCursorScreenPos(default_at);
    if (ImGui::InvisibleButton("##default", ImVec2(small, small)))
        colors.reset();

    // the two wells in miniature, in whole pixels
    const ImU32  outline = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const float  side = std::round(0.45f * small), offset = std::round(0.25f * small);
    const float2 first = default_at + la::round(float2{0.5f * (small - side - offset)});
    for (const auto &[lo, fill] : {std::pair{first + offset, IM_COL32_WHITE}, std::pair{first, IM_COL32_BLACK}})
    {
        dl->AddRectFilled(lo, lo + side, outline);
        dl->AddRectFilled(lo + 1.f, lo + side - 1.f, fill);
    }
    ImGui::Tooltip("Reset the foreground to black and the background to white (D).");

    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(wells - pos + step + float2{sw});
    ImGui::EndGroup();
}

/// The space between the edge of the palette, or of a flyout, and its buttons.
/**
    It is a whole number of pixels. Dear ImGui truncates the layout cursor to integers, so fractional padding would make
    the bottom margin narrower than the top one.
*/
float palette_padding() { return ImTrunc(HelloImGui::EmSize(0.3f)); }

/// The distance between the palette's buttons, in whole pixels like Dear ImGui's own layout cursor.
float palette_gap() { return ImTrunc(ImGui::GetStyle().ItemInnerSpacing.x); }

/// The distance from one of the palette's buttons to the next, in whole pixels.
float palette_cell() { return ImTrunc(ImGui::IconButtonSize().x + palette_gap()); }

/// The size of the palette's window when it is \p columns buttons across, or collapsed if \p columns is 0.
float2 palette_size(bool vertical, int columns)
{
    const float bar = ImGui::GetFrameHeight(), button = ImGui::IconButtonSize().x, gap = palette_gap();
    const float pad = 2.f * palette_padding();
    if (columns == 0)
        return oriented({button + pad, bar}, vertical);

    // the color wells, as draw_color_wells() lays them out
    const float across = columns * button + (columns - 1) * gap;
    const float wells  = columns > 1 ? across : std::floor(0.5f * button) + 2.f * (gap + button);
    const int   lines  = (MouseMode_COUNT + columns - 1) / columns;
    return oriented({across + pad, bar + lines * palette_cell() + wells + pad}, vertical);
}

/// Draw the flyout of \p tool's variants behind its palette button, the last item drawn.
/**
    \p vertical is whether the palette lists its tools top to bottom; the variants run across it. Returns true if
    the user picks a variant, which also selects it.
*/
bool draw_flyout(Tool &tool, bool vertical)
{
    // a triangle in the button's corner, the usual mark for a palette button with a flyout
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const float  s = 0.13f * (hi.x - lo.x), inset = 0.06f * (hi.x - lo.x);
    const ImVec2 corner(hi.x - inset, hi.y - inset);
    ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(corner.x - s, corner.y), corner,
                                                  ImVec2(corner.x, corner.y - s), ImGui::GetColorU32(ImGuiCol_Text));

    // Holding the button for k_hold seconds, or right-clicking it, opens the popup instead of selecting the tool.
    // The open popup then blocks the mouse release, so the button does not also register a click. The right button
    // opens it on the release, since the press of a right click closes any open popup, as when a touch screen's long
    // press, which has already opened the flyout, ends in one.
    constexpr float k_hold = 0.35f;
    const auto     &name   = tool.info().name;
    if (!ImGui::IsPopupOpen(name.c_str()))
    {
        if (ImGui::IsItemActive() && ImGui::GetIO().MouseDownDuration[ImGuiMouseButton_Left] > k_hold)
            ImGui::OpenPopup(name.c_str());
        ImGui::OpenPopupOnItemClick(name.c_str(), ImGuiPopupFlags_MouseButtonRight);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(palette_padding(), palette_padding()));
    const bool open = ImGui::BeginPopup(name.c_str());
    ImGui::PopStyleVar();
    if (!open)
        return false;
    bool chosen = false;
    for (int n = 0; n < int(tool.variants().size()); ++n)
    {
        const auto &v        = tool.variants()[size_t(n)];
        bool        selected = n == tool.variant();
        if (n && vertical)
            ImGui::SameLine();
        if (ImGui::IconButton(fmt::format("{}##{}", v.icon, v.name).c_str(), &selected))
        {
            tool.set_variant(n);
            chosen = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemTooltip("%s", v.name.c_str());
    }
    ImGui::EndPopup();
    return chosen;
}

/// Draw the button at the start of the palette's title bar \p bar that steps through the palette's sizes.
/**
    Each click goes from one column to two, then to the title bar alone, then back to one column. A horizontal palette
    has rows instead, and its title bar runs down its left edge.
*/
void draw_size_button(int &columns, bool vertical, const ImRect &bar)
{
    // It shows two chevrons pointing the way the palette would grow or shrink. We build it from Dear ImGui's
    // internals, because an ordinary item would move the layout cursor and count toward the size of the window.
    ImGuiWindow  *w     = ImGui::GetCurrentWindow();
    const float   r     = 0.5f * oriented(bar.GetSize(), vertical).y;
    const float   start = ImGui::GetStyle().FramePadding.x + 0.6f * r;
    const float2  c     = float2{bar.Min} + oriented({start, r}, vertical);
    const ImRect  bb(c - r, c + r);
    const ImGuiID id = w->GetID("#SIZE");

    ImGui::PushClipRect(bar.Min, bar.Max, true);
    bool hovered = false, held = false;
    if (ImGui::ItemAdd(bb, id) && ImGui::ButtonBehavior(bb, id, &hovered, &held))
        columns = (columns + 1) % 3;
    if (hovered || held)
        w->DrawList->AddCircleFilled(c, 0.8f * r,
                                     ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered));

    // the chevrons point across the palette to add a column, toward the title bar to collapse it, and away to expand it
    const float  s     = 0.3f * r;
    const float2 out   = oriented(columns == 2   ? float2{0.f, -1.f}
                                  : columns == 1 ? float2{1.f, 0.f}
                                                 : float2{0.f, 1.f},
                                  vertical);
    const ImVec2 side(out.y, out.x);
    for (float at : {-0.5f, 0.5f})
    {
        const ImVec2 tip(c.x + out.x * s * (at + 0.5f), c.y + out.y * s * (at + 0.5f));
        const ImVec2 points[3] = {ImVec2(tip.x - (out.x + side.x) * s, tip.y - (out.y + side.y) * s), tip,
                                  ImVec2(tip.x - (out.x - side.x) * s, tip.y - (out.y - side.y) * s)};
        w->DrawList->AddPolyline(points, 3, ImGui::GetColorU32(ImGuiCol_Text), 1.5f);
    }
    ImGui::PopClipRect();
    if (hovered)
        ImGui::SetTooltip("%s", columns == 0   ? "Expand the palette."
                                : columns == 1 ? "Widen the palette to two buttons across."
                                               : "Collapse the palette to its title bar.");
}

/// Draw a resize handle on the edge of the palette's window \p box that is opposite its \p corner along \p axis.
/**
    It looks like the edges of a resizable window. Dear ImGui can only make all four edges resizable, so we draw our
    own. The handle extends from the padding inside \p box to the edge of \p hit, the area where the window is hovered.
    While the user drags the handle, we return the size along \p axis that would put the edge at the mouse.
*/
std::optional<float> resize_handle(const char *name, const ImRect &box, const ImRect &hit, int axis, int corner)
{
    const bool at_min = corner & (axis + 1); // the left or top edge, for a palette at the right or bottom
    ImRect     bb     = hit;
    if (at_min)
        bb.Max[axis] = box.Min[axis] + palette_padding();
    else
        bb.Min[axis] = box.Max[axis] - palette_padding();

    ImGuiWindow  *w       = ImGui::GetCurrentWindow();
    const ImGuiID id      = w->GetID(name);
    bool          hovered = false, held = false;
    if (!ImGui::ItemAdd(bb, id, nullptr, ImGuiItemFlags_NoNav))
        return std::nullopt;
    ImGui::ButtonBehavior(bb, id, &hovered, &held, ImGuiButtonFlags_NoNavFocus);

    // the delay Dear ImGui uses for window edges, so that the handle does not flash when the mouse crosses it
    constexpr float delay = 0.04f;
    if (held || (hovered && ImGui::GetCurrentContext()->HoveredIdTimer > delay))
    {
        ImGui::SetMouseCursor(axis == 0 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);

        // the line stops before the one rounded corner, which is diagonally opposite `corner`
        const float thickness = std::max(2.f, w->WindowBorderSize);
        ImRect      line      = box;
        if (at_min)
            line.Max[axis] = line.Min[axis] + thickness;
        else
            line.Min[axis] = line.Max[axis] - thickness;
        if (corner & (2 - axis))
            line.Min[1 - axis] += w->WindowRounding;
        else
            line.Max[1 - axis] -= w->WindowRounding;
        w->DrawList->AddRectFilled(line.Min, line.Max,
                                   ImGui::GetColorU32(held ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered));
    }
    if (!held || !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        return std::nullopt;
    const float mouse = ImGui::GetIO().MousePos[axis];
    return at_min ? box.Max[axis] - mouse : mouse - box.Min[axis];
}

/// Draw the handles that resize the palette, whose window is \p box, and return whether the user is dragging one.
/**
    Dragging an edge selects the layout whose size in that direction is closest to the mouse. As the user drags the
    right edge of a one-column palette outward, the palette changes to two columns, then two rows, then one row.
*/
bool draw_resize_handles(Toolbox::Palette &palette, bool vertical, const ImRect &box)
{
    // The user can grab the edge of a resizable window from a few pixels outside it. We extend the area where our
    // window is hovered by the same distance, on the edges that have a handle. Begin() resets it on every frame.
    const bool  collapsed  = palette.columns == 0;
    const int   along      = vertical ? 1 : 0;
    auto        has_handle = [&](int axis) { return !collapsed || axis == along; };
    ImRect      hit        = box;
    const float outside    = ImGui::GetCurrentContext()->WindowsBorderHoverPadding;
    for (const int axis : {0, 1})
        if (has_handle(axis))
        {
            if (palette.corner & (axis + 1))
                hit.Min[axis] -= outside;
            else
                hit.Max[axis] += outside;
        }
    ImGui::GetCurrentWindow()->OuterRectClipped = hit;

    bool resizing = false;
    for (const int axis : {0, 1})
    {
        if (!has_handle(axis))
            continue;
        const auto size = resize_handle(axis == 0 ? "#RESIZE_X" : "#RESIZE_Y", box, hit, axis, palette.corner);
        if (!size)
            continue;
        resizing = true;

        // all layouts, from the smallest to the largest along this axis
        const bool parallel = axis == 1; // the value of palette.vertical for a palette that runs along this axis
        float      closest  = FLT_MAX;
        for (const auto &[v, columns] : {std::pair{parallel, 0}, std::pair{!parallel, 1}, std::pair{!parallel, 2},
                                         std::pair{parallel, 2}, std::pair{parallel, 1}})
            if (const float d = std::abs(palette_size(v, columns)[axis] - *size); d < closest)
            {
                closest          = d;
                palette.vertical = v;
                palette.columns  = columns;
            }
    }
    return resizing;
}
} // namespace

Box2f Toolbox::area_beside_palette(Box2f viewport) const
{
    const Palette &p = settled_palette;
    if (!palette.shown || p.columns == 0)
        return viewport;

    const int   axis   = p.vertical ? 0 : 1;
    const bool  at_end = p.corner & (axis + 1); // at the right or bottom edge
    const float size   = palette_size(p.vertical, p.columns)[axis];
    if (at_end)
        viewport.max[axis] -= size;
    else
        viewport.min[axis] += size;
    return viewport;
}

void Toolbox::draw_palette(float2 viewport_min, float2 viewport_size, bool over_separator,
                           const std::function<void(MouseMode)> &button, const std::function<float4(float4)> &tonemap)
{
    if (!palette.shown)
        return;

    // We anchor the palette to a corner of the viewport. The user can drag it anywhere within the viewport while
    // an outline shows the nearest corner, to which we snap it on release. The side borders go over the separators
    // beside the viewport, where we don't draw them.
    const float2 border{ImGui::GetStyle().WindowBorderSize, 0.f};
    const float2 lo = viewport_min - border, hi = viewport_min + viewport_size + border;
    const float2 pivot{(palette.corner & 1) ? 1.f : 0.f, (palette.corner & 2) ? 1.f : 0.f};
    ImGui::SetNextWindowSizeConstraints(float2{0.f}, hi - lo);
    if (const ImGuiWindow *w = ImGui::FindWindowByName("##ToolPalette"); w && palette.dragging)
        // Dear ImGui has already moved the window to follow the mouse
        ImGui::SetNextWindowPos(max(lo, min(float2{w->Pos}, hi - float2{w->Size})));
    else
        ImGui::SetNextWindowPos(lo + pivot * (hi - lo), ImGuiCond_Always, pivot);

    const float pad = palette_padding();
    // The size button and the menu change these partway through the frame, so we use one value for the whole frame.
    const bool vertical  = palette.vertical;
    const int  columns   = palette.columns;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.f, 1.f));

    // AlwaysAutoResize would fit the window to its previous frame's contents, which is the wrong size on the first
    // frame of a new layout.
    const float bar_height = ImGui::GetFrameHeight();
    ImGui::SetNextWindowSize(palette_size(vertical, columns));

    // A separator beside the viewport reacts a few pixels beyond its edges, where the palette would block it. We give
    // it the mouse in the palette's padding, but not over the buttons.
    const float2 inset = float2{pad} - border;
    const ImRect buttons(viewport_min + inset, viewport_min + viewport_size - inset);
    const ImVec2 mouse = ImGui::GetIO().MousePos; // may be invalid, e.g. between touches
    const bool   yield =
        over_separator && !palette.dragging && ImRect(lo, hi).Contains(mouse) && !buttons.Contains(mouse);

    // Dear ImGui has no title bar for a side, so we draw our own in both layouts. A window without a stock title bar
    // can be dragged by any empty spot, our bar included. NoDocking is required because the app runs in
    // ProvideFullScreenDockSpace mode, whose dockspace would otherwise dock the window. NoSavedSettings prevents a
    // stale position in imgui.ini from overriding the anchoring above.
    const bool open =
        ImGui::Begin("##ToolPalette", nullptr,
                     (yield ? ImGuiWindowFlags_NoMouseInputs : 0) | ImGuiWindowFlags_NoDocking |
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(2);

    // We clip everything in the palette to the viewport, so that it is never drawn over the separators.
    ImGui::PushClipRect(viewport_min, viewport_min + viewport_size, false);

    // We draw the background and border ourselves, to round only the corner that faces away from the viewport's edges
    // and to leave the separators visible. A palette being dragged has all its corners rounded. The background is
    // opaque, since the palette is over image content of any brightness.
    ImGuiWindow      *w   = ImGui::GetCurrentWindow();
    const ImRect      box = w->Rect();
    const ImDrawFlags round =
        palette.dragging ? ImDrawFlags_RoundAll : ImDrawFlags_RoundTopLeft << (3 - palette.corner);
    if (palette.dragging)
    {
        const float2 corner = lo + pivot * (hi - lo - float2{w->Size});
        ImRect       target(corner, corner + float2{w->Size});
        target.ClipWith(ImRect(viewport_min, viewport_min + viewport_size));
        target.Expand(-1.f); // the outline is centered on the rectangle, so this keeps its whole width in the viewport
        w->DrawList->AddRect(target.Min, target.Max, ImGui::GetColorU32(ImGui::AccentColor()), w->WindowRounding, 2.f,
                             ImDrawFlags_RoundTopLeft << (3 - palette.corner));
    }
    w->DrawList->AddRectFilled(box.Min, box.Max, ImGui::GetColorU32(ImGuiCol_WindowBg) | IM_COL32_A_MASK,
                               w->WindowRounding, round);
    w->DrawList->AddRect(box.Min, box.Max, ImGui::GetColorU32(ImGuiCol_Border), w->WindowRounding, w->WindowBorderSize,
                         round);

    // the title bar, inside the window's border and along its whole top or left edge
    const float  length = oriented(w->Size, vertical).x;
    const ImRect bar(w->Pos, float2{w->Pos} + oriented({length, bar_height}, vertical));
    ImRect       fill = box;
    fill.Expand(-w->WindowBorderSize);
    ImGui::PushClipRect(bar.Min, bar.Max, true);
    // the palette stays highlighted while one of its popups has the focus, as with a stock title bar
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    w->DrawList->AddRectFilled(fill.Min, fill.Max,
                               ImGui::GetColorU32(focused ? ImGuiCol_TitleBgActive : ImGuiCol_TitleBg),
                               w->WindowRounding, round);
    ImGui::PopClipRect();
    // We add the handles before the size button, which covers most of a collapsed palette. Where two items overlap,
    // Dear ImGui treats only the first one as hovered.
    const bool resizing = !palette.dragging && draw_resize_handles(palette, vertical, box);
    draw_size_button(palette.columns, vertical, bar);
    ImGui::PopClipRect();

    ImGui::PushClipRect(viewport_min, viewport_min + viewport_size, true); // within the window's own clip rectangle
    if (open && columns > 0)
    {
        const float gap = palette_gap(), cell = palette_cell();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap)); // for the flyouts

        // The tool buttons fill the palette across, one or two at a time, and then along it. The color wells follow.
        const int    across = columns;
        const float2 origin = float2{ImGui::GetCursorPos()} + oriented({0.f, bar_height}, vertical);
        auto         go_to  = [&](int i)
        { ImGui::SetCursorPos(origin + cell * oriented({float(i % across), float(i / across)}, vertical)); };
        for (int i = 0; i < MouseMode_COUNT; ++i)
        {
            go_to(i);
            button(i);
            if (!(*this)[i].variants().empty() && draw_flyout((*this)[i], vertical))
                select(i);
        }
        go_to((MouseMode_COUNT + across - 1) / across * across); // the start of the next free line
        draw_color_wells(colors, tonemap, across, vertical, gap);
        ImGui::PopStyleVar();

        // not over a flyout, which the same right click may just have opened
        if (ImGui::BeginPopupContextWindow(nullptr,
                                           ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverExistingPopup))
        {
            if (ImGui::MenuItem("Vertical", nullptr, palette.vertical))
                palette.vertical = true;
            if (ImGui::MenuItem("Horizontal", nullptr, !palette.vertical))
                palette.vertical = false;
            ImGui::EndPopup();
        }
    }
    ImGui::PopClipRect();

    // Dear ImGui moves the window itself during a drag, so we ask which window it moves. We test outside the open
    // block, so that we still see the drop on a frame when the window is collapsed or clipped.
    // A click alone does not undock the palette.
    if (ImGui::GetCurrentContext()->MovingWindow == ImGui::GetCurrentWindow())
        palette.dragging |= ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    else
        palette.dragging = false;
    if (palette.dragging)
    {
        const float2 center = float2{ImGui::GetWindowPos()} + 0.5f * float2{ImGui::GetWindowSize()};
        const float2 rel    = center - viewport_min;
        palette.corner      = (rel.x > 0.5f * viewport_size.x ? 1 : 0) | (rel.y > 0.5f * viewport_size.y ? 2 : 0);
    }
    else if (!resizing)
        settled_palette = palette;
    ImGui::End();
}
