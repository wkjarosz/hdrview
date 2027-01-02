//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "fwd.h"

#include "app.h"
#include "fonts.h"
#include "image.h"
#include "imgui.h"
#include "imgui_ext.h"
#include "imgui_internal.h"
#include "implot.h"
#include "implot_internal.h"
#include <hello_imgui/dpi_aware.h>

#include <string>

using namespace std;
using namespace HelloImGui;

/// The result of place_clip_warning_toggles()'s hit test, which paint_clip_warning_toggles() draws later.
struct ClipWarningToggles
{
    ImRect rect[2];
    bool   hovered[2], held[2];
};

/// Index of a group's alpha channel, or -1 if it has none. Alpha is always the group's last channel.
static int alpha_channel_index(const ChannelGroup &group)
{
    return group_has_alpha(group.type) ? group.num_channels - 1 : -1;
}

/**
    Hit-tests the two clip-warning toggles in the histogram's top corners (shadows on the left, highlights on
    the right), toggles \p warnings when one is clicked, and returns their positions for
    paint_clip_warning_toggles(). \p ui_font_size is the app's normal text size, read before the plot's
    reduced font was pushed, for the tooltips.

    Call between BeginPlot and EndPlot, before the drag tools. ImPlot hit-tests the whole plot rect with
    ImGuiButtonFlags_AllowOverlap, so later items can still take the hover. DragLineX's grab rect does not
    allow overlap and spans the full plot height, so the item submitted first gets the corner. We submit the
    toggles first, and a drag line under one can still be grabbed over the rest of its height. We draw the
    toggles after the lines, so the buttons are on top.
*/
static ClipWarningToggles place_clip_warning_toggles(bool2 &warnings, float ui_font_size)
{
    const ImVec2 plot_pos  = ImPlot::GetPlotPos();
    const ImVec2 plot_size = ImPlot::GetPlotSize();
    const float  sz        = ImTrunc(ImGui::GetFrameHeight());
    const float  pad       = EmSize(0.25f);

    static const char *ids[2]      = {"##shadow clipping", "##highlight clipping"};
    static const char *tooltips[2] = {"Toggle zebra stripes on values below the low clip bound.",
                                      "Toggle zebra stripes on values above the high clip bound."};

    // BeginPlot() already advanced the layout cursor past the whole plot, so we restore it after placing these
    // buttons by hand.
    const ImVec2       saved_cursor = ImGui::GetCursorScreenPos();
    ClipWarningToggles toggles;

    for (int e = 0; e < 2; ++e)
    {
        bool &on = e == 0 ? warnings.x : warnings.y;
        ImGui::SetCursorScreenPos(
            ImVec2{e == 0 ? plot_pos.x + pad : plot_pos.x + plot_size.x - pad - sz, plot_pos.y + pad});
        ImGui::InvisibleButton(ids[e], ImVec2{sz, sz});
        if (ImGui::IsItemClicked())
            on = !on;
        {
            // draw_histogram() pushes a reduced font for compact tick labels, so style.FontSizeBase now holds
            // the reduced size, and the caller must pass the app's normal size.
            ImGui::ScopedFont f{nullptr, ui_font_size};
            ImGui::SetItemTooltip("%s", tooltips[e]);
        }

        toggles.rect[e]    = ImRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        toggles.hovered[e] = ImGui::IsItemHovered();
        toggles.held[e]    = ImGui::IsItemActive();
    }
    ImGui::SetCursorScreenPos(saved_cursor);
    return toggles;
}

/**
    Draws the clip-warning toggles placed by place_clip_warning_toggles(): a rounded square button with an
    upward isosceles triangle, like an inverted combo box arrow button.

    The button's background shows whether that end's zebra striping is enabled (dark when off, light when on,
    lighter under the cursor). The triangle shows what is clipping now, whether or not the striping is enabled.
    \p clip_colors holds that color per end, with `w == 0` meaning no sample crosses that bound.

    Call between BeginPlot and EndPlot, after the drag tools, so the buttons cover the vertical lines.
*/
static void paint_clip_warning_toggles(const ClipWarningToggles &toggles, const bool2 &warnings,
                                       const float4 clip_colors[2])
{
    ImDrawList *draw_list = ImGui::GetWindowDrawList();

    for (int e = 0; e < 2; ++e)
    {
        const bool   on       = e == 0 ? warnings.x : warnings.y;
        const ImRect rect     = toggles.rect[e];
        const float  sz       = rect.GetWidth();
        const float  rounding = ImGui::GetStyle().FrameRounding;

        // ImGuiCol_FrameBgHovered is translucent in both themes, so drawing it over the base lightens either
        // state by one more step instead of replacing it
        draw_list->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(on ? ImGuiCol_FrameBgActive : ImGuiCol_FrameBg),
                                 rounding);
        if (toggles.hovered[e] || toggles.held[e])
            draw_list->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(ImGuiCol_FrameBgHovered), rounding);

        // apex above the center and base an equal distance below it, so the triangle is centered in the square
        const float  cx = rect.Min.x + 0.5f * sz, cy = rect.Min.y + 0.5f * sz;
        const float  hw = ImTrunc(sz * 0.28f), hh = ImTrunc(sz * 0.20f);
        const ImVec2 apex{cx, cy - hh}, base_l{cx - hw, cy + hh}, base_r{cx + hw, cy + hh};

        const ImU32 tri = clip_colors[e].w > 0.f ? ImGui::ColorConvertFloat4ToU32(clip_colors[e])
                                                 : ImGui::GetColorU32(ImGuiCol_TextDisabled);
        draw_list->AddTriangleFilled(base_r, base_l, apex, tri);
    }
}

/// The fraction of its usual alpha a display-range mark keeps while its range is out of reach.
static constexpr float unreachable_alpha = 0.5f;

/**
    Labels the two ranges the display can show, as Lightroom does, as tick labels on a second x axis along the
    top of the plot.

    Display values up to 1 are SDR. Above that, up to \p ceiling_x, is the display's current headroom, which
    grows as the display is dimmed (see HDRViewApp::display_headroom()). The caller's DragRects highlight that
    span and dim the rest; this function only adds the two labels.

    ImPlot colors every tick on an axis alike, so a label with a different color cannot be a tick. When the
    HDR band is out of reach, we therefore omit its label and return its position, and the caller draws it in
    the row and at the offset ImPlot would have used.

    We pass the labels to ImPlot as ticks instead of drawing them, so they get the same treatment as the bottom
    axis's tick labels: ImPlot reserves room for them above the plot and clips them to the widget. Text we drew
    ourselves would either cover the histogram or extend past the window border, since ImPlot's layout owns
    the space above the plot.

    The axis has no gridlines, tick marks or interaction, since a tick mark would point into the middle of a
    band as though it marked a value there. We copy its range and scale from X1, so the two axes stay aligned
    as the exposure changes and the user pans.

    Call during the plot's setup phase, after X1's limits and scale are set, since this reads X1's range. The
    labels are set up rather than drawn, so during a drag they lag the exposure by a frame, as X1's ticks do.

    \param sdr_x       Plot-space x of display values 0 and 1
    \param ceiling_x   Plot-space x of the headroom ceiling
    \param has_hdr     Whether there is any headroom to name; when false only the SDR band is labeled
    \param hdr_dimmed  Whether the HDR band is out of reach, in which case the caller draws its label
    \param x_scale     The scale X1 was just given, needed to center each label within its band
    \return            Plot-space x of the withheld HDR name, or nullopt when the caller has none to draw
*/
static optional<double> setup_display_range_axis(const Box1d &sdr_x, double ceiling_x, bool has_hdr, bool hdr_dimmed,
                                                 AxisScale x_scale)
{
    const ImPlotPlot *plot  = ImPlot::GetCurrentPlot();
    const ImPlotRange range = plot->Axes[ImAxis_X1].Range;

    // We work in the axis's warped space, in which ImPlot lays out the axis linearly, so a fraction of the
    // range is also a fraction of the plot's width.
    const double lo = axis_scale_fwd(range.Min, x_scale), hi = axis_scale_fwd(range.Max, x_scale);
    const double span = hi - lo;

    double      values[2];
    const char *labels[2];
    int         n = 0;

    // the center of a band's label, or nullopt if it does not fit
    auto name_pos = [&](double a, double b, const char *label) -> optional<double>
    {
        if (span <= 0.0)
            return {};

        // we clamp to the visible range, so a band that extends past an edge centers its label in the visible
        // part
        const double wa = ImMax(axis_scale_fwd(a, x_scale), lo), wb = ImMin(axis_scale_fwd(b, x_scale), hi);

        // We leave a band too narrow for its label unlabeled, since ImPlot draws every tick it receives, and
        // two labels that do not fit side by side would overlap. The plot rect here is one frame old, and empty
        // on the first frame, where we assume the labels fit so that the axis appears immediately.
        const float plot_w = plot->PlotRect.GetWidth();
        if (plot_w > 0.f && (float)((wb - wa) / span) * plot_w < ImGui::CalcTextSize(label).x + EmSize(0.5f))
            return {};

        // midway along the band's pixels; midway in value space would be visibly off-center on the nonlinear
        // scales
        return axis_scale_inv(0.5 * (wa + wb), x_scale);
    };

    auto add_tick = [&](optional<double> v, const char *label)
    {
        if (!v)
            return;
        values[n] = *v;
        labels[n] = label;
        ++n;
    };

    add_tick(name_pos(sdr_x.min.x, sdr_x.max.x, "SDR"), "SDR");

    optional<double> dimmed_hdr_name;
    if (has_hdr)
    {
        auto hdr_name = name_pos(sdr_x.max.x, ceiling_x, "HDR");
        if (hdr_dimmed)
            dimmed_hdr_name = hdr_name;
        else
            add_tick(hdr_name, "HDR");
    }

    // This axis labels X1 and is not independent, so it follows X1's direction and uses the side X1 leaves
    // free; X1's context menu can invert it or move it to the opposite side. Its flags persist across frames
    // (ImPlotAxis::Reset() does not change them), and we read them back here.
    //
    // It has no menu of its own: ImPlot's axis menu writes Invert and Opposite directly into the flags, with no
    // way to omit those entries, and SetupAxis reapplies only flags that changed, so a toggle there would
    // persist.
    const ImPlotAxisFlags x1_flags = plot->Axes[ImAxis_X1].Flags;
    ImPlotAxisFlags x2_flags = ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_NoTickMarks | ImPlotAxisFlags_NoMenus |
                               ImPlotAxisFlags_NoHighlight | ImPlotAxisFlags_NoSideSwitch | ImPlotAxisFlags_Lock;
    if (!(x1_flags & ImPlotAxisFlags_Opposite))
        x2_flags |= ImPlotAxisFlags_Opposite;
    if (x1_flags & ImPlotAxisFlags_Invert)
        x2_flags |= ImPlotAxisFlags_Invert;

    ImPlot::SetupAxis(ImAxis_X2, nullptr, x2_flags);
    // the custom transform also covers AxisScale_Linear, where it is the identity, so X2 needs no equivalent of
    // X1's switch
    ImPlot::SetupAxisScale(ImAxis_X2, axis_scale_fwd_xform, axis_scale_inv_xform, &hdrview()->histogram_x_scale());
    ImPlot::SetupAxisLimits(ImAxis_X2, range.Min, range.Max, ImPlotCond_Always);
    ImPlot::SetupAxisTicks(ImAxis_X2, values, n, labels);

    return dimmed_hdr_name;
}

/**
    Draws each display range's extent on the top axis as a square bracket over the band: a horizontal run on
    each side of the band's label, turning toward the axis at the band's boundary.

    ImPlot draws the labels as that axis's tick labels (see setup_display_range_axis()), after this function,
    so they appear in the gap between the bracket's two runs.

    A boundary outside the plot gets no leg, and that side's run extends to the edge, which shows that the band
    continues. Two cases fall outside. Display 0 is just outside, because the axis starts slightly above zero. We move a
    boundary that is nearly inside to the edge instead of dropping it. The headroom ceiling is far outside on the linear
    and sRGB scales, which end a fixed distance past white, so they cannot show a ceiling once the display has real
    headroom.

    Call between BeginPlot and EndPlot. This takes plot-space x and follows the axis's side and direction, so
    it respects the bottom axis's Invert and Opposite.

    \param hdr_dimmed       Whether the HDR band is out of reach, and so drawn dimmed
    \param dimmed_hdr_name  Where to draw that band's label, when setup_display_range_axis() omitted it from
                            the axis so that it can have a different color
*/
static void draw_display_range_extents(const Box1d &sdr_x, double ceiling_x, bool has_hdr, bool hdr_dimmed,
                                       optional<double> dimmed_hdr_name)
{
    const ImPlotPlot *plot = ImPlot::GetCurrentPlot();
    const ImPlotAxis &ax   = plot->Axes[ImAxis_X2];
    if (!ax.Enabled)
        return;

    ImDrawList        *draw_list = ImPlot::GetPlotDrawList();
    const ImPlotStyle &style     = ImPlot::GetStyle();
    const bool         opposite  = ax.IsOpposite();
    const float        txt_h     = ImGui::GetTextLineHeight();
    const float        x_lo = plot->PlotRect.Min.x, x_hi = plot->PlotRect.Max.x;

    // The vertical center of the row of this axis's tick labels, as in ImPlot's axis rendering: one
    // LabelPadding from the axis line, plus half a line of text. We snap it to a pixel center, so a one-pixel
    // stroke covers exactly one row; we snap every x below the same way.
    const float y_row =
        opposite ? ax.Datum1 - style.LabelPadding.y - 0.5f * txt_h : ax.Datum1 + style.LabelPadding.y + 0.5f * txt_h;
    const float y = ImFloor(y_row) + 0.5f;

    const float gap = EmSize(0.3f);
    // shorter runs look like stray marks rather than a bracket
    const float min_run = EmSize(0.5f);
    // how far outside the plot a boundary may be and still be moved to the edge; see above
    const float near_tol = 0.02f * (x_hi - x_lo);

    // A leg stops short of its boundary, so neighboring brackets at a shared boundary look separate, and short
    // of the axis line, so the bracket does not touch the plot's edge.
    const float leg_inset = 2.f;
    const float leg_end   = ax.Datum1 + (opposite ? -2.f : 2.f);

    auto boundary_px = [&](double v) { return (float)ImPlot::PlotToPixels(v, 0.0).x; };
    auto on_plot     = [&](float px) { return px >= x_lo - near_tol && px <= x_hi + near_tol; };
    auto snap        = [&](float px) { return ImFloor(ImClamp(px, x_lo, x_hi)) + 0.5f; };

    // We draw strokes as filled rects, without antialiasing, so they are crisp on whole-pixel bounds. The color
    // is semitransparent, so the run ends where the leg begins; overlapping them would darken the corner.
    auto stroke = [&](float x0, float y0, float x1, float y1, ImU32 col)
    { draw_list->AddRectFilled(ImVec2{ImMin(x0, x1), ImMin(y0, y1)}, ImVec2{ImMax(x0, x1), ImMax(y0, y1)}, col); };

    // One side of a bracket: the run from the label, and the leg turning toward the axis line at its end.
    // \p dir is +1 for the right side. Without a leg, the run extends to the boundary and off the plot.
    auto side = [&](float from, float edge, bool leg, float dir, ImU32 col)
    {
        const float x = edge - dir * leg_inset;
        stroke(from, y - 0.5f, leg ? x - dir * 0.5f : edge, y + 0.5f, col);
        if (leg)
            // the leg spans the run's whole row, since starting at y - 0.5 would be one row short when the axis
            // is below the plot and the leg goes up, leaving a gap at the corner
            stroke(x - 0.5f, ImMin(y - 0.5f, leg_end), x + 0.5f, ImMax(y + 0.5f, leg_end), col);
    };

    auto bracket = [&](double va, double vb, const char *name, ImU32 col)
    {
        const float pa = boundary_px(va), pb = boundary_px(vb);
        const float a = snap(pa), b = snap(pb);
        const float w = ImGui::CalcTextSize(name).x;
        if (b - a < w + 2.f * (gap + min_run + leg_inset))
            return;

        // We place both runs at the same offset from one center, so the two gaps around the label are equal.
        // The center is the midpoint of the unsnapped boundaries, where ImPlot centers the label: it puts the
        // tick at the middle of the band in the axis's warped space, which maps to pixels linearly.
        const float center = IM_ROUND(0.5f * (ImClamp(pa, x_lo, x_hi) + ImClamp(pb, x_lo, x_hi)));
        const float reach  = IM_ROUND(0.5f * w + gap);
        side(center - reach, a, on_plot(pa), -1.f, col);
        side(center + reach, b, on_plot(pb), +1.f, col);
    };

    const ImU32 dim_col = ImGui::GetColorU32(ax.ColorTxt, unreachable_alpha);

    bracket(sdr_x.min.x, sdr_x.max.x, "SDR", ax.ColorTxt);
    if (has_hdr)
        bracket(sdr_x.max.x, ceiling_x, "HDR", hdr_dimmed ? dim_col : ax.ColorTxt);

    // The label we omitted from ImPlot, placed where ImPlot would put it: centered on its tick, one
    // LabelPadding from the axis line, in the row whose center the runs above follow.
    if (dimmed_hdr_name)
    {
        const float tx = (float)ImPlot::PlotToPixels(*dimmed_hdr_name, 0.0).x - 0.5f * ImGui::CalcTextSize("HDR").x;
        draw_list->AddText(ImVec2{tx, y_row - 0.5f * txt_h}, dim_col, "HDR");
    }
}

/**
    Draws the vertical line at the display's current peak.

    The line is only as accurate as the peak the display reports. On Wayland that is the compositor's
    setting: KDE writes a maxPeakBrightnessOverride from its HDR calibration wizard, and a careless calibration
    can place the peak several times higher than the panel reaches. The reported values cannot distinguish that
    from a correct peak, so when the line is far from where values visibly clip, the likely cause is the
    display's configuration.

    Call between BeginPlot and EndPlot. This takes plot-space x, so it follows the exposure and works on all
    three x-axis scales.
*/
static void draw_display_ceiling_line(double ceiling_x, bool dimmed)
{
    // raw ImDrawList calls are not clipped to the data rectangle, as for the additive fill below and the CIE
    // diagram in image-colorspace-gui.cpp
    ImPlot::PushPlotClipRect();
    const ImVec2 plot_pos  = ImPlot::GetPlotPos();
    const ImVec2 plot_size = ImPlot::GetPlotSize();
    const float  x         = ImPlot::PlotToPixels(ceiling_x, 0.0).x;
    ImPlot::GetPlotDrawList()->AddLine(ImVec2{x, plot_pos.y}, ImVec2{x, plot_pos.y + plot_size.y},
                                       ImGui::GetColorU32(ImGuiCol_Text, dimmed ? 0.5f * unreachable_alpha : 0.5f));
    ImPlot::PopPlotClipRect();
}

/**
    Draws the drag-to-resize grip below the histogram, modeled on a PE table's column-resize divider: ImGui's
    TableUpdateBorders()/TableGetColumnBorderCol() rotated 90 degrees, with its 4px hit band, delayed hover
    feedback, Separator colors, and double-click to restore.
*/
static void draw_histogram_resize_grip()
{
    float &height = hdrview()->histogram_height();

    const float hit_half = ImTrunc(4.f * ImGui::GetCurrentContext()->CurrentDpiScale);
    const bool  pressed =
        ImGui::InvisibleButton("##histogram_resize", ImVec2{-FLT_MIN, 2.f * hit_half},
                               ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_PressedOnDoubleClick);
    const ImRect rect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};

    const bool hovered = ImGui::IsItemHovered();
    bool       held    = ImGui::IsItemActive();
    if (pressed && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        height = HDRViewApp::default_histogram_height;
        ImGui::ClearActiveID();
        held = false;
    }
    if (held)
        height = ImClamp(height + ImGui::GetIO().MouseDelta.y / EmSize(1.f), 6.f, 40.f);

    // Hover feedback appears after a short delay, as for a table's resize borders, so moving the mouse past the
    // grip does not flash the resize cursor.
    if ((hovered && ImGui::GetCurrentContext()->HoveredIdTimer > 0.06f) || held)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);

    // At rest we draw a short centered stub; hovering or dragging extends it to the full width, as
    // NoBordersInBodyUntilResize shows a table's column border only during interaction.
    const float y     = ImTrunc((rect.Min.y + rect.Max.y) * 0.5f);
    const float inset = (hovered || held) ? 0.f : 0.5f * (rect.GetWidth() - EmSize(3.f));
    ImGui::GetWindowDrawList()->AddLine(ImVec2{rect.Min.x + inset, y}, ImVec2{rect.Max.x - inset, y},
                                        ImGui::GetColorU32(held      ? ImGuiCol_SeparatorActive
                                                           : hovered ? ImGuiCol_SeparatorHovered
                                                                     : ImGuiCol_TableBorderStrong));
}

void Image::draw_histogram()
{
    static ImPlotCond plot_cond = ImPlotCond_Always;
    ImGui::SeparatorText("Histogram");

    // the width of a scale button; the five of them fill the row beside the labels and the last button
    const ImGuiStyle &style   = ImGui::GetStyle();
    const float       labels  = ImGui::CalcTextSize("Y:").x + ImGui::CalcTextSize("X:").x;
    const float       spacing = 2.f * (style.ItemInnerSpacing.x + style.ItemSpacing.x);
    const float       button_width =
        std::max(ImGui::GetFontSize() + 2.f * style.FramePadding.x,
                 (ImGui::GetContentRegionAvail().x - labels - spacing - ImGui::IconButtonSize().x) / 5.f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Y:");
    ImGui::SameLine(0.f, style.ItemInnerSpacing.x);
    ImGui::ChoiceButtons("##Y-axis type", hdrview()->histogram_y_scale(),
                         {{"##Linear", "Linear: make the Y axis proportional to the number of pixels.", true,
                           ImGui::PlotIcon([](float x) { return x; })},
                          {"##Log", "Log: use the logarithm of the number of pixels for the Y axis.", true,
                           ImGui::PlotIcon([](float x) { return 0.5f * std::log10(1.f + 99.f * x); })}},
                         2.f * button_width);
    ImGui::SameLine();

    // We plot the scales from 0 to 1, but asinh from -1, since it also covers negative values.
    const auto x_icon = [](AxisScale scale, double lo)
    {
        return ImGui::PlotIcon(
            [scale, lo](float x)
            {
                const double bottom = axis_scale_fwd(lo, scale), top = axis_scale_fwd(1.0, scale);
                return float((axis_scale_fwd(lo + (1.0 - lo) * x, scale) - bottom) / (top - bottom));
            });
    };
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("X:");
    ImGui::SameLine(0.f, style.ItemInnerSpacing.x);
    ImGui::ChoiceButtons(
        "##X-axis type", hdrview()->histogram_x_scale(),
        {{"##Linear", "Linear: make the X axis proportional to the pixel value.", true, x_icon(AxisScale_Linear, 0.0)},
         {"##sRGB", "sRGB: encode the pixel value with the sRGB transfer function for the X axis.", true,
          x_icon(AxisScale_SRGB, 0.0)},
         {"##Asinh",
          "Asinh: use a nearly logarithmic X axis that is smooth through zero to negative "
          "values. This is useful for HDR images.",
          true, x_icon(AxisScale_Asinh, -1.0)}},
        3.f * button_width);
    ImGui::SameLine();

    if (ImGui::IconButton(plot_cond == ImPlotCond_Always ? ICON_MY_FIT_AXES : ICON_MY_MANUAL_AXES))
        plot_cond = (plot_cond == ImPlotCond_Always) ? ImPlotCond_Once : ImPlotCond_Always;
    ImGui::Tooltip((plot_cond == ImPlotCond_Always) ? "Click to allow manually panning/zooming in histogram"
                                                    : "Click to auto-fit histogram axes based on the exposure.");

    auto        hovered_pixel = int2{hdrview()->pixel_at_app_pos(ImGui::GetIO().MousePos)};
    float4      color32       = raw_pixel(hovered_pixel);
    auto       &group         = groups[selected_group];
    PixelStats *stats[4]      = {nullptr, nullptr, nullptr, nullptr};
    string      names[4];
    auto        colors = group.colors();

    // each PixelStats holds one histogram per AxisScale; we select the one for the current x axis
    const AxisScale x_scale = hdrview()->histogram_x_scale();

    float2 x_limits = {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
    float2 y_limits = x_limits;
    for (int c = 0; c < std::min(4, group.num_channels); ++c)
    {
        auto &channel = channels[group.channels[c]];
        channel.update_stats(c, hdrview()->current_image(), hdrview()->reference_image());
        stats[c]    = channel.get_stats();
        y_limits[0] = std::min(y_limits[0], stats[c]->hist_y_limits[x_scale][0]);
        y_limits[1] = std::max(y_limits[1], stats[c]->hist_y_limits[x_scale][1]);
        auto xl     = stats[c]->x_limits(hdrview()->exposure_live(), x_scale, hdrview()->display_headroom());
        x_limits[0] = std::min(x_limits[0], xl[0]);
        x_limits[1] = std::max(x_limits[1], xl[1]);
        names[c]    = Channel::tail(channel.name);
    }

    ImPlot::GetStyle().PlotMinSize = {100, 100};

    // PushFont() overwrites style.FontSizeBase with the pushed size (see UpdateCurrentFontSize), so we read the
    // app's normal size here, before pushing the plot's reduced font below.
    const float ui_font_size = ImGui::GetStyle().FontSizeBase;

    // Display values map to plot space through the current exposure and offset. We need this to set up the
    // SDR/HDR axis during the plot's setup phase, and to place the drag handles once the plot is open.
    auto display_to_plot = [](double d)
    { return (d - hdrview()->offset_live()) * pow(2.f, -hdrview()->exposure_live()); };

    ImGui::PushFont(hdrview()->font("sans regular"), ui_font_size * 10.f / 14.f);
    ImPlot::PushStyleVar(ImPlotStyleVar_AnnotationPadding, ImVec2{2.0, 0.0});
    // float4 plot_bg{0.35f, 0.35f, 0.35f, 1.f};
    // ImGui::PushStyleColor(ImGuiCol_WindowBg, plot_bg);
    if (ImPlot::BeginPlot("##Histogram", ImVec2(-1, EmSize(hdrview()->histogram_height()))))
    {
        ImPlot::GetInputMap().ZoomRate = 0.03f;
        ImPlot::SetupAxis(ImAxis_Y1, nullptr, ImPlotAxisFlags_NoTickLabels);
        ImPlot::SetupAxisScale(ImAxis_Y1, hdrview()->histogram_y_scale() == AxisScale_Linear ? ImPlotScale_Linear
                                                                                             : ImPlotScale_SymLog);

        if (x_limits[0] == 0)
            x_limits[0] = 1e-14f;

        ImPlot::SetupAxisLimitsConstraints(ImAxis_Y1, 0, INFINITY);
        ImPlot::SetupAxesLimits(x_limits[0], x_limits[1], y_limits[0], y_limits[1], plot_cond);

        ImPlot::SetupMouseText(ImPlotLocation_SouthEast, ImPlotMouseTextFlags_NoFormat);
        // ImPlot applies these only when they differ from last frame's, so this positions the legend once and
        // the user can still move it through the legend's right-click menu. Without these flags, a hovered entry
        // would color its axes, which, with the tick-label axis as a second x axis, colors the whole bottom
        // axis.
        ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_NoHighlightAxis);
        switch (hdrview()->histogram_x_scale())
        {
        case AxisScale_Linear: ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Linear); break;
        case AxisScale_SRGB:
        {
            ImPlot::SetupAxisScale(ImAxis_X1, axis_scale_fwd_xform, axis_scale_inv_xform,
                                   &hdrview()->histogram_x_scale());
            break;
        }
        case AxisScale_Asinh:
        case AxisScale_SymLog:
        {
            ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_SymLog);
            // ImPlot::SetupAxisLimitsConstraints(ImAxis_X1, -INFINITY, INFINITY);
            ImPlot::SetupAxisScale(ImAxis_X1, axis_scale_fwd_xform, axis_scale_inv_xform,
                                   &hdrview()->histogram_x_scale());
            break;
        }
        }

        // "Clamp to LDR" caps the output at display white, so the highlighted region ends there, and we dim
        // the marks for the range beyond it: the HDR label and bracket, and the peak line and its tag.
        const bool hdr_dimmed = hdrview()->clamp_to_LDR();
        // set during the plot's setup phase and drawn once it is open; see setup_display_range_axis()
        optional<double> dimmed_hdr_name;
        {
            // 0 means the display did not report its peak, which differs from having no peak
            const float headroom = hdrview()->display_headroom();
            const bool  has_hdr  = headroom > 1.f;
            dimmed_hdr_name =
                setup_display_range_axis(Box1d{display_to_plot(0.0), display_to_plot(1.0)},
                                         display_to_plot(has_hdr ? headroom : 1.0), has_hdr, hdr_dimmed, x_scale);
        }

        //
        // now do the actual plotting
        //

        {
            // ImPlot and Dear ImGui composite only with straight-alpha "over", so overlapping translucent fills
            // cannot blend additively (red+green should look yellow, red+green+blue white). We therefore
            // rasterize the fill here, one screen pixel column at a time: we sample every channel's histogram
            // height at that column, sum the colors of the channels that reach each height band, and pass
            // ImGui one blended rectangle per band, which leaves a single "over" operation.
            const int   n_channels = std::min(4, group.num_channels);
            const float fill_alpha = 0.75f;
            ImVec2      plot_pos   = ImPlot::GetPlotPos();
            ImVec2      plot_size  = ImPlot::GetPlotSize();
            int         px0        = (int)std::floor(plot_pos.x);
            int         px1        = (int)std::ceil(plot_pos.x + plot_size.x);
            ImDrawList *draw_list  = ImPlot::GetPlotDrawList();

            // The histogram is piecewise constant (one count per bin), so a screen column shows the tallest bin
            // it covers. Taking the maximum ensures that a bin narrower than a pixel is not skipped, so any
            // remaining gap is a range of values the source cannot encode. We map the column's edges through
            // value_to_bin(), since the plot's x range follows the exposure while the binned range follows the
            // data.
            auto column_height = [x_scale](const PixelStats *s, double xa, double xb) -> float
            {
                int i0 = s->value_to_bin(std::min(xa, xb), x_scale);
                int i1 = s->value_to_bin(std::max(xa, xb), x_scale);
                if (i1 < 0 || i0 >= s->num_bins)
                    return 0.f;

                float h = 0.f;
                for (int i = std::max(i0, 0); i <= std::min(i1, s->num_bins - 1); ++i)
                    h = std::max(h, s->hist_ys[x_scale][i]);
                return h;
            };

            // raw ImDrawList calls, unlike ImPlot's Plot* items, are not clipped to the plot's data rectangle,
            // so we clip them explicitly
            ImPlot::PushPlotClipRect();

            // This fill is not an ImPlot item, so the legend cannot show or hide it. We follow each channel's
            // outline item, which PlotStairs below registers under the same label, so a channel hidden through
            // the legend is also omitted from the fill; we treat a channel not yet registered as shown.
            std::array<bool, 4> shown{true, true, true, true};
            for (int c = 0; c < n_channels; ++c)
            {
                auto *item = ImPlot::GetItem(names[c].c_str());
                shown[c]   = !item || item->Show;
            }

            std::array<int, 4>   order;
            std::array<float, 4> heights;
            for (int px = px0; px < px1; ++px)
            {
                double xa = ImPlot::PixelsToPlot(ImVec2((float)px, plot_pos.y)).x;
                double xb = ImPlot::PixelsToPlot(ImVec2((float)px + 1.f, plot_pos.y)).x;
                double x  = 0.5 * (xa + xb);

                for (int c = 0; c < n_channels; ++c)
                {
                    heights[c] = shown[c] ? std::max(0.f, column_height(stats[c], xa, xb)) : 0.f;
                    order[c]   = c;
                }
                // insertion sort of at most four elements, once per pixel column
                for (int i = 1; i < n_channels; ++i)
                    for (int j = i; j > 0 && heights[order[j]] < heights[order[j - 1]]; --j)
                        std::swap(order[j], order[j - 1]);

                // we sweep bands from the baseline upward; the channels active in a band are those whose
                // height reaches it, and we sum their colors
                float prev_h = 0.f;
                for (int k = 0; k < n_channels; ++k)
                {
                    float h = heights[order[k]];
                    if (h <= prev_h)
                        continue;

                    float3 col{0.f};
                    for (int j = k; j < n_channels; ++j) col += colors[order[j]].xyz();
                    col = clamp(col, 0.f, 1.f);

                    ImVec2 py0 = ImPlot::PlotToPixels(x, prev_h);
                    ImVec2 py1 = ImPlot::PlotToPixels(x, h);
                    draw_list->AddRectFilled(ImVec2((float)px, std::min(py0.y, py1.y)),
                                             ImVec2((float)px + 1.f, std::max(py0.y, py1.y)),
                                             ImGui::GetColorU32(float4{col, fill_alpha}));

                    prev_h = h;
                }
            }

            ImPlot::PopPlotClipRect();
        }
        for (int c = 0; c < std::min(4, group.num_channels); ++c)
        {
            // PlotStairs holds each x[i]'s y-value constant across [x[i], x[i+1)), so hist_xs (each bin's left
            // edge) aligns the steps with the bin boundaries. The stairs are invisible (ImPlot skips lines at
            // zero alpha), and the visible curve is the additive fill above, but the item provides the legend
            // entry whose Show flag controls that fill.
            ImPlotSpec spec;
            spec.LineColor = float4{colors[c].xyz(), 0.25f};
            spec.FillColor = float4{0.f};
            ImPlot::PlotStairs(names[c].c_str(), stats[c]->hist_xs[x_scale].data(), stats[c]->hist_ys[x_scale].data(),
                               stats[c]->num_bins, spec);

            // We register the same label again, opaque, to recolor its legend swatch: PlotDummy uses the first
            // non-auto color in its spec as the legend icon color, and ImPlot renders the legend only in
            // EndPlot, so this item without geometry determines the color.
            ImPlotSpec legend_spec;
            legend_spec.LineColor = float4{colors[c].xyz(), 1.f};
            ImPlot::PlotDummy(names[c].c_str(), legend_spec);
        }

        if (contains(hovered_pixel) && hdrview()->mouse_over_viewport())
        {
            for (int c = 0; c < std::min(4, group.num_channels); ++c)
            {
                ImPlotSpec spec;
                spec.LineColor  = float4{colors[c].xyz(), 1.0f};
                spec.FillColor  = float4{0.f};
                spec.Marker     = ImPlotMarker_Circle;
                spec.MarkerSize = 2.f;
                ImPlot::PlotStems(fmt::format("##hover_{}", c).c_str(), &color32[c],
                                  &stats[c]->bin_y(stats[c]->value_to_bin(color32[c], x_scale), x_scale), 1, 0, spec);

                ImPlot::TagX(color32[c], float4{colors[c].xyz(), 1.0f}, "%s", "");
            }
        }

        auto &warnings = hdrview()->clip_warnings();
        auto  toggles  = place_clip_warning_toggles(warnings, ui_font_size);

        Box1d xrange{-hdrview()->offset_live() * pow(2.f, -hdrview()->exposure_live()),
                     (1.0 - hdrview()->offset_live()) * pow(2.f, -hdrview()->exposure_live())};

        // 0 means the display did not report its peak, which differs from having no peak; in that case we dim
        // above display 1
        const float headroom  = hdrview()->display_headroom();
        const bool  has_hdr   = headroom > 1.f;
        double      ceiling_x = has_hdr ? display_to_plot(headroom) : xrange.max.x;
        // non-const, since DragRect takes a mutable pointer, although with NoInputs it does not write to it
        double dim_from_x = hdr_dimmed ? xrange.max.x : ceiling_x;

        auto plt_range = ImPlot::GetPlotLimits(ImAxis_X1);
        ImPlot::DragRect(0, &plt_range.X.Min, &plt_range.Y.Min, &xrange.min.x, &plt_range.Y.Max,
                         ImVec4(0.0, 0.0, 0.0, 1.5), ImPlotDragToolFlags_NoInputs | ImPlotDragToolFlags_NoFit);
        // We dim from the display's peak, not from white: the display can show the headroom between the two,
        // so it stays highlighted unless clamping puts it out of reach.
        ImPlot::DragRect(0, &dim_from_x, &plt_range.Y.Min, &plt_range.X.Max, &plt_range.Y.Max,
                         ImVec4(0.0, 0.0, 0.0, 1.5), ImPlotDragToolFlags_NoInputs | ImPlotDragToolFlags_NoFit);

        // Displayed values (d) are related to stored values (p) via the exposure and offset:
        // d = p * (2 ^ e) + o;
        // White is d = 1, and black is d = 0.
        // When dragging the white and black point handles we solve the 2x2 linear system for e and o
        bool2 released{false, false};
        if (ImGui::PlotDragLineX(0, &xrange.min.x, ImVec4(0, 0, 0, 1), 2,
                                 ImPlotDragToolFlags_NoFit | ImPlotDragToolFlags_Delayed, &released.x))
        {
            float range                = max((float)xrange.size().x, 1e-10f);
            hdrview()->exposure_live() = -log2((float)range);
            // if invalid, drag white handle with black handle
            hdrview()->offset_live() = -(float)xrange.min.x / range;
        }
        if (ImGui::PlotDragLineX(1, &xrange.max.x, ImVec4(1, 1, 1, 1), 2,
                                 ImPlotDragToolFlags_NoFit | ImPlotDragToolFlags_Delayed, &released.y))
        {
            float range                = max((float)xrange.size().x, 1e-10f);
            hdrview()->exposure_live() = -log2((float)range);
            // if invalid, drag black handle with white handle
            hdrview()->offset_live() = -((float)xrange.max.x - range) / range;
        }
        if (la::any(released))
            hdrview()->exposure() = hdrview()->exposure_live();

        xrange = Box1d{-hdrview()->offset_live() * pow(2.f, -hdrview()->exposure_live()),
                       (1.0 - hdrview()->offset_live()) * pow(2.f, -hdrview()->exposure_live())};

        ImPlot::TagX(xrange.min.x, ImVec4(0, 0, 0, 1), "0");
        ImPlot::TagX(xrange.max.x, ImVec4(1, 1, 1, 1), "1");

        // we recompute this from the exposure the drags just set, so the peak line follows the handles in the
        // same frame instead of one frame later
        if (has_hdr)
        {
            ceiling_x = display_to_plot(headroom);
            draw_display_ceiling_line(ceiling_x, hdr_dimmed);
            // Gray rather than white: the display reports this value, the user does not set it, so it should
            // not look like a third handle beside the black and white points.
            ImPlot::TagX(ceiling_x, ImVec4(0.6f, 0.6f, 0.6f, hdr_dimmed ? unreachable_alpha : 1.f), "%.3gx", headroom);
        }
        draw_display_range_extents(xrange, ceiling_x, has_hdr, hdr_dimmed, dimmed_hdr_name);

        // The shader compares clip_range against display values (d = p * gain + offset), so we map it into plot
        // space, which holds stored values p, as for the black and white points above.
        auto gain       = pow(2.f, hdrview()->exposure_live());
        auto offset     = hdrview()->offset_live();
        auto clip_range = double2((hdrview()->clip_range() - offset) / gain);
        if (warnings.x)
        {
            if (ImGui::PlotDragLineX(2, &clip_range.x, ImVec4(0, 0, 0, 1), 1, ImPlotDragToolFlags_Delayed))
                hdrview()->clip_range().x = (float)clip_range.x * gain + offset;
            ImPlot::TagX(clip_range.x, ImVec4(0, 0, 0, 1), "clip");
        }
        if (warnings.y)
        {
            if (ImGui::PlotDragLineX(3, &clip_range.y, ImVec4(1, 1, 1, 1), 1, ImPlotDragToolFlags_Delayed))
                hdrview()->clip_range().y = (float)clip_range.y * gain + offset;
            ImPlot::TagX(clip_range.y, ImVec4(1, 1, 1, 1), "clip");
        }

        // We color each triangle by the channels that cross its bound, summing their colors as the histogram
        // fill does: red plus blue gives magenta, all three give white. We ignore alpha, as the shader tests
        // only rgb. Both bounds are already in plot space, and we compare them with the extremes that include
        // infinities and markers, which the viewport also stripes.
        float4 clip_colors[2] = {float4{0.f}, float4{0.f}};
        for (int e = 0; e < 2; ++e)
        {
            float3 col{0.f};
            for (int c = 0; c < std::min(4, group.num_channels); ++c)
            {
                if (c == alpha_channel_index(group) || !stats[c])
                    continue;
                if (e == 0 ? stats[c]->summary.extreme_minimum < clip_range.x
                           : stats[c]->summary.extreme_maximum > clip_range.y)
                    col += colors[c].xyz();
            }
            if (col != float3{0.f})
                clip_colors[e] = float4{la::min(col, float3{1.f}), 1.f};
        }

        paint_clip_warning_toggles(toggles, warnings, clip_colors);

        ImPlot::EndPlot();
    }

    draw_histogram_resize_grip();
    // ImGui::PopStyleColor();
    ImPlot::PopStyleVar();
    ImGui::PopFont();
}
