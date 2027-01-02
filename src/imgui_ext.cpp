#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui_ext.h"
#include "box.h"
#include "colorspace.h"
#include "common.h"
#include "fonts.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "spdlog/pattern_formatter.h"
#include <hello_imgui/dpi_aware.h>
#include <implot.h>

#include "app.h"

#include <array>

using namespace std;

namespace
{
enum : ImU32
{
    white       = IM_COL32(0xff, 0xff, 0xff, 0xff),
    black       = IM_COL32(0x00, 0x00, 0x00, 0xff),
    red         = IM_COL32(0xff, 0x00, 0x00, 0xff),
    darkRed     = IM_COL32(0x80, 0x00, 0x00, 0xff),
    green       = IM_COL32(0x00, 0xff, 0x00, 0xff),
    darkGreen   = IM_COL32(0x00, 0x80, 0x00, 0xff),
    blue        = IM_COL32(0x00, 0x00, 0xff, 0xff),
    darkBlue    = IM_COL32(0x00, 0x00, 0x80, 0xff),
    cyan        = IM_COL32(0x00, 0xff, 0xff, 0xff),
    darkCyan    = IM_COL32(0x00, 0x80, 0x80, 0xff),
    magenta     = IM_COL32(0xff, 0x00, 0xff, 0xff),
    darkMagenta = IM_COL32(0x80, 0x00, 0x80, 0xff),
    yellow      = IM_COL32(0xff, 0xff, 0x00, 0xff),
    darkYellow  = IM_COL32(0x80, 0x80, 0x00, 0xff),
    gray        = IM_COL32(0xa0, 0xa0, 0xa4, 0xff),
    darkGray    = IM_COL32(0x80, 0x80, 0x80, 0xff),
    lightGray   = IM_COL32(0xc0, 0xc0, 0xc0, 0xff),
};

static const std::string s_level_icons[] = {
    ICON_MY_LOG_LEVEL_TRACE, ICON_MY_LOG_LEVEL_DEBUG,    ICON_MY_LOG_LEVEL_INFO, ICON_MY_LOG_LEVEL_WARN,
    ICON_MY_LOG_LEVEL_ERROR, ICON_MY_LOG_LEVEL_CRITICAL, ICON_MY_LOG_LEVEL_OFF};

class level_icon_formatter_flag : public spdlog::custom_flag_formatter
{
public:
    void format(const spdlog::details::log_msg &msg, const std::tm &, spdlog::memory_buf_t &dest) override
    {
        std::string some_txt = s_level_icons[msg.level];
        dest.append(some_txt.data(), some_txt.data() + some_txt.size());
    }

    std::unique_ptr<custom_flag_formatter> clone() const override
    {
        return spdlog::details::make_unique<level_icon_formatter_flag>();
    }
};

} // namespace

namespace ImGui
{

SpdLogWindow &GlobalSpdLogWindow()
{
    static ImGui::SpdLogWindow s_log{1024};
    return s_log;
}

const char *LogLevelIcon(spdlog::level::level_enum level) { return s_level_icons[int(level)].c_str(); }

SpdLogWindow::SpdLogWindow(int max_items) :
    m_filter_sink(make_shared<spdlog::sinks::dup_filter_sink_mt>(std::chrono::seconds(5))),
    m_ringbuffer_sink(make_shared<spdlog::sinks::ringbuffer_color_sink_mt>(max_items)),
    m_level_colors({white, cyan, green, yellow, red, magenta, gray})
{
    m_filter_sink->add_sink(m_ringbuffer_sink);
}

void SpdLogWindow::set_pattern(const string &pattern)
{
    // add support for custom level icon flag to formatter
    auto formatter = std::make_unique<spdlog::pattern_formatter>();
    formatter->add_flag<level_icon_formatter_flag>('*').set_pattern(pattern);
    m_filter_sink->set_formatter(std::move(formatter));
}

void SpdLogWindow::draw(ImFont *console_font, float size)
{
    // We consider the log seen when its window is focused, not merely visible (e.g. an inactive docked tab), so
    // focus clears the status-bar badge.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        mark_log_seen();

    static const spdlog::string_view_t level_names[] = SPDLOG_LEVEL_NAMES;

    auto         current_level = m_ringbuffer_sink->level();
    const ImVec2 button_size   = IconButtonSize();
    bool         filter_active = m_filter.IsActive(); // save here to avoid flicker

    // the buttons after the filter are closer to each other than to it, as parts of one control
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    SetNextFilterWidth(ImGui::GetStyle().ItemSpacing.x + 3.f * gap + 5.f * button_size.x -
                       ImGui::GetStyle().FrameBorderSize); // the wrap switch has two buttons
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InputTextWithHint(
            "##log filter",
            ICON_MY_FILTER
            "Filter (format: [include|-exclude][,...]; e.g. \"include_this,-but_not_this,also_include_this\")",
            m_filter.InputBuf, IM_ARRAYSIZE(m_filter.InputBuf)))
        m_filter.Build();
    if (filter_active)
    {
        ImGui::SameLine(0.f, 0.f);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - button_size.x);
        if (ImGui::IconButton(ICON_MY_DELETE))
            m_filter.Clear();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, get_level_color(current_level));
    if (ImGui::BeginComboButton("##Log level", s_level_icons[int(current_level)].data()))
    {
        for (int i = 0; i < spdlog::level::n_levels; ++i)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, i < int(current_level)
                                                     ? ImGui::GetColorU32(ImGuiCol_TextDisabled)
                                                     : get_level_color(spdlog::level::level_enum(i), ImGuiCol_PopupBg));
            if (ImGui::Selectable(
                    (ICON_MY_GREATER_EQUAL + std::to_string(i) + ": " + s_level_icons[i] + " " + level_names[i].data())
                        .c_str(),
                    current_level == i))
            {
                SetLogVerbosity(spdlog::level::level_enum(i));
                spdlog::info("Setting verbosity threshold to level {:d}.", i);
            }
            ImGui::PopStyleColor();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleColor();
    ImGui::Tooltip("Click to choose the verbosity level.");
    ImGui::SameLine(0.f, gap);
    if (ImGui::IconButton(ICON_MY_TRASH_CAN))
        m_ringbuffer_sink->clear_messages();
    ImGui::Tooltip("Clear all messages.");
    ImGui::SameLine(0.f, gap);
    ImGui::IconButton(ICON_MY_LOCK, &m_auto_scroll);
    ImGui::Tooltip(m_auto_scroll ? "Turn auto scrolling off." : "Turn auto scrolling on.");
    ImGui::SameLine(0.f, gap);
    ImGui::IconSwitch("##Wrap", m_wrap_text, {ICON_MY_TEXT_WRAP_OFF, ICON_MY_TEXT_WRAP_ON},
                      {"Show each message on one line.", "Wrap long messages."});

    auto window_flags = m_wrap_text
                            ? ImGuiWindowFlags_AlwaysVerticalScrollbar
                            : ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar;

    ImGui::BeginChild("##spdlog window", ImVec2(0.f, 0.f), ImGuiChildFlags_FrameStyle, window_flags);
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 1.0f));
        auto default_font = ImGui::GetFont();
        ImGui::PushFont(console_font, size);

        int  item_num           = 0;
        bool did_copy           = false;
        bool scrolled_to_target = false;
        m_ringbuffer_sink->iterate(
            [this, &item_num, &did_copy, &scrolled_to_target,
             default_font](const typename spdlog::sinks::ringbuffer_color_sink_mt::LogItem &msg) -> bool
            {
                ++item_num;
                bool is_scroll_target = m_scroll_to_seq && msg.seq == *m_scroll_to_seq;
                if (!m_ringbuffer_sink->should_log(msg.level) ||
                    !m_filter.PassFilter(msg.message.c_str(), msg.message.c_str() + msg.message.size()))
                {
                    // the requested item exists but is filtered out, so we drop the request instead of
                    // waiting for a match that cannot appear
                    if (is_scroll_target)
                        m_scroll_to_seq.reset();
                    return true;
                }

                bool invalid_color_range = msg.color_range_end <= msg.color_range_start ||
                                           std::min(msg.color_range_start, msg.color_range_end) >= msg.message.length();

                // compute the size of the selectable, and draw it
                ImVec2 selectable_size{0.f, 0.f};
                {
                    float prefix_width =
                        ImGui::CalcTextSize(msg.message.c_str(), msg.message.c_str() + msg.color_range_end).x;
                    selectable_size.y =
                        ImGui::CalcTextSize(msg.message.c_str() + (invalid_color_range ? 0 : msg.color_range_end),
                                            nullptr, false,
                                            m_wrap_text ? (ImGui::GetContentRegionAvail().x - prefix_width) : -1.f)
                            .y;
                    selectable_size.x = ImGui::GetContentRegionAvail().x + (m_wrap_text ? 0 : ImGui::GetScrollMaxX());
                }

                ImGui::PushID(item_num);
                if (ImGui::Selectable("##log item selectable", false, ImGuiSelectableFlags_AllowOverlap,
                                      selectable_size))
                {
                    did_copy = true;
                    ImGui::SetClipboardText(msg.message.c_str() + (invalid_color_range ? 0 : msg.color_range_end));
                }
                ImGui::PopID();
                ImGui::PushFont(default_font, 0.f);
                ImGui::SetItemTooltip("Click to copy to clipboard");
                ImGui::PopFont();
                ImGui::SameLine(ImGui::GetStyle().ItemInnerSpacing.x);

                // if color range not specified or not valid, just draw all the text with default color
                if (invalid_color_range)
                {
                    if (m_wrap_text)
                        ImGui::TextWrapped("%s", msg.message.c_str());
                    else
                        ImGui::TextUnformatted(msg.message.c_str());
                }
                else
                {
                    // insert the text before the color range
                    ImGui::TextUnformatted(msg.message.c_str(), msg.message.c_str() + msg.color_range_start);
                    ImGui::SameLine(0.f, 0.f);

                    // insert the colorized text
                    ImGui::PushStyleColor(ImGuiCol_Text, get_level_color(msg.level));
                    ImGui::TextUnformatted(msg.message.c_str() + msg.color_range_start,
                                           msg.message.c_str() + msg.color_range_end);
                    ImGui::SameLine(0.f, 0.f);
                    ImGui::PopStyleColor();

                    // insert the text after the color range with default format
                    if (m_wrap_text)
                        ImGui::TextWrapped("%s", msg.message.substr(msg.color_range_end).c_str());
                    else
                        ImGui::TextUnformatted(msg.message.c_str() + msg.color_range_end);
                }

                if (is_scroll_target)
                {
                    ImGui::SetScrollHereY(0.5f);
                    m_scroll_to_seq.reset();
                    scrolled_to_target = true;
                }

                return true;
            });

        if (did_copy)
            spdlog::trace("Copied a log item to clipboard"); // the log sink is locked during the iterate loop above, so
                                                             // this needs to happen outside

        // ImGui::PopStyleColor();

        // we consume has_new_items() every frame so that it does not report a stale batch once autoscroll
        // resumes, but ignore it in a frame where we scrolled to an explicit target above
        bool has_new = m_ringbuffer_sink->has_new_items();
        if (!scrolled_to_target && has_new && m_auto_scroll)
            ImGui::SetScrollHereY(1.f);

        ImGui::PopFont();
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    IgnoreContentWidth();
}

void SpdLogWindow::clear() { m_ringbuffer_sink->clear_messages(); }

void SpdLogWindow::set_level(spdlog::level::level_enum level)
{
    m_filter_sink->set_level(level);
    m_ringbuffer_sink->set_level(level);
}

spdlog::level::level_enum LogVerbosity() { return GlobalSpdLogWindow().level(); }

void SetLogVerbosity(spdlog::level::level_enum level)
{
    // the logger forwards every message, and each sink, including the log window's, discards those below its level
    for (auto &sink : spdlog::default_logger()->sinks())
        sink->set_level(level);
    GlobalSpdLogWindow().set_level(level);
}

void SpdLogWindow::set_level_color(spdlog::level::level_enum level, ImU32 color)
{
    m_level_colors.at(static_cast<size_t>(level)) = color;
}
ImU32 SpdLogWindow::get_level_color(spdlog::level::level_enum level, ImGuiCol background)
{
    // the background may be translucent, so we blend it over the window's
    const ImVec4 over = GetStyleColorVec4(background), under = GetStyleColorVec4(ImGuiCol_WindowBg);
    const ImVec4 color = ColorConvertU32ToFloat4(m_level_colors.at(static_cast<size_t>(level)));
    return ColorConvertFloat4ToU32(ReadableColor(color, ImLerp(under, over, over.w), GetStyleColorVec4(ImGuiCol_Text)));
}

string TruncatedText(const string &text, const string &icon, bool keep_tail, const string &suffix)
{
    // right-aligned text leaves its spare space between itself and the icon; left-aligned text has none
    const string lead        = keep_tail ? "" : " ";
    const float  avail_width = GetContentRegionAvail().x;

    // the common case: everything fits
    if (CalcTextSize((icon + lead + text + suffix).c_str()).x <= avail_width)
        return lead + text + suffix;

    // As in ImGui's RenderTextEllipsis(), we accumulate per-glyph advances in a single pass, starting from the
    // kept end. Unlike that function, we can keep the tail, which suits `file:part.layer.channel` paths, whose
    // meaningful part is the end.
    const string ellipsis = keep_tail ? " ..." : "...";
    const float  budget   = avail_width - CalcTextSize((icon + lead + ellipsis + suffix).c_str()).x;

    ImFont      *font  = GetFont();
    ImFontBaked *baked = font->GetFontBaked(GetFontSize());

    const char *begin = text.c_str();
    const char *end   = begin + text.size();
    float       width = 0.f;

    if (!keep_tail)
    {
        const char *cut = begin;
        while (cut < end)
        {
            unsigned int codepoint = 0;
            const char  *next      = cut + ImTextCharFromUtf8(&codepoint, cut, end);
            float        advance   = baked->GetCharAdvance((ImWchar)codepoint);

            // keep at least the first character, as below
            if (cut != begin && width + advance > budget)
                break;

            width += advance;
            cut = next;
        }
        return lead + (cut == end ? text : string(begin, cut) + ellipsis) + suffix;
    }

    const char *cut = end;
    while (cut > begin)
    {
        // step back to the lead byte of the codepoint before `cut`
        const char *prev = cut - 1;
        while (prev > begin && (static_cast<unsigned char>(*prev) & 0xC0) == 0x80) --prev;

        unsigned int codepoint = 0;
        ImTextCharFromUtf8(&codepoint, prev, cut);
        float advance = baked->GetCharAdvance((ImWchar)codepoint);

        // keep at least the final character, even if it alone exceeds the width, so the result is more than
        // an ellipsis
        if (cut != end && width + advance > budget)
            break;

        width += advance;
        cut = prev;
    }

    return (cut == begin ? text : ellipsis + string(cut, end)) + suffix;
};

/// The relative luminance of an sRGB-encoded color.
static float Luminance(const ImVec4 &c)
{ return dot(sRGB_to_linear(float3{c.x, c.y, c.z}), float3{0.2126f, 0.7152f, 0.0722f}); }

/// The contrast ratio of two opaque colors as WCAG defines it, from 1 to 21.
static float Contrast(const ImVec4 &a, const ImVec4 &b)
{
    const float la = Luminance(a) + 0.05f, lb = Luminance(b) + 0.05f;
    return std::max(la, lb) / std::min(la, lb);
}

ImVec4 ReadableColor(const ImVec4 &color, const ImVec4 &background, const ImVec4 &text)
{
    ImVec4 mix = color;
    for (int i = 1; i <= 16 && Contrast(mix, background) < 2.25f; ++i) mix = ImLerp(color, text, i / 16.f);
    return mix;
}

ImVec2 IconSize() { return CalcTextSize(ICON_MY_WIDEST); }

ImVec2 IconButtonSize()
{
    return {ImGui::GetFrameHeight(), ImGui::GetFrameHeight()};
    // return {IconSize().x + 2 * ImGui::GetStyle().ItemInnerSpacing.x, 0.f};
}

void SetNextFilterWidth(float after)
{
    // Dear ImGui measures a negative width from the right edge, so the filter would grow again in a narrow window. The
    // minimum has room for the filter's icon, a few letters and the button that clears it.
    SetNextItemWidth(std::max(4.f * IconButtonSize().x, GetContentRegionAvail().x - after));
}

void IgnoreContentWidth()
{
    ImGuiWindow *w       = GetCurrentWindow();
    w->DC.CursorMaxPos.x = std::min(w->DC.CursorMaxPos.x, w->WorkRect.Max.x);
}

/// The fill of a toggle that is on while the mouse hovers over it: a lighter shade of its resting color.
static ImVec4 HoveredToggleColor()
{
    const ImVec4 on = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    return ImLerp(on, ImVec4(1.f, 1.f, 1.f, on.w), 0.15f);
}

/// The color of the icon on a toggle that is on: the theme's text color, or near black where that is hard to read.
static ImVec4 ToggleIconColor()
{
    const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 fill = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    return Luminance(text) > Luminance(fill) && Contrast(text, fill) < 2.f ? ImVec4(0.13f, 0.13f, 0.13f, text.w) : text;
}

bool IconButton(const char *icon, bool *v, const ImVec2 &size)
{
    auto   asz = IconButtonSize();
    ImVec2 sz  = size;
    sz.x       = sz.x < 0.f ? asz.x : sz.x;
    sz.y       = sz.y < 0.f ? asz.y : sz.y;

    bool toggle = v != nullptr;
    if (toggle)
    {
        // A press previews the color of a toggle that is on. We do not use ImGuiCol_ButtonHovered, since a theme
        // may make it resemble that color.
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(*v ? ImGuiCol_ButtonActive : ImGuiCol_Button));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              *v ? HoveredToggleColor() : ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        ImGui::PushStyleColor(ImGuiCol_Text, *v ? ToggleIconColor() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    }

    bool ret = ImGui::Button(icon, sz);

    if (v && ret)
        *v = !*v;

    if (toggle)
        ImGui::PopStyleColor(3);

    return ret;
}

Choice::DrawIcon PlotIcon(std::function<float(float)> f)
{
    return [f = std::move(f)](ImDrawList *draw_list, float2 lo, float2 hi, ImU32 color)
    {
        constexpr int n = 33;
        ImVec2        points[n];
        for (int i = 0; i < n; ++i)
        {
            const float x = float(i) / float(n - 1);
            points[i]     = la::lerp(float2{lo.x, hi.y}, float2{hi.x, lo.y}, float2{x, f(x)});
        }
        draw_list->AddPolyline(points, n, color, 1.5f);
    };
}

bool ChoiceButtons(const char *label, int &current, const std::vector<Choice> &choices, float width)
{
    // The buttons share the borders between them, or have a thin gap between them in a theme without borders. Only the
    // row's outer corners are rounded.
    const ImGuiStyle &style   = ImGui::GetStyle();
    const float       overlap = style.FrameBorderSize > 0.f ? style.FrameBorderSize : -1.f;
    const int         n       = int(choices.size());
    const int         before  = current;

    const auto content_width = [](const Choice &c)
    { return c.draw_icon ? ImGui::GetFontSize() : ImGui::CalcTextSize(c.label, nullptr, true).x; };

    float padding = 2.f * style.FramePadding.x;
    if (width > 0.f)
    {
        float content = 0.f;
        for (const Choice &c : choices) content += content_width(c);
        padding = (width + float(n - 1) * overlap - content) / float(n);
    }

    ImGui::PushID(label);
    ImDrawList *draw_list = ImGui::GetWindowDrawList();
    const float left      = ImGui::GetCursorPosX();
    float       x         = 0.f; // the left edge of the next button, relative to the row's
    for (int i = 0; i < n; ++i)
    {
        const Choice &c     = choices[size_t(i)];
        const float   right = x + content_width(c) + padding;
        if (i > 0)
        {
            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(left + std::round(x));
        }

        const ImDrawFlags corners = (i == 0 ? ImDrawFlags_RoundLeft : 0) | (i == n - 1 ? ImDrawFlags_RoundRight : 0);
        bool              on      = before == i;
        const float       w       = std::round(right) - std::round(x);
        draw_list->PushDrawFlag(corners ? corners : ImDrawFlags_RoundNone, true);
        // A frame's translucent bevel extends one pixel past its right edge. The next button draws its own bevel there,
        // so we clip every button but the last at that edge.
        ImVec2 clip_max = draw_list->GetClipRectMax();
        if (i < n - 1)
            clip_max.x = ImGui::GetCursorScreenPos().x + w;
        draw_list->PushClipRect(draw_list->GetClipRectMin(), clip_max, true);
        ImGui::BeginDisabled(!c.enabled);
        if (ImGui::IconButton(c.label, &on, ImVec2(w, -1.f)))
            current = i;
        if (c.draw_icon)
        {
            const float2 center = 0.5f * (float2(ImGui::GetItemRectMin()) + float2(ImGui::GetItemRectMax()));
            const float  half   = 0.4f * ImGui::GetFontSize();
            c.draw_icon(draw_list, center - half, center + half,
                        ImGui::GetColorU32(before == i ? ToggleIconColor() : ImGui::GetStyleColorVec4(ImGuiCol_Text)));
        }
        ImGui::EndDisabled();
        draw_list->PopClipRect();
        draw_list->PopDrawFlag();
        if (c.tooltip)
            ImGui::Tooltip(c.tooltip);
        x = right - overlap;
    }
    ImGui::PopID();
    if (const char *end = ImGui::FindRenderedTextEnd(label); end != label)
    {
        ImGui::SameLine(0.f, style.ItemInnerSpacing.x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label, end);
    }
    return current != before;
}

bool IconSwitch(const char *id, bool &second, const char *const (&icons)[2], const char *const (&tooltips)[2])
{
    int        current = second ? 1 : 0;
    const bool changed = ChoiceButtons(id, current, {{icons[0], tooltips[0]}, {icons[1], tooltips[1]}},
                                       2.f * IconButtonSize().x - ImGui::GetStyle().FrameBorderSize);
    second             = current == 1;
    return changed;
}

bool FlatButton(const char *label, bool active, const ImVec2 &size)
{
    // clearing ImGuiCol_Button is not enough: the theme sets a nonzero FrameBorderSize, which Button() draws
    // in ImGuiCol_Border regardless of the fill color
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImGui::GetColorU32(HoveredToggleColor())
                                                         : ImGui::GetColorU32(ImGuiCol_ButtonHovered, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? ToggleIconColor() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    bool ret = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    return ret;
}

bool ColorSwatch(const char *id, float4 &color, float size, const ColorSwatchOptions &options)
{
    bool changed = false;
    ImGui::PushID(id);
    if (ImGui::ColorButton("##swatch", options.shown ? *options.shown : ImVec4(color.x, color.y, color.z, color.w),
                           ImGuiColorEditFlags_AlphaPreviewHalf |
                               (options.tooltip ? ImGuiColorEditFlags_NoTooltip : ImGuiColorEditFlags_None),
                           ImVec2(size, size)))
        ImGui::OpenPopup("##picker");
    if (options.tooltip)
        ImGui::SetItemTooltip("%s", options.tooltip);
    if (ImGui::BeginPopup("##picker"))
    {
        changed = ImGui::ColorPicker4("##picker4", &color.x, options.picker_flags);
        if (options.exposure)
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::SliderFloat("##exposure", options.exposure, -9.f, 9.f, "Exposure: %+5.2f");
            ImGui::Tooltip("The color is multiplied by 2^exposure, so that it can be brighter than 1.");
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool StrokeFillSwatches(const char *id, float4 &stroke, float4 &fill)
{
    // each is two thirds of a frame, and they overlap by half of that, so the pair is exactly one frame tall
    const float  h    = ImGui::GetFrameHeight();
    const float  sw   = h * 2.f / 3.f;
    const float  off  = sw * 0.5f;
    const ImVec2 base = ImGui::GetCursorScreenPos();

    // the swatches have no text, so we clear the baseline offset, which would make the row taller
    ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset = 0.f;

    ImGui::PushID(id);

    // the stroke is behind, so we submit it first and the fill receives the hover where the two overlap
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetCursorScreenPos(ImVec2(base.x + off, base.y + off));
    bool changed = ColorSwatch("stroke", stroke, sw);
    ImGui::SetItemTooltip("Stroke: the outline of a shape, and the color of text.");

    // we cut out its middle before drawing the fill over it, so it appears as an outline, not a second fill
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const float  t = (hi.x - lo.x) * 0.3f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(lo.x + t, lo.y + t), ImVec2(hi.x - t, hi.y - t),
                                              ImGui::GetColorU32(ImGuiCol_WindowBg));

    ImGui::SetCursorScreenPos(base);
    changed |= ColorSwatch("fill", fill, sw);
    ImGui::SetItemTooltip("Fill: the inside of a closed shape. Fully transparent leaves it unfilled.");

    ImGui::PopID();

    // we placed both by hand, so we report their combined size to the layout
    ImGui::SetCursorScreenPos(base);
    ImGui::Dummy(ImVec2(sw + off, sw + off));
    return changed;
}

std::vector<std::pair<float2, float2>> DashedPolyline(const float2 *points, int count, bool closed, float dash,
                                                      float2 clip_min, float2 clip_max, float offset)
{
    std::vector<std::pair<float2, float2>> dashes;
    if (!(dash > 0.f) || count < 2)
        return dashes;

    const double period = 2.0 * dash;
    // how far into the pattern the current edge starts, which an offset moves back
    double       phase_at_edge = std::fmod(period - std::fmod(double(offset), period), period);
    const int    edges  = closed ? count : count - 1;
    for (int i = 0; i < edges; ++i)
    {
        const double2 a{points[i].x, points[i].y}, b{points[(i + 1) % count].x, points[(i + 1) % count].y};
        const double2 d      = b - a;
        const double  length = la::length(d);
        if (!std::isfinite(length) || length <= 0.0)
            continue;

        // the part of the edge within the box, as fractions [t0, t1], clipped to each axis's slab in turn
        double t0 = 0.0, t1 = 1.0;
        for (int k = 0; k < 2 && t0 < t1; ++k)
        {
            if (d[k] == 0.0)
            {
                if (a[k] < clip_min[k] || a[k] > clip_max[k])
                    t1 = t0;
                continue;
            }
            double ta = (clip_min[k] - a[k]) / d[k], tb = (clip_max[k] - a[k]) / d[k];
            if (ta > tb)
                std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
        }

        if (t0 < t1)
        {
            // dashes start a whole number of periods after the pattern's start, which is phase before s0
            const double s0 = t0 * length, s1 = t1 * length;
            const double phase = std::fmod(s0 + phase_at_edge, period);
            const int    n     = (int)std::ceil((s1 - s0 + phase) / period);
            for (int j = 0; j < n; ++j)
            {
                const double start = s0 - phase + j * period;
                const double from = std::max(s0, start), to = std::min(s1, start + dash);
                if (from < to)
                    dashes.push_back({float2(a + d * (from / length)), float2(a + d * (to / length))});
            }
        }
        phase_at_edge = std::fmod(phase_at_edge + length, period);
    }
    return dashes;
}

bool AddDashedPolyline(ImDrawList *draw_list, const float2 *points, int count, ImU32 color, bool closed,
                       float thickness, float dash, float offset)
{
    // widened by the stroke, so that a dash ending at the clip rectangle's edge is drawn in full
    const float2 pad{thickness};
    const auto   dashes = DashedPolyline(points, count, closed, dash, float2{draw_list->GetClipRectMin()} - pad,
                                         float2{draw_list->GetClipRectMax()} + pad, offset);
    for (auto &[from, to] : dashes) draw_list->AddLine(from, to, color, thickness);
    return !dashes.empty();
}

ImVec4 AccentColor()
{
    const auto colorfulness = [](const ImVec4 &c) { return std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}); };

    ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_SliderGrabActive);
    for (ImGuiCol i : {ImGuiCol_CheckMark, ImGuiCol_ButtonActive, ImGuiCol_TabSelected})
        if (const ImVec4 &c = ImGui::GetStyleColorVec4(i); colorfulness(c) > colorfulness(accent))
            accent = c;
    accent.w = 1.f;
    return accent;
}

/// Calls \p widget with half the vertical frame padding, centered in a row of the usual frame height.
template <typename Widget>
static bool CompactFrame(Widget &&widget)
{
    const float padding = ImGui::GetStyle().FramePadding.y, compact = ImTrunc(0.5f * padding);

    // an empty item gives the line its full height and baseline before we move the cursor down
    ImGui::AlignTextToFramePadding();
    ImGui::Dummy({0.f, 0.f});
    ImGui::SameLine(0.f, 0.f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + padding - compact);

    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, compact);
    const bool pressed = widget();
    ImGui::PopStyleVar();
    return pressed;
}

bool CompactCheckbox(const char *label, bool *v)
{
    return CompactFrame([&] { return ImGui::Checkbox(label, v); });
}

bool CompactCheckboxFlags(const char *label, int *flags, int flags_value)
{
    return CompactFrame([&] { return ImGui::CheckboxFlags(label, flags, flags_value); });
}

bool CompactCheckboxFlags(const char *label, unsigned int *flags, unsigned int flags_value)
{
    return CompactFrame([&] { return ImGui::CheckboxFlags(label, flags, flags_value); });
}

bool CompactRadioButton(const char *label, bool active)
{
    ImGui::PushStyleColor(ImGuiCol_CheckMark, AccentColor());
    const bool pressed = CompactFrame([&] { return ImGui::RadioButton(label, active); });
    ImGui::PopStyleColor();
    return pressed;
}

bool CompactRadioButton(const char *label, int *v, int v_button)
{
    const bool pressed = CompactRadioButton(label, *v == v_button);
    if (pressed)
        *v = v_button;
    return pressed;
}

void DrawResizeHandle(ImDrawList *draw_list, const float2 &at, float radius)
{
    draw_list->AddCircleFilled(at, radius, IM_COL32_WHITE);
    draw_list->AddCircleFilled(at, radius - 1.5f, ImGui::ColorConvertFloat4ToU32(AccentColor()));
}

/// Returns the edges of the framebuffer pixels that the image shader fills for an image that covers \p rect.
/**
    The shader fills a pixel if its center is inside \p rect. If an edge passes within rounding error of a pixel's
    center, the shader may or may not fill that pixel, so we leave it out. An outline then covers it instead of
    leaving a gap beside the image.
*/
static Box2f covered_pixels(const ImDrawList *draw_list, const Box2f &rect)
{
    constexpr float tolerance = 1.f / 32.f;
    const float     density   = draw_list->_InvFringeScale; // framebuffer pixels per unit
    const float2    lo        = la::floor(rect.min * density + 0.5f + tolerance);
    const float2    hi        = la::ceil(rect.max * density - 0.5f - tolerance);
    return Box2f{lo / density, la::max(lo, hi) / density};
}

bool DrawMarquee(ImDrawList *draw_list, const Box2f &rect, float offset, float handle_radius)
{
    constexpr float thickness = 1.f, dash = 6.f;

    // the center of a stroke just outside the pixels that the rectangle covers
    const Box2f  covered = covered_pixels(draw_list, rect);
    const float2 lo = covered.min - 0.5f * thickness, hi = covered.max + 0.5f * thickness;
    const float2 corners[] = {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};

    for (int i = 0; i < 4; ++i) draw_list->AddLine(corners[i], corners[(i + 1) % 4], IM_COL32_BLACK, thickness);

    // The dashes depend only on x + y on screen, so they stay in place while a zoom or a drag moves the outline. They
    // crawl along x + y on the top and right edges, and against it on the bottom and left ones, so clockwise overall.
    const float2 top_right[]   = {corners[0], corners[1], corners[2]},
                 bottom_left[] = {corners[2], corners[3], corners[0]};
    const auto   start = [&](const float2 &p) { return float(std::fmod(double(p.x) + double(p.y), 2.0 * dash)); };
    bool         visible =
        AddDashedPolyline(draw_list, top_right, 3, IM_COL32_WHITE, false, thickness, dash, offset - start(corners[0]));
    visible |= AddDashedPolyline(draw_list, bottom_left, 3, IM_COL32_WHITE, false, thickness, dash,
                                 offset + start(corners[2]));

    if (handle_radius > 0.f)
        for (int i = 0; i < 4; ++i)
            for (const float2 &at : {corners[i], 0.5f * (corners[i] + corners[(i + 1) % 4])})
                DrawResizeHandle(draw_list, at, handle_radius);
    return visible;
}

void AddTextAligned(ImDrawList *draw_list, float2 pos, ImU32 color, const string &text, float2 align)
{
    draw_list->AddText(pos - align * float2{ImGui::CalcTextSize(text.c_str())}, color, text.c_str());
}

bool MenuItemEx(const std::string &label, const std::string &icon, const std::string &shortcut, bool *p_selected,
                bool enabled)
{
    if (MenuItemEx(label.c_str(), icon.c_str(), shortcut.c_str(), p_selected ? *p_selected : false, enabled))
    {
        if (p_selected)
            *p_selected = !*p_selected;
        return true;
    }
    return false;
}

// from https://github.com/ocornut/imgui/issues/3379#issuecomment-1678718752
void ScrollWhenDraggingOnVoid(const ImVec2 &delta, ImGuiMouseButton mouse_button)
{
    ImGuiContext &g       = *ImGui::GetCurrentContext();
    ImGuiWindow  *window  = g.CurrentWindow;
    bool          hovered = false;
    bool          held    = false;
    ImGuiID       id      = window->GetID("##scrolldraggingoverlay");
    ImGui::KeepAliveID(id);
    ImGuiButtonFlags button_flags = (mouse_button == 0)   ? ImGuiButtonFlags_MouseButtonLeft
                                    : (mouse_button == 1) ? ImGuiButtonFlags_MouseButtonRight
                                                          : ImGuiButtonFlags_MouseButtonMiddle;
    if (g.HoveredId == 0) // If nothing hovered so far in the frame (not same as IsAnyItemHovered()!)
        ImGui::ButtonBehavior(window->Rect(), id, &hovered, &held, button_flags);
    if (held && delta.x != 0.0f)
        ImGui::SetScrollX(window, window->Scroll.x + delta.x);
    if (held && delta.y != 0.0f)
        ImGui::SetScrollY(window, window->Scroll.y + delta.y);
}

void PushRowColors(bool is_current, bool is_reference, bool reference_mod, bool is_selected)
{
    float4 active  = GetStyleColorVec4(ImGuiCol_HeaderActive);
    float4 header  = GetStyleColorVec4(ImGuiCol_Header);
    float4 hovered = GetStyleColorVec4(ImGuiCol_HeaderHovered);

    // This runs once per visible row per frame, so we cache the derived colors below and recompute them only
    // when the theme changes: comparing three colors is much cheaper than converting them.
    static float4 cached_hovered{-1.f}, cached_header{-1.f}, cached_active{-1.f};
    static float4 hovered_c, header_c, active_c, hovered_avg, header_avg, active_avg, header_dim;
    if (hovered != cached_hovered || header != cached_header || active != cached_active)
    {
        cached_hovered = hovered;
        cached_header  = header;
        cached_active  = active;

        // the reference image and channel group use the same colors a third of a turn away in hue
        constexpr float third = -2.f * IM_PI / 3.f;
        hovered_c             = float4{rotate_hue_Oklch(hovered.xyz(), third), hovered.w};
        header_c              = float4{rotate_hue_Oklch(header.xyz(), third), header.w};
        active_c              = float4{rotate_hue_Oklch(active.xyz(), third), active.w};

        // the average between the two is used when a row is both current and reference
        hovered_avg = 0.5f * (hovered_c + hovered);
        header_avg  = 0.5f * (header_c + header);
        active_avg  = 0.5f * (active_c + active);

        // A selected row that is not current uses the same color at three-quarter alpha, since on the light
        // theme's background a darker blue would look more emphasized, not less.
        header_dim = float4{header.xyz(), 0.75f * header.w};
    }

    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, reference_mod ? (is_current ? hovered_avg : hovered_c)
                                                                : (is_reference ? hovered_avg : hovered));
    ImGui::PushStyleColor(ImGuiCol_Header, is_reference ? (is_current ? header_avg : header_c)
                                                        : (is_current || !is_selected ? header : header_dim));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, reference_mod ? (is_current ? active_avg : active_c) : active);
}

bool TreeRow(const void *id, ImGuiTreeNodeFlags flags, const char *label, const std::function<void()> &leading_column,
             const std::function<void()> &before_node)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (leading_column)
        leading_column();

    ImGui::TableNextColumn();
    before_node();
    bool open = ImGui::TreeNodeEx(id, flags, "%s", label);
    ImGui::PopStyleColor(3);
    return open;
}

// Splits `total_width` (already reduced by inter-item spacing) into `num_components` columns as Dear ImGui's
// ColorEdit4 does, with the remainder added to the last column, so that a separately computed header row lines
// up with the value boxes below it.
static void split_channel_widths(float total_width, int num_components, float out_widths[4])
{
    float prev_split = 0.f;
    for (int c = 0; c < num_components; ++c)
    {
        float next_split = IM_TRUNC(total_width * (c + 1) / num_components);
        out_widths[c]    = ImMax(next_split - prev_split, 1.0f);
        prev_split       = next_split;
    }
}

// The left-edge tint ColorEdit4 draws on its R/G/B/A component sliders (see GDefaultRgbaColorMarkers in
// imgui_widgets.cpp). Only Drag/SliderScalar support ImGuiSliderFlags_ColorMarkers, not InputFloat/InputScalar,
// so we draw it with the public RenderColorComponentMarker() those widgets call.
static const ImU32 rgba_marker_colors[4] = {IM_COL32(240, 20, 20, 255), IM_COL32(20, 240, 20, 255),
                                            IM_COL32(20, 20, 240, 255), IM_COL32(140, 140, 140, 255)};

static const char *channel_display_mode_names[ChannelDisplayMode_COUNT] = {
    "Raw values", "Exposure-adjusted", "Displayed (32-bit)", "Displayed (8-bit)", "Displayed (hex)"};

void ChannelValuesRow(const char *id, const float *raw, const float *displayed, int num_components,
                      ImGuiDataType data_type, const char *format, float exposure_gain, int *mode,
                      ChannelDisplayModeMask enabled_modes, bool allow_copy, bool show_swatch,
                      const ImVec4 &swatch_color, const std::string &label, float total_width, bool content_disabled,
                      bool show_color_markers, const std::function<void()> &extra_popup_items)
{
    ImGui::PushID(id);

    float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    float sz      = ImGui::GetFrameHeight();
    float label_w = label.empty() ? 0.f : ImGui::CalcTextSize(label.c_str()).x;

    // `total_width`, when given, is the width of the whole row (boxes, swatch and label), such as a PE table
    // column's width, within which the swatch must fit or be clipped by the cell's clip rect. The boxes get the
    // width left after reserving the swatch (always) and the label (if given). Without `total_width`, the boxes
    // take their natural CalcItemWidth() and the row grows to fit the swatch and label beyond them.
    float w_full, row_width;
    if (total_width > 0.f)
    {
        row_width = total_width;
        w_full    = ImMax(total_width - (spacing + sz) - (label.empty() ? 0.f : spacing + label_w), 1.f);
    }
    else
    {
        w_full    = ImGui::CalcItemWidth();
        row_width = w_full + spacing + sz + (label.empty() ? 0.f : spacing + label_w);
    }

    float w_items = w_full - spacing * (num_components - 1);
    float widths[4];
    split_channel_widths(w_items, num_components, widths);

    // the 8-bit and hex values both derive from `displayed` (which has been through the app's tonemap, gamma and
    // sRGB pipeline); we compute them up front regardless of *mode so that Copy to clipboard can use them too
    int ldr[4] = {0, 0, 0, 0};
    if (displayed)
        for (int c = 0; c < num_components; ++c)
        {
            // IM_ROUND casts to int, and neither it nor ImClamp handles a non-finite input: NaN passes both of
            // ImClamp's comparisons, and the cast is then undefined
            float v = displayed[c] * 255.f;
            ldr[c]  = std::isfinite(v) ? (int)ImClamp(IM_ROUND(ImClamp(v, 0.f, 255.f)), 0.f, 255.f) : 0;
        }

    // The whole row is one click target, which opens the Copy/Display-as popup. Real ImGui widgets (InputFloat,
    // ColorButton, ...) call ButtonBehavior(), whose ItemHoverable() sets g.HoveredId regardless of
    // BeginDisabled(), and SetNextItemAllowOverlap() here does not prevent a later inert widget from setting it
    // again. We therefore draw the boxes, swatch and label below directly onto the draw list, with no ImGui item
    // or ID of their own. The click target is outside BeginDisabled(content_disabled), so its popup stays usable
    // when the sample itself is meaningless.
    bool clicked = ImGui::InvisibleButton("##click", ImVec2{row_width, sz});
    if (clicked)
        ImGui::OpenPopup("##dropdown");
    ImGui::SetItemTooltip(extra_popup_items ? "Click to change what is shown and how%s"
                                            : "Click to change value format%s",
                          allow_copy ? ", or copy to clipboard." : ".");

    ImVec2            row_pos   = ImGui::GetItemRectMin();
    ImDrawList       *draw_list = ImGui::GetWindowDrawList();
    const ImGuiStyle &style     = ImGui::GetStyle();

    ImGui::BeginDisabled(content_disabled);

    // Read-only style: no fill or border, with the optional color-component marker as the only framing. We clip
    // the text to the box with ImGui's standard clipped-text renderer, so a long value cannot overflow into the
    // next box. Only the numeric text uses the mono font; the label, tooltip and popup use the current one.
    auto draw_box = [&](ImVec2 p_min, float w, const char *text)
    {
        ImVec2 p_max{p_min.x + w, p_min.y + sz};
        ImGui::PushFont(hdrview()->font("mono regular"), ImGui::GetStyle().FontSizeBase);
        ImVec2 text_size = ImGui::CalcTextSize(text);
        ImGui::RenderTextClipped(ImVec2{p_min.x + style.FramePadding.x, p_min.y + (sz - text_size.y) * 0.5f}, p_max,
                                 text, nullptr, &text_size);
        ImGui::PopFont();
        return ImRect(p_min, p_max);
    };

    char  text_buf[64];
    float x = row_pos.x;
    if (*mode == ChannelDisplayMode_DisplayedHex)
    {
        uint32_t hex = 0;
        for (int c = 0; c < 4; ++c) hex |= (uint32_t)(c < num_components ? ldr[c] : 0) << (8 * (3 - c));
        ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), "#%08X", hex);
        draw_box(ImVec2{x, row_pos.y}, w_full, text_buf);
        // The per-component loop below advances by (width + spacing) on every iteration, including the last,
        // so we do the same here; otherwise the swatch and label would be one spacing further left in hex mode.
        x += w_full + spacing;
    }
    else
    {
        for (int c = 0; c < num_components; ++c)
        {
            switch (*mode)
            {
            case ChannelDisplayMode_Raw:
                if (data_type == ImGuiDataType_Float)
                    ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), format, raw[c]);
                else
                    ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), format, (int)raw[c]);
                break;
            case ChannelDisplayMode_ExposureAdjusted:
                ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), "%g", raw[c] * exposure_gain);
                break;
            case ChannelDisplayMode_Displayed32:
                ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), "%g", displayed ? displayed[c] : 0.f);
                break;
            case ChannelDisplayMode_Displayed8:
            default: ImFormatString(text_buf, IM_ARRAYSIZE(text_buf), "%d", ldr[c]); break;
            }

            ImRect box_rect = draw_box(ImVec2{x, row_pos.y}, widths[c], text_buf);
            if (show_color_markers)
                ImGui::RenderColorComponentMarker(box_rect, rgba_marker_colors[c % 4], style.FrameRounding);
            x += widths[c] + spacing;
        }
    }

    // we always reserve the swatch's space (a real swatch, or an equally sized blank gap) so that rows without
    // one line up with rows that have one
    if (show_swatch)
    {
        ImVec2 p_min{x, row_pos.y}, p_max{x + sz, row_pos.y + sz};
        if (swatch_color.w < 1.0f)
        {
            // The swatch is a plain draw-list rect, not a ColorButton (see the click-target note above), so
            // we replicate the half-solid, half-checkerboard split of ColorButton's AlphaPreviewHalf flag here,
            // including its rounding clamp and the inward bb shrink for its border; any approximation visibly
            // differs from a real ColorEdit.
            float  grid_step = ImMin(sz, sz) / 2.99f;
            float  rounding  = ImMin(style.FrameRounding, grid_step * 0.5f);
            float  off       = -0.75f;
            ImRect bb_inner{p_min, p_max};
            bb_inner.Expand(off);
            float  mid_x = IM_ROUND((bb_inner.Min.x + bb_inner.Max.x) * 0.5f);
            ImVec4 opaque{swatch_color.x, swatch_color.y, swatch_color.z, 1.f};
            ImGui::RenderColorRectWithAlphaCheckerboard(draw_list, ImVec2{bb_inner.Min.x + grid_step, bb_inner.Min.y},
                                                        bb_inner.Max, ImGui::GetColorU32(swatch_color), style.Alpha,
                                                        grid_step, ImVec2{-grid_step + off, off}, rounding,
                                                        ImDrawFlags_RoundRight);
            draw_list->AddRectFilled(bb_inner.Min, ImVec2{mid_x, bb_inner.Max.y}, ImGui::GetColorU32(opaque), rounding,
                                     ImDrawFlags_RoundLeft);
        }
        else
            draw_list->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(swatch_color), style.FrameRounding);
    }
    x += sz;

    if (!label.empty())
    {
        x += spacing;
        ImVec2 text_size = ImGui::CalcTextSize(label.c_str());
        draw_list->AddText(ImVec2{x, row_pos.y + (sz - text_size.y) * 0.5f}, ImGui::GetColorU32(ImGuiCol_Text),
                           label.c_str());
    }

    ImGui::EndDisabled();

    if (ImGui::BeginPopup("##dropdown"))
    {
        if (allow_copy && ImGui::Selectable("Copy to clipboard"))
        {
            string buf;
            switch (*mode)
            {
            case ChannelDisplayMode_Raw:
            case ChannelDisplayMode_ExposureAdjusted:
            {
                float gain = *mode == ChannelDisplayMode_ExposureAdjusted ? exposure_gain : 1.f;
                if (num_components == 4)
                    buf = fmt::format("({:g}, {:g}, {:g}, {:g})", raw[0] * gain, raw[1] * gain, raw[2] * gain,
                                      raw[3] * gain);
                else if (num_components == 3)
                    buf = fmt::format("({:g}, {:g}, {:g})", raw[0] * gain, raw[1] * gain, raw[2] * gain);
                else if (num_components == 2)
                    buf = fmt::format("({:g}, {:g})", raw[0] * gain, raw[1] * gain);
                else
                    buf = fmt::format("{:g}", raw[0] * gain);
                break;
            }
            case ChannelDisplayMode_Displayed32:
                if (displayed)
                {
                    if (num_components == 4)
                        buf = fmt::format("({:g}, {:g}, {:g}, {:g})", displayed[0], displayed[1], displayed[2],
                                          displayed[3]);
                    else if (num_components == 3)
                        buf = fmt::format("({:g}, {:g}, {:g})", displayed[0], displayed[1], displayed[2]);
                    else if (num_components == 2)
                        buf = fmt::format("({:g}, {:g})", displayed[0], displayed[1]);
                    else
                        buf = fmt::format("{:g}", displayed[0]);
                }
                break;
            case ChannelDisplayMode_Displayed8:
                buf = fmt::format("({:d}, {:d}, {:d}, {:d})", ldr[0], ldr[1], ldr[2], ldr[3]);
                break;
            case ChannelDisplayMode_DisplayedHex:
                buf = fmt::format("#{:02X}{:02X}{:02X}{:02X}", ldr[0], ldr[1], ldr[2], ldr[3]);
                break;
            }
            ImGui::SetClipboardText(buf.c_str());
        }
        if (extra_popup_items)
            extra_popup_items();
        ImGui::SeparatorText("Display as:");
        for (int m = 0; m < ChannelDisplayMode_COUNT; ++m)
        {
            ImGui::BeginDisabled((enabled_modes & (1u << m)) == 0);
            if (ImGui::Selectable(channel_display_mode_names[m], *mode == m))
                *mode = m;
            ImGui::EndDisabled();
        }
        ImGui::EndPopup();
    }

    ImGui::PopID();
}

void ChannelValuesRowHeader(const std::string *names, int num_components, float total_width, bool reserve_swatch_gap)
{
    float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    float w_full  = total_width > 0.f ? total_width : ImGui::CalcItemWidth();
    if (reserve_swatch_gap)
        w_full = ImMax(w_full - (spacing + ImGui::GetFrameHeight()), 1.f);
    float w_items = w_full - spacing * (num_components - 1);
    float widths[4];
    split_channel_widths(w_items, num_components, widths);

    // We draw directly onto the draw list, like ChannelValuesRow's boxes and swatch, since ImGui's cursor and
    // same-line layout drift across a loop of item calls, leaving only the first label at row_y.
    ImVec2      row_pos   = ImGui::GetCursorScreenPos();
    ImDrawList *draw_list = ImGui::GetWindowDrawList();
    float       line_h    = ImGui::GetTextLineHeight();
    ImU32       text_col  = ImGui::GetColorU32(ImGuiCol_Text);

    // Left-aligned, with the same FramePadding.x inset as the value boxes' text, so that a column's header lines
    // up with its value text and not only its box. AddText() uses the pushed bold font like any ImGui text call,
    // since PushFont() also updates the shared draw-list state.
    ImGui::PushFont(hdrview()->font("sans bold"), 0.f);
    float x = row_pos.x;
    for (int c = 0; c < num_components; ++c)
    {
        draw_list->AddText(ImVec2{x + ImGui::GetStyle().FramePadding.x, row_pos.y}, text_col, names[c].c_str());
        x += widths[c] + ImGui::GetStyle().ItemInnerSpacing.x;
    }
    ImGui::PopFont();

    // reserve the row's layout space so that the next item is drawn below it
    ImGui::Dummy(ImVec2{x - ImGui::GetStyle().ItemInnerSpacing.x - row_pos.x, line_h});
}

void UnderLine(ImColor c, float raise)
{
    ImVec2 mi = ImGui::GetItemRectMin();
    ImVec2 ma = ImGui::GetItemRectMax();

    mi.y = ma.y = ma.y - raise * ImGui::GetFontSize();

    float lineThickness = ImGui::GetFontSize() / 14.5f;
    ImGui::GetWindowDrawList()->AddLine(mi, ma, c, lineThickness);
}

void HyperlinkText(const char *label, const char *url)
{
    ImGuiContext &g = *GImGui;
    if (!url)
        url = label;
    if (TextLink(label))
        if (g.PlatformIO.Platform_OpenInShellFn)
            g.PlatformIO.Platform_OpenInShellFn(&g, url);
    auto prev_size = ImGui::GetStyle().FontSizeBase;
    auto font      = ImGui::GetFont();
    PopFont();
    // PushFont(GetIO().FontDefault, 12.f);
    SetItemTooltip("%s '%s'", ICON_MY_LINK, url);
    // PopFont();
    PushFont(font, prev_size);
    if (BeginPopupContextItem())
    {
        if (MenuItem(LocalizeGetMsg(ImGuiLocKey_CopyLink)))
            SetClipboardText(url);
        EndPopup();
    }
}

// copied from imgui.cpp
static ImGuiKeyChord GetModForLRModKey(ImGuiKey key)
{
    if (key == ImGuiKey_LeftCtrl || key == ImGuiKey_RightCtrl)
        return ImGuiMod_Ctrl;
    if (key == ImGuiKey_LeftShift || key == ImGuiKey_RightShift)
        return ImGuiMod_Shift;
    if (key == ImGuiKey_LeftAlt || key == ImGuiKey_RightAlt)
        return ImGuiMod_Alt;
    if (key == ImGuiKey_LeftSuper || key == ImGuiKey_RightSuper)
        return ImGuiMod_Super;
    return ImGuiMod_None;
}

// Return translated names
// Lifetime of return value: valid until next call to GetKeyChordNameTranslated or GetKeyChordName
const char *GetKeyChordNameTranslated(ImGuiKeyChord key_chord)
{
    ImGuiContext &g = *GImGui;

    const ImGuiKey key = (ImGuiKey)(key_chord & ~ImGuiMod_Mask_);
    if (IsLRModKey(key))
        key_chord &= ~GetModForLRModKey(key); // Return "Ctrl+LeftShift" instead of "Ctrl+Shift+LeftShift"
    ImFormatString(g.TempKeychordName, IM_ARRAYSIZE(g.TempKeychordName), "%s%s%s%s%s",
                   (key_chord & ImGuiMod_Ctrl) ? (g.IO.ConfigMacOSXBehaviors ? "Cmd+" : "Ctrl+") : "",    // avoid wrap
                   (key_chord & ImGuiMod_Shift) ? "Shift+" : "",                                          //
                   (key_chord & ImGuiMod_Alt) ? (g.IO.ConfigMacOSXBehaviors ? "Option+" : "Alt+") : "",   //
                   (key_chord & ImGuiMod_Super) ? (g.IO.ConfigMacOSXBehaviors ? "Ctrl+" : "Super+") : "", //
                   (key != ImGuiKey_None) ? GetKeyName(key) : "");                                        //
    size_t len;
    if (key == ImGuiKey_None)
        if ((len = strlen(g.TempKeychordName)) != 0) // Remove trailing '+'
            g.TempKeychordName[len - 1] = 0;
    return g.TempKeychordName;
}
// // Return translated names
// // Lifetime of return value: valid until next call to GetKeyChordNameTranslated or GetKeyChordName
// const char *GetKeyChordNameTranslated(ImGuiKeyChord key_chord)
// {
//     ImGuiContext &g = *GImGui;

//     const ImGuiKey key = (ImGuiKey)(key_chord & ~ImGuiMod_Mask_);
//     if (IsLRModKey(key))
//         key_chord &= ~GetModForLRModKey(key); // Return "Ctrl+LeftShift" instead of "Ctrl+Shift+LeftShift"
//     ImFormatString(
//         g.TempKeychordName, IM_ARRAYSIZE(g.TempKeychordName), "%s%s%s%s%s",
//         (key_chord & ImGuiMod_Ctrl) ? (g.IO.ConfigMacOSXBehaviors ? ICON_MY_KEY_COMMAND : ICON_MY_KEY_CONTROL)
//                                     : "",                      // avoid wrap
//         (key_chord & ImGuiMod_Shift) ? ICON_MY_KEY_SHIFT : "", //
//         (key_chord & ImGuiMod_Alt) ? (g.IO.ConfigMacOSXBehaviors ? ICON_MY_KEY_OPTION : ICON_MY_KEY_OPTION) : "", //
//         (key_chord & ImGuiMod_Super) ? (g.IO.ConfigMacOSXBehaviors ? ICON_MY_KEY_CONTROL : "Super+") : "",        //
//         (key != ImGuiKey_None) ? GetKeyName(key) : "");                                                           //
//     size_t len;
//     // if (key == ImGuiKey_None)
//     //     if ((len = strlen(g.TempKeychordName)) != 0) // Remove trailing '+'
//     //         g.TempKeychordName[len - 1] = 0;
//     return g.TempKeychordName;
// }

void KeyCaps(ImGuiKeyChord key_chord, float align_x)
{
    ImGuiWindow *window = GetCurrentWindow();
    if (window->SkipItems)
        return;

    // Dear ImGui swaps Ctrl and Super on macOS, so ImGuiMod_Ctrl is the Cmd key
    using Modifier                   = std::pair<ImGuiKeyChord, const char *>;
    static const Modifier s_mac[4]   = {{ImGuiMod_Super, ICON_MY_KEY_CONTROL},
                                        {ImGuiMod_Alt, ICON_MY_KEY_OPTION},
                                        {ImGuiMod_Shift, ICON_MY_KEY_SHIFT},
                                        {ImGuiMod_Ctrl, ICON_MY_KEY_COMMAND}};
    static const Modifier s_other[4] = {
        {ImGuiMod_Ctrl, "Ctrl"}, {ImGuiMod_Super, "Super"}, {ImGuiMod_Alt, "Alt"}, {ImGuiMod_Shift, "Shift"}};

    struct Label
    {
        const char *text;
        float       size;    ///< font size
        ImRect      visible; ///< extent of the visible part, which is off-center within the text's layout box
    };
    std::vector<Label> labels;
    const float        em  = GetFontSize();
    const auto         add = [&](const char *text)
    {
        unsigned int codepoint = 0;
        ImTextCharFromUtf8(&codepoint, text, nullptr);
        // the icons, which are in Unicode's private use area, are taller than letters, so we draw them smaller
        const bool   is_icon = codepoint >= 0xE000;
        const float  size    = (is_icon ? 0.8f : 1.f) * em;
        ImFontBaked *baked   = GetFont()->GetFontBaked(size);
        ImRect       visible(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        float        advance = 0.f;
        for (const char *c = text; *c;)
        {
            c += ImTextCharFromUtf8(&codepoint, c, nullptr);
            const ImFontGlyph *glyph = baked->FindGlyph(ImWchar(codepoint));
            visible.Add(ImRect(advance + glyph->X0, glyph->Y0, advance + glyph->X1, glyph->Y1));
            advance += glyph->AdvanceX;
        }
        if (!is_icon)
        {
            // center all text by the height of a capital letter, so that it has the same baseline on every key
            const ImFontGlyph *capital = baked->FindGlyph('H');
            visible.Min.y              = capital->Y0;
            visible.Max.y              = capital->Y1;
        }
        const float scale = size / baked->Size;
        labels.push_back({text, size, ImRect(visible.Min * scale, visible.Max * scale)});
    };
    for (const auto &[mod, text] : GetIO().ConfigMacOSXBehaviors ? s_mac : s_other)
        if (key_chord & mod)
            add(text);
    if (const ImGuiKey key = ImGuiKey(key_chord & ~ImGuiMod_Mask_))
    {
        // GetKeyName() spells out the punctuation keys, e.g. "Slash"
        static const std::pair<ImGuiKey, const char *> s_symbols[] = {
            {ImGuiKey_Apostrophe, "'"},   {ImGuiKey_Comma, ","},       {ImGuiKey_Minus, "-"},
            {ImGuiKey_Period, "."},       {ImGuiKey_Slash, "/"},       {ImGuiKey_Semicolon, ";"},
            {ImGuiKey_Equal, "="},        {ImGuiKey_LeftBracket, "["}, {ImGuiKey_Backslash, "\\"},
            {ImGuiKey_RightBracket, "]"}, {ImGuiKey_GraveAccent, "`"}};
        const auto symbol =
            std::find_if(std::begin(s_symbols), std::end(s_symbols), [key](const auto &s) { return s.first == key; });
        add(symbol != std::end(s_symbols) ? symbol->second : GetKeyName(key));
    }

    // a box is at least as wide as it is high
    const float height = 1.5f * em, gap = 0.25f * em;
    const auto  box_width = [&](const Label &l) { return std::max(height, l.visible.GetWidth() + 0.9f * em); };
    float       width     = -gap;
    for (const Label &l : labels) width += box_width(l) + gap;
    width = std::max(width, 0.f);

    AlignCursor(width, align_x);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect row(pos, pos + ImVec2(width, height));
    ItemSize(row, 0.5f * (height - em)); // text on the same line is centered beside the keys
    if (!ItemAdd(row, 0))
        return;

    ImDrawList *dl       = window->DrawList;
    const float rounding = 0.3f * em, edge = 0.1f * em;
    float       x = pos.x;
    dl->PushDrawFlag(ImDrawFlags_TextNoPixelSnap, true);
    for (const Label &l : labels)
    {
        const ImRect box(ImVec2(x, pos.y), ImVec2(x + box_width(l), pos.y + height));
        // the strip below this, in the border color, is the front edge of the key
        const ImRect top(box.Min, box.Max - ImVec2(0.f, edge));
        dl->AddRectFilled(box.Min, box.Max, GetColorU32(ImGuiCol_Border), rounding);
        dl->AddRectFilled(top.Min, top.Max, GetColorU32(ImGuiCol_Button), rounding);
        dl->AddRect(box.Min, box.Max, GetColorU32(ImGuiCol_Border), rounding);
        dl->AddText(GetFont(), l.size, top.GetCenter() - l.visible.GetCenter(), GetColorU32(ImGuiCol_Text), l.text);
        x = box.Max.x + gap;
    }
    dl->PopDrawFlag();
}

bool GlobalShortcut(const ImGuiKeyChord &chord, ImGuiInputFlags flags)
{
    return ImGui::Shortcut(chord, flags | ImGuiInputFlags_RouteGlobal);
}

void DrawLabeledRect(ImDrawList *draw_list, const Box2f &rect, ImU32 col, const string &text, const float2 &align,
                     bool draw_label)
{
    constexpr float thickness = 2.f;

    // just outside the pixels that the rectangle covers, as in DrawMarquee(), so that the two line up
    const Box2f covered = covered_pixels(draw_list, rect);
    const Box2f outline{covered.min - thickness, covered.max + thickness};
    draw_list->AddRect(outline.min, outline.max, col, 0.f, thickness, ImDrawFlags_StrokeInside);

    if (!draw_label)
        return;

    const float2 pad           = float2{0.25, 0.125} * ImGui::GetFontSize();
    const float2 shifted_align = 2.f * align - float2{1.f};
    const float2 text_size     = ImGui::CalcTextSize(text.c_str());
    const float2 tab_size      = la::ceil(text_size + pad * 2.f);
    const float  fade          = 1.f - smoothstep(0.5f * rect.size().x, 1.0f * rect.size().x, tab_size.x);
    if (fade == 0.0f)
        return;

    // The tab shares the outline's sides, and touches it from above or below without overlapping it, since an overlap
    // would show when the color is translucent.
    Box2f tab_box = {float2{0.f}, tab_size};
    tab_box.move_min_to(outline.min + align * (outline.size() - tab_size) + float2{0.f, shifted_align.y * tab_size.y});
    draw_list->AddRectFilled(tab_box.min, tab_box.max, ImGui::GetColorU32(col, fade),
                             std::clamp(ImGui::GetStyle().TabRounding, 0.0f, tab_size.x * 0.5f - 1.0f),
                             shifted_align.y < 0.f ? ImDrawFlags_RoundTop : ImDrawFlags_RoundBottom);

    // AddText() moves text to whole units, but the tab moves by framebuffer pixels, of which a unit may have several.
    // We center the text on those pixels ourselves, so that it stays in place on the tab.
    const float  density = draw_list->_InvFringeScale;
    const float2 margin  = la::round(0.5f * (tab_size - text_size) * density) / density;
    draw_list->PushDrawFlag(ImDrawFlags_TextNoPixelSnap, true);
    draw_list->AddText(tab_box.min + margin, ImGui::GetColorU32(ImGuiCol_Text, fade), text.c_str());
    draw_list->PopDrawFlag();
}

void DrawCrosshairs(ImDrawList *draw_list, const float2 &pos, const string &subscript)
{
    ImGui::AddTextAligned(draw_list, pos + int2{1, 1}, IM_COL32_BLACK, ICON_MY_WATCHED_PIXEL, {0.5f, 0.5f});
    ImGui::AddTextAligned(draw_list, pos, IM_COL32_WHITE, ICON_MY_WATCHED_PIXEL, {0.5f, 0.5f});

    if (subscript.length() == 0)
        return;

    ImGui::AddTextAligned(draw_list, pos + int2{1, 1}, IM_COL32_BLACK, subscript.c_str(), {-0.15f, -0.15f});
    ImGui::AddTextAligned(draw_list, pos, IM_COL32_WHITE, subscript.c_str(), {-0.15f, -0.15f});
}

// bool DragInt4(const char *label, int *p_data, const char *formats[], ImGuiSliderFlags flags)
// {
//     ImGuiWindow *window = GetCurrentWindow();
//     if (window->SkipItems)
//         return false;

//     ImGuiContext &g             = *GImGui;
//     bool          value_changed = false;
//     BeginGroup();
//     PushID(label);
//     PushMultiItemsWidths(4, CalcItemWidth());
//     for (int i = 0; i < 4; i++)
//     {
//         PushID(i);
//         if (i > 0)
//             SameLine(0, g.Style.ItemInnerSpacing.x);
//         value_changed |= DragInt("", p_data, 1.f, 0, 0, formats[i], flags);
//         PopID();
//         PopItemWidth();
//         ++p_data;
//     }
//     PopID();

//     const char *label_end = FindRenderedTextEnd(label);
//     if (label != label_end)
//     {
//         SameLine(0, g.Style.ItemInnerSpacing.x);
//         TextEx(label, label_end);
//     }

//     EndGroup();
//     return value_changed;
// }

// bool InputFloat4(const char *label, float *p_data, const char *formats[], ImGuiSliderFlags flags)
// {
//     ImGuiWindow *window = GetCurrentWindow();
//     if (window->SkipItems)
//         return false;

//     ImGuiContext &g             = *GImGui;
//     bool          value_changed = false;
//     BeginGroup();
//     PushID(label);
//     PushMultiItemsWidths(4, CalcItemWidth());
//     for (int i = 0; i < 4; i++)
//     {
//         PushID(i);
//         if (i > 0)
//             SameLine(0, g.Style.ItemInnerSpacing.x);
//         value_changed |= InputFloat("", p_data, 0.f, 0.f, formats[i], flags);
//         PopID();
//         PopItemWidth();
//         ++p_data;
//     }
//     PopID();

//     const char *label_end = FindRenderedTextEnd(label);
//     if (label != label_end)
//     {
//         SameLine(0, g.Style.ItemInnerSpacing.x);
//         TextEx(label, label_end);
//     }

//     EndGroup();
//     return value_changed;
// }

/// Shared by both MenuItem() overloads; `name` is the item's label and tooltip title.
static void menu_item(const Action &a, const std::string &name, bool include_name)
{
    if (a.needs_menu)
    {
        if (ImGui::BeginMenuEx(name.c_str(), a.icon.c_str(), a.enabled()))
        {
            a.callback();
            ImGui::EndMenu();
        }
    }
    else
    {
        if (ImGui::MenuItemEx(include_name ? name : a.icon, include_name ? a.icon : "",
                              ImGui::GetKeyChordNameTranslated(a.chord), a.p_selected, a.enabled()))
            a.callback();
        if (!include_name)
            ImGui::Tooltip(fmt::format("{}{}{}", name,
                                       a.chord ? fmt::format(" ({})", ImGui::GetKeyChordNameTranslated(a.chord)) : "",
                                       a.tooltip.empty() ? "" : fmt::format("\n\n{}", a.tooltip))
                               .c_str());
        else if (!a.tooltip.empty())
            ImGui::Tooltip(fmt::format("{}{}", a.tooltip.c_str(),
                                       a.chord ? fmt::format(" ({})", ImGui::GetKeyChordNameTranslated(a.chord)) : "")
                               .c_str());
    }
}

void MenuItem(const Action &a, bool include_name) { menu_item(a, a.names[0], include_name); }

void MenuItem(const Action &a, const std::string &label) { menu_item(a, label, true); }

void IconButton(const Action &a, bool include_name)
{
    const auto &name = a.names[0];
    ImGui::BeginDisabled(a.enabled() == false);

    if (include_name)
    {
        if (ImGui::IconButton(fmt::format("{} {}", a.icon, name).c_str(), a.p_selected, ImVec2(0, -1)))
            a.callback();
        if (a.chord)
            ImGui::Tooltip(fmt::format("({}){}", ImGui::GetKeyChordNameTranslated(a.chord),
                                       a.tooltip.empty() ? "" : fmt::format("\n\n{}", a.tooltip))
                               .c_str());
        else
            ImGui::Tooltip(fmt::format("{}", a.tooltip.empty() ? "" : fmt::format("{}", a.tooltip)).c_str());
    }
    else
    {
        if (ImGui::IconButton(fmt::format("{}##{}", a.icon, name).c_str(), a.p_selected))
            a.callback();
        if (a.chord)
            ImGui::Tooltip(fmt::format("{} ({}){}", name, ImGui::GetKeyChordNameTranslated(a.chord),
                                       a.tooltip.empty() ? "" : fmt::format("\n\n{}", a.tooltip))
                               .c_str());
        else
            ImGui::Tooltip(
                fmt::format("{}{}", name, a.tooltip.empty() ? "" : fmt::format("\n\n{}", a.tooltip)).c_str());
    }

    ImGui::EndDisabled();
}

void Checkbox(const Action &a)
{
    CompactCheckbox(a.names[0].c_str(), a.p_selected);
    if (!a.tooltip.empty() || a.chord)
    {
        string parenthesized_chord = a.chord ? fmt::format("({})", ImGui::GetKeyChordNameTranslated(a.chord)) : "";
        string tooltip             = fmt::format("{}{}", a.tooltip, parenthesized_chord);
        ImGui::Tooltip(tooltip.c_str());
    }
}

// the last frame a BeginModalDialog() dialog showed; AnyModalDialogOpen() also accepts the frame before, since we
// check shortcuts before drawing this frame's dialogs
static int s_modal_dialog_frame = -2;

namespace
{

/// A collapse arrow at \p pos, drawn like an ordinary window's, pointing according to \p folded.
bool FoldButton(ImGuiID id, const ImVec2 &pos, bool folded)
{
    ImGuiContext &g      = *GImGui;
    ImGuiWindow  *window = g.CurrentWindow;
    const ImRect  bb(pos, pos + ImVec2(g.FontSize, g.FontSize));
    const bool    clipped = !ImGui::ItemAdd(bb, id);
    bool          hovered, held;
    const bool    pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (clipped)
        return pressed;
    if (hovered || held)
        window->DrawList->AddRectFilled(
            bb.Min, bb.Max, ImGui::GetColorU32(held && hovered ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered));
    ImGui::RenderNavCursor(bb, id, ImGuiNavRenderCursorFlags_Compact);
    ImGui::RenderArrow(window->DrawList, bb.Min, ImGui::GetColorU32(ImGuiCol_Text),
                       folded ? ImGuiDir_Right : ImGuiDir_Down, 1.f);
    return pressed;
}

/// The coverage at \p p of a box with rounded corners, centered at the origin, after a Gaussian blur.
/**
    Along x, the blur of the box has a closed form, and we integrate it numerically along y. See Evan Wallace, "Fast
    Rounded Rectangle Shadows".
*/
float BlurredBox(float2 p, float2 half, float radius, float sigma)
{
    // the blur is negligible beyond three standard deviations
    const float lo = std::clamp(-3.f * sigma, p.y - half.y, p.y + half.y);
    const float hi = std::clamp(3.f * sigma, p.y - half.y, p.y + half.y);
    if (lo >= hi || std::abs(p.x) > half.x + 3.f * sigma)
        return 0.f;

    constexpr int k_samples = 8;
    const float   dy        = (hi - lo) / k_samples;
    const float   to_erf    = std::sqrt(0.5f) / sigma;
    float         sum       = 0.f;
    for (int i = 0; i < k_samples; ++i)
    {
        const float y    = lo + (i + 0.5f) * dy;
        const float into = std::max(0.f, std::abs(p.y - y) - (half.y - radius)); // how far this row is into the corners
        const float width = half.x - radius + std::sqrt(std::max(0.f, radius * radius - into * into));
        sum += std::exp(-0.5f * y * y / (sigma * sigma)) * 0.5f *
               (std::erf((p.x + width) * to_erf) - std::erf((p.x - width) * to_erf));
    }
    return sum * dy / (sigma * std::sqrt(2.f * IM_PI));
}

struct ShadowLayer
{
    float sigma, offset, opacity; ///< the first two in units of the font size
};

// A wide shadow shifted downward makes a window look raised, and a narrow one outlines its edge. The wide shadow of a
// popup is smaller than that of a dialog.
constexpr ShadowLayer k_dialog_shadow[] = {{1.9f, 1.5f, 0.6f}, {0.12f, 0.04f, 0.3f}};
constexpr ShadowLayer k_popup_shadow[]  = {{1.2f, 0.9f, 0.45f}, {0.12f, 0.04f, 0.3f}};

void draw_shadow(const ImGuiWindow *w, const ShadowLayer (&layers)[2])
{
    ImDrawList  *dl     = w->DrawList;
    const float  em     = GetFontSize();
    const ImRect box    = w->Rect();
    const float2 center = box.GetCenter(), half = 0.5f * float2{box.GetSize()};
    const float  radius = std::min(w->WindowRounding, std::min(half.x, half.y));
    const float  reach  = (3.f * layers[0].sigma + layers[0].offset) * em;

    // We draw a mesh of concentric rings around the window. A point of a ring is at a distance from the window's
    // outline, along the normal. We divide the sides as well as the corners, since the shadow fades toward the corners.
    struct Spoke
    { float2 base, normal; };
    std::vector<Spoke> spokes;
    const float2       inner = half - radius;
    constexpr int      k_arc = 12;
    for (int c = 0; c < 4; ++c)
    {
        // the corners in clockwise order on the screen, starting at the bottom right
        constexpr float k_sign[5][2] = {{1.f, 1.f}, {-1.f, 1.f}, {-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}};
        const float2    from         = float2{k_sign[c][0], k_sign[c][1]} * inner;
        const float2    to           = float2{k_sign[c + 1][0], k_sign[c + 1][1]} * inner;
        for (int i = 0; i <= k_arc; ++i)
        {
            const float a = 0.5f * IM_PI * (c + float(i) / k_arc);
            spokes.push_back({from, {std::cos(a), std::sin(a)}});
        }
        const int n = std::clamp(int(length(to - from) / (0.5f * layers[0].sigma * em)), 1, 48);
        for (int i = 1; i < n; ++i) spokes.push_back({lerp(from, to, float(i) / n), spokes.back().normal});
    }

    // The first ring is transparent and half a pixel inside the outline, which antialiases the edge. The rings after it
    // are closer together near the window, where the shadow changes most.
    constexpr int k_rings = 22;
    const int     n       = int(spokes.size());
    dl->PushClipRectFullScreen();
    dl->PrimReserve(6 * n * (k_rings - 1), n * k_rings);
    const ImDrawIdx first = ImDrawIdx(dl->_VtxCurrentIdx);
    const ImVec2    uv    = GetFontTexUvWhitePixel();
    for (int r = 0; r < k_rings; ++r)
    {
        const float t = float(r - 1) / (k_rings - 2);
        const float d = (r == 0 ? -0.5f : 0.5f) * dl->_FringeScale + (r == 0 ? 0.f : reach * t * t);
        for (const Spoke &s : spokes)
        {
            const float2 p     = s.base + (radius + d) * s.normal;
            float        clear = 1.f;
            for (const ShadowLayer &l : layers)
                clear *= 1.f - l.opacity * BlurredBox(p - float2{0.f, l.offset * em}, half, radius, l.sigma * em);
            const float alpha = r == 0 || r == k_rings - 1 ? 0.f : 1.f - clear;
            dl->PrimWriteVtx(center + p, uv, GetColorU32(ImVec4(0.f, 0.f, 0.f, alpha)));
        }
    }
    for (int r = 0; r + 1 < k_rings; ++r)
        for (int i = 0; i < n; ++i)
        {
            const int a = r * n + i, b = r * n + (i + 1) % n;
            for (int v : {a, b, b + n, a, b + n, a + n}) dl->PrimWriteIdx(ImDrawIdx(first + v));
        }
    dl->PopClipRect();
}

/// Where a window's storage has the last frame in which DrawWindowShadow() drew its shadow.
ImGuiID shadow_frame_id() { return ImHashStr("##shadow_frame"); }

} // namespace

void DrawWindowShadow()
{
    ImGuiWindow *w = GetCurrentWindow();
    draw_shadow(w, k_dialog_shadow);
    w->StateStorage.SetInt(shadow_frame_id(), GetFrameCount());
}

void DrawPopupShadows()
{
    for (const ImGuiWindow *w : GetCurrentContext()->Windows)
        if ((w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) && w->Active && !w->Hidden &&
            w->StateStorage.GetInt(shadow_frame_id(), -1) != GetFrameCount())
            draw_shadow(w, k_popup_shadow);
}

void SetNextDialogPos(const char *name, DialogPosition position, bool grow_from_center)
{
    const ImGuiViewport *viewport = ImGui::GetMainViewport();

    // several dialogs may call this in a frame, so we remember the frame of the change
    static ImVec2 s_size;
    static int    s_resized_frame = -1;
    if (s_size.x != viewport->Size.x || s_size.y != viewport->Size.y)
    {
        s_size          = viewport->Size;
        s_resized_frame = ImGui::GetFrameCount();
    }
    const ImGuiCond cond = s_resized_frame == ImGui::GetFrameCount() ? ImGuiCond_Always : ImGuiCond_Appearing;

    const ImGuiWindow *window = ImGui::FindWindowByName(name);
    if (position != DialogPosition::None && cond == ImGuiCond_Appearing && window && window->WasActive &&
        !window->Hidden)
    {
        if (window->Pos.y < viewport->Pos.y)
            ImGui::SetNextWindowPos(ImVec2(window->Pos.x, viewport->Pos.y));
        else if (grow_from_center)
            ImGui::SetNextWindowPos(window->Rect().GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        return;
    }

    switch (position)
    {
    case DialogPosition::TopCenter:
        ImGui::SetNextWindowPos(ImVec2(viewport->GetCenter().x, viewport->Pos.y + 5.f * HelloImGui::EmSize()), cond,
                                ImVec2(0.5f, 0.0f));
        break;
    case DialogPosition::Center: ImGui::SetNextWindowPos(viewport->GetCenter(), cond, ImVec2(0.5f, 0.5f)); break;
    case DialogPosition::None: break;
    }
}

bool BeginModalDialog(const char *title, bool &open, DialogPosition position, ImGuiWindowFlags flags, bool *folded,
                      bool closable)
{
    // HelloImGui renders a few frames to compute sizes before the first real frame, so we delay opening a dialog
    // until then.
    if (open && ImGui::GetFrameCount() > 2)
    {
        ImGui::OpenPopup(title);
        open = false;
        if (folded)
            *folded = false; // a dialog always opens unfolded
    }

    // A dialog that can fold keeps its title bar in place when its height changes.
    SetNextDialogPos(title, position, position == DialogPosition::Center && !folded);

    // When folded, the dialog keeps its width and shrinks to its title bar, as a collapsed window does, apart from
    // the strip below it that Dear ImGui keeps for the rounded corners. We keep the unfolded width: a zero width
    // would refit the dialog to its contents each frame, and without auto-resizing those contents size their
    // sliders from the window's width instead of the font's. A collapsed window is exempt from the style's minimum
    // height, so we lower the dialog's minimum to the title bar.
    const bool fold = folded && *folded;
    if (fold)
    {
        flags &= ~ImGuiWindowFlags_AlwaysAutoResize;
        flags |= ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar;
        const ImGuiWindow *window = ImGui::FindWindowByName(title);
        ImGui::SetNextWindowSize(ImVec2(window ? window->Size.x : 0.f, ImGui::GetFrameHeight()));
        ImGui::PushStyleVarY(ImGuiStyleVar_WindowMinSize, ImGui::GetFrameHeight());
    }

    // Dear ImGui draws the close button and closes the popup when it is pressed
    bool       keep_open = true;
    const bool shown     = ImGui::BeginPopupModal(title, closable ? &keep_open : nullptr, flags);
    if (fold)
        ImGui::PopStyleVar();
    if (shown)
    {
        s_modal_dialog_frame = ImGui::GetFrameCount();
        DrawWindowShadow();
        if (folded)
        {
            // where Dear ImGui puts an ordinary window's collapse arrow, in the title bar, outside the content's clip;
            // when on the right, it is left of the close button
            ImGuiWindow      *window = ImGui::GetCurrentWindow();
            const ImRect      bar    = window->TitleBarRect();
            const ImGuiStyle &style  = ImGui::GetStyle();
            const float       button = ImGui::GetFontSize();
            const float       right =
                bar.Max.x - style.FramePadding.x - button - (closable ? button + style.ItemInnerSpacing.x : 0.f);
            const ImVec2 pos =
                ImVec2(style.WindowMenuButtonPosition == ImGuiDir_Left ? bar.Min.x + style.FramePadding.x : right,
                       bar.Min.y + style.FramePadding.y);
            ImGui::PushClipRect(bar.Min, bar.Max, false);
            if (FoldButton(window->GetID("#FOLD"), pos, *folded))
                *folded = !*folded;
            ImGui::PopClipRect();
        }
    }
    return shown;
}

bool AnyModalDialogOpen() { return ImGui::GetFrameCount() - s_modal_dialog_frame <= 1; }

void RowSpan::take()
{
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();

    right = ImMax(right, mx.x);

    const float y = 0.5f * (mn.y + mx.y);
    if (count++ == 0)
        first = y;
    last = y;
}

bool RowBracketButton(const char *icon, const RowSpan &rows, bool bracketed, const char *tooltip)
{
    if (rows.count < 2)
        return false;

    const float gap   = ImGui::GetStyle().ItemInnerSpacing.x;
    const float reach = 0.5f * HelloImGui::EmSize();
    const float x0 = rows.right + gap, x1 = x0 + reach;

    // we restore the cursor afterwards, since the rows are already laid out and the items after them should
    // start at the usual position
    const ImVec2 restore = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(x1 + gap, 0.5f * (rows.first + rows.last) - 0.5f * ImGui::GetFrameHeight()));

    const bool pressed = ImGui::Button(icon);
    if (tooltip && tooltip[0])
        Tooltip(tooltip);

    ImGui::SetCursorScreenPos(restore);

    // whole while the rows are linked, and broken in its middle third while they are not, like the chain icon
    auto       *dl  = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
    dl->AddLine(ImVec2(x0, rows.first), ImVec2(x1, rows.first), col);
    dl->AddLine(ImVec2(x1, rows.last), ImVec2(x0, rows.last), col);
    if (bracketed)
        dl->AddLine(ImVec2(x1, rows.first), ImVec2(x1, rows.last), col);
    else
    {
        const float third = (rows.last - rows.first) / 3.f;
        dl->AddLine(ImVec2(x1, rows.first), ImVec2(x1, rows.first + third), col);
        dl->AddLine(ImVec2(x1, rows.last - third), ImVec2(x1, rows.last), col);
    }

    return pressed;
}

FillsWidth::FillsWidth()
{
    const ImGuiWindow *window = ImGui::GetCurrentWindow();
    m_max_x                   = window->DC.CursorMaxPos.x;
    m_ideal_x                 = window->DC.IdealMaxPos.x;
}

FillsWidth::~FillsWidth()
{
    // the extents an auto-resizing window is sized from, as they were before the scope; only horizontally, so
    // the items still add their height
    ImGuiWindow *window       = ImGui::GetCurrentWindow();
    window->DC.CursorMaxPos.x = m_max_x;
    window->DC.IdealMaxPos.x  = m_ideal_x;
}

void TextWrappedToWidth(const char *text)
{
    FillsWidth fill;
    ImGui::TextWrapped("%s", text);
}

RightAligned::RightAligned(float width)
{
    const ImGuiWindow *window = ImGui::GetCurrentWindow();
    m_max_x                   = window->DC.CursorMaxPos.x;
    m_ideal_x                 = window->DC.IdealMaxPos.x;
    m_natural_right           = window->DC.CursorPos.x + width;
    if (const float indent = ImGui::GetContentRegionAvail().x - width; indent > 0.f)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
}

RightAligned::~RightAligned()
{
    ImGuiWindow *window       = ImGui::GetCurrentWindow();
    window->DC.CursorMaxPos.x = ImMax(m_max_x, m_natural_right);
    window->DC.IdealMaxPos.x  = ImMax(m_ideal_x, m_natural_right);
}

DialogResult DialogButtons(const char *confirm_label, const char *cancel_label, bool use_shortcuts,
                           bool confirm_enabled)
{
    DialogResult result = DialogResult::None;

    // Enter confirms and Escape cancels regardless of other state, so the user can finish a dialog opened from
    // the command palette without the mouse. Neither requires keyboard navigation to be idle, since opening a
    // dialog from the palette leaves it active. There are two exceptions. In an item being edited, Enter commits
    // the field, and the next press applies the dialog. On a button reached by keyboard navigation, Enter
    // activates that button, so activating Cancel this way does not also confirm.
    const bool editing = ImGui::IsAnyItemActive();

    // Without a size, Dear ImGui fits each button to its label (text size + FramePadding*2), so a long label
    // like "Reset options to defaults" is not clipped. We right-align the pair by measuring both buttons
    // instead of using a fixed offset.
    const ImGuiStyle &style = ImGui::GetStyle();
    const float       width = ImGui::CalcTextSize(cancel_label).x + ImGui::CalcTextSize(confirm_label).x +
                        4.f * style.FramePadding.x + style.ItemSpacing.x;

    // at the trailing edge of the content, which in an auto-resizing dialog is as wide as its widest row, so the
    // buttons end where the controls above them do, without setting the dialog's width
    RightAligned right(width);

    const bool cancel_pressed = ImGui::Button(cancel_label);
    if (cancel_pressed ||
        (use_shortcuts && (ImGui::Shortcut(ImGuiKey_Escape) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Period))))
        result = DialogResult::Cancel;

    ImGui::SameLine();

    ImGui::BeginDisabled(!confirm_enabled);
    const bool confirm_pressed = ImGui::Button(confirm_label);
    if (confirm_pressed || (confirm_enabled && use_shortcuts && !editing && !cancel_pressed &&
                            (ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_KeypadEnter) ||
                             ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Enter))))
        result = DialogResult::Confirm;
    ImGui::EndDisabled();

    return result;
}

DialogResult ConfirmDialog(const char *title, bool &open, const char *message, const char *confirm_label,
                           DialogPosition position)
{
    DialogResult result = DialogResult::None;
    if (BeginModalDialog(title, open, position))
    {
        // wrapped at a preferred width, which a short message falls short of and the window then shrinks to
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + HelloImGui::EmSize(30.f));
        ImGui::TextUnformatted(message);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();

        result = DialogButtons(confirm_label);
        if (result != DialogResult::None)
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }
    return result;
}

void Tooltip(const char *description, bool questionMark /*= false*/, float wrap /*=-1.f*/)
{
    if (questionMark)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(ICON_MY_ABOUT);
    }

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | (questionMark ? 0 : ImGuiHoveredFlags_DelayNormal)))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(wrap < 0.f ? HelloImGui::EmSize(35.f) : wrap);
        ImGui::TextUnformatted(description);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void Tooltip(const char *description, const std::function<void()> &more)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(HelloImGui::EmSize(35.f));
        ImGui::TextUnformatted(description);
        ImGui::PopTextWrapPos();
        if (more)
            more();
        ImGui::EndTooltip();
    }
}

/// Draw a line for each option in a tooltip, with its name in bold.
static void option_lines(std::initializer_list<std::pair<const char *, const char *>> options)
{
    ImGui::PushTextWrapPos(HelloImGui::EmSize(35.f));
    for (const auto &[name, what] : options)
    {
        ImGui::PushFont(hdrview()->font("sans bold"), 0.f);
        ImGui::Text("%s:", name);
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextUnformatted(what);
    }
    ImGui::PopTextWrapPos();
}

void OptionsTooltip(const char *description, std::initializer_list<std::pair<const char *, const char *>> options)
{
    Tooltip(description, [&options] { option_lines(options); });
}

// Beginning the Property Editor
bool PE::Begin(const char *label, ImGuiTableFlags flag)
{
    // ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
    bool result = ImGui::BeginTable(label, 2, flag);
    // if (!result)
    //     ImGui::PopStyleVar();
    return result;
}

// Ending the Editor
void PE::End()
{
    ImGui::EndTable();
    // ImGui::PopStyleVar();
}

// adapted from imgui_internal: currently only needed to remove the tooltip at the end
// align_x: 0.0f = left, 0.5f = center, 1.0f = right.
// size_x : 0.0f = shortcut for GetContentRegionAvail().x
// FIXME-WIP: Works but API is likely to be reworked. This is designed for 1 item on the line. (#7024)
void TextAlignedV2(float align_x, float size_x, const char *fmt, va_list args)
{
    ImGuiWindow *window = GetCurrentWindow();
    if (window->SkipItems)
        return;

    const char *text, *text_end;
    ImFormatStringToTempBufferV(&text, &text_end, fmt, args);
    const ImVec2 text_size = CalcTextSize(text, text_end);
    size_x                 = CalcItemSize(ImVec2(size_x, 0.0f), 0.0f, text_size.y).x;

    ImVec2 pos(window->DC.CursorPos.x, window->DC.CursorPos.y + window->DC.CurrLineTextBaseOffset);
    ImVec2 pos_max(pos.x + size_x, window->ClipRect.Max.y);
    ImVec2 size(ImMin(size_x, text_size.x), text_size.y);
    window->DC.CursorMaxPos.x = ImMax(window->DC.CursorMaxPos.x, pos.x + text_size.x);
    window->DC.IdealMaxPos.x  = ImMax(window->DC.IdealMaxPos.x, pos.x + text_size.x);
    if (align_x > 0.0f && text_size.x < size_x)
        pos.x += ImTrunc((size_x - text_size.x) * align_x);
    // RenderTextClipped(pos, pos_max, text, text_end, &text_size);
    RenderTextEllipsis(window->DrawList, pos, pos_max, pos_max.x, text, text_end, &text_size);

    const ImVec2 backup_max_pos = window->DC.CursorMaxPos;
    ItemSize(size);
    ItemAdd(ImRect(pos, pos + size), 0);
    window->DC.CursorMaxPos.x =
        backup_max_pos.x; // Cancel out extending content size because right-aligned text would otherwise mess it up.
}

void TextAligned2(float align_x, float size_x, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    TextAlignedV2(align_x, size_x, fmt, args);
    va_end(args);
}

float PE::ColumnWidth(int column_n)
{
    const ImGuiTable *table = ImGui::GetCurrentTable();
    return table && column_n < table->ColumnsCount ? table->Columns[column_n].WidthGiven : 0.f;
}

static ImVector<ImFont *> g_pe_label_fonts;

void PE::PushLabelFont(ImFont *font) { g_pe_label_fonts.push_back(font); }
void PE::PopLabelFont()
{
    IM_ASSERT(!g_pe_label_fonts.empty() && "PE::PopLabelFont() without a matching PE::PushLabelFont()");
    g_pe_label_fonts.pop_back();
}

// Pushes the current label font, if any; returns whether a matching ImGui::PopFont() is needed.
static bool PushPELabelFont()
{
    ImFont *font = g_pe_label_fonts.empty() ? nullptr : g_pe_label_fonts.back();
    if (font)
        ImGui::PushFont(font, 0.f);
    return font != nullptr;
}

// Generic entry, the lambda function should return true if the widget changed
bool PE::Entry(const std::string &property_name, const std::function<bool()> &content_fct, const std::string &tooltip,
               const std::function<void()> &tooltip_more)
{
    ImGui::PushID(property_name.c_str());
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    bool pop_font = PushPELabelFont();
    ImGui::TextAligned2(0.f, -FLT_MIN, "%s", property_name.c_str());
    // ImGui::TextUnformatted(property_name.c_str());
    if (pop_font)
        ImGui::PopFont();
    if (tooltip_more)
        Tooltip(tooltip.c_str(), tooltip_more);
    else if (!tooltip.empty())
        Tooltip(tooltip.c_str());
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool result = content_fct();
    ImGui::PopID();
    return result; // returning if the widget changed
}

bool PE::Combo(const std::string &property_name, int *current_item,
               std::initializer_list<std::pair<const char *, const char *>> options, const std::string &tooltip)
{
    return Entry(
        property_name,
        [&]
        {
            return ImGui::Combo(
                "##hidden", current_item, [](void *data, int i)
                { return static_cast<const std::pair<const char *, const char *> *>(data)[i].first; },
                const_cast<std::pair<const char *, const char *> *>(options.begin()), int(options.size()));
        },
        tooltip, [&options] { option_lines(options); });
}

bool PE::TreeNode(const char *name, ImGuiTreeNodeFlags flags)
{
    ImGui::PushID(name);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    auto ret = ImGui::TreeNodeEx("##tree node arrow",
                                 ImGuiTreeNodeFlags_SpanFullWidth | flags); // | ImGuiTreeNodeFlags_SpanAllColumns);
    ImGui::SameLine(0.f, 0.f);
    bool pop_font = PushPELabelFont();
    ImGui::TextAligned2(0.f, -FLT_MIN, "%s", name);
    if (pop_font)
        ImGui::PopFont();

    if (!ret)
        ImGui::PopID();
    return ret;
}
void PE::TreePop()
{
    ImGui::TreePop();
    ImGui::PopID();
}

void PE::Hyperlink(const char *name, const char *desc, const char *url /*= nullptr*/)
{
    ImGui::PushID(name);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();

    ImGui::AlignCursor(name, 1.f);
    ImGui::PushFont(hdrview()->font("sans bold"), ImGui::GetStyle().FontSizeBase);
    ImGui::HyperlinkText(name, url);
    ImGui::PopFont();
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::TextUnformatted(desc);
    ImGui::PopID();
}

void PE::WrappedText(const string &property_name, const string &value, const string &tooltip, ImFont *font,
                     float wrap_em, const std::function<void()> &tooltip_more)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 0.f));
    PE::Entry(
        property_name,
        [&]
        {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
            ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 1),
                                                ImVec2(FLT_MAX, ImGui::GetTextLineHeightWithSpacing() * 10));
            if (ImGui::BeginChild("ResizableChild", ImVec2(-FLT_MIN, 0.f), ImGuiChildFlags_AutoResizeY))
            {
                ImGui::PushTextWrapPos(wrap_em); // wrap_em==0.f: wrap to end of window/column
                ImGui::AlignTextToFramePadding();

                ImGui::PushFont(font, ImGui::GetStyle().FontSizeBase);
                ImGui::TextUnformatted(value);
                ImGui::PopFont();

                ImGui::PopTextWrapPos();

                Tooltip("Click to copy to clipboard.");
                if (ImGui::IsItemClicked())
                    ImGui::SetClipboardText(value.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
            ImGui::PopStyleColor();
            ImGui::EndChild();

            return false; // no change
        },
        tooltip, tooltip_more);
    ImGui::PopStyleVar();
}

} // namespace ImGui

namespace ImGui
{

namespace
{
/// The plot's width this frame, and the height to add to it so that the plot area is square.
/**
    The correction depends on the style, not on any one plot, so both dialogs share it, and we measure it once.
    Only one plot is open between BeginToneCurvePlot() and EndToneCurvePlot(), as in ImPlot itself.
*/
float s_tone_width = 0.f;
float s_tone_extra = 0.f;

/// Whether \p p is inside the open plot's area.
bool in_tone_plot(ImVec2 p)
{
    const ImVec2 pos = ImPlot::GetPlotPos(), size = ImPlot::GetPlotSize();
    return p.x >= pos.x && p.x <= pos.x + size.x && p.y >= pos.y && p.y <= pos.y + size.y;
}

/// \p screen in the plot's own coordinates, clamped to the square the axes are locked to.
float2 tone_plot_pos(ImVec2 screen)
{
    const ImPlotPoint p = ImPlot::PixelsToPlot(screen);
    return float2{std::clamp(float(p.x), ToneCurveMin, ToneCurveMax),
                  std::clamp(float(p.y), ToneCurveMin, ToneCurveMax)};
}
} // namespace

bool PlotDragLineX(int id, double *x, const ImVec4 &color, float thickness, int flags, bool *clicked)
{
    // the placement Dear ImGui used before version 1.93, which centers a stroke
    ImDrawList *draw_list = ImPlot::GetPlotDrawList();
    draw_list->PushDrawFlag(ImDrawFlags_StrokeLegacy, true);
    const bool dragged = ImPlot::DragLineX(id, x, color, thickness, flags, clicked);
    draw_list->PopDrawFlag();
    return dragged;
}

bool PlotDragLineY(int id, double *y, const ImVec4 &color, float thickness, int flags, bool *clicked)
{
    ImDrawList *draw_list = ImPlot::GetPlotDrawList();
    draw_list->PushDrawFlag(ImDrawFlags_StrokeLegacy, true);
    const bool dragged = ImPlot::DragLineY(id, y, color, thickness, flags, clicked);
    draw_list->PopDrawFlag();
    return dragged;
}

bool BeginToneCurvePlot(const char *id, bool draggable)
{
    // as wide as the sliders beneath it, and tall enough for the plot area to be square
    s_tone_width = ImGui::CalcItemWidth();

    // NoInputs, because ToneCurveDrag() reads the mouse to drag the curve. Without it, ImPlot treats the same
    // drag as a pan, finds both axes locked, and shows the not-allowed cursor.
    if (!ImPlot::BeginPlot(id, ImVec2(s_tone_width, s_tone_width + s_tone_extra),
                           ImPlotFlags_NoTitle | ImPlotFlags_NoLegend | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect |
                               ImPlotFlags_NoInputs))
        return false;

    const ImPlotAxisFlags axes = ImPlotAxisFlags_NoLabel | ImPlotAxisFlags_NoMenus | ImPlotAxisFlags_Lock;
    ImPlot::SetupAxes(nullptr, nullptr, axes, axes);

    // the same ticks on both axes, since both show a level
    ImPlot::SetupAxisTicks(ImAxis_X1, 0.0, 1.0, 5);
    ImPlot::SetupAxisTicks(ImAxis_Y1, 0.0, 1.0, 5);

    // fixed, so a steep curve exits through the top and bottom instead of the axes expanding to fit it
    ImPlot::SetupAxesLimits(ToneCurveMin, ToneCurveMax, ToneCurveMin, ToneCurveMax, ImPlotCond_Always);

    // Behind the curves, we draw the [0,1] square bounded by black and white, shaded and outlined, and the dashed
    // diagonal of the identity curve. We draw them faintly in the text color, so they are visible in any theme.
    ImPlot::SetupFinish();
    {
        ImDrawList  *dl = ImPlot::GetPlotDrawList();
        const ImVec2 lo = ImPlot::PlotToPixels(0.0, 0.0), hi = ImPlot::PlotToPixels(1.0, 1.0);
        const ImVec2 from = ImPlot::PlotToPixels(ToneCurveMin, ToneCurveMin);
        const ImVec2 to   = ImPlot::PlotToPixels(ToneCurveMax, ToneCurveMax);
        ImPlot::PushPlotClipRect();
        dl->AddRectFilled(ImVec2(lo.x, hi.y), ImVec2(hi.x, lo.y), ImGui::GetColorU32(ImGuiCol_Text, 0.06f));
        dl->AddRect(ImVec2(lo.x, hi.y), ImVec2(hi.x, lo.y), ImGui::GetColorU32(ImGuiCol_Text, 0.25f));
        const float2 diagonal[] = {from, to};
        AddDashedPolyline(dl, diagonal, 2, ImGui::GetColorU32(ImGuiCol_Text, 0.3f), false, 1.f,
                          HelloImGui::EmSize(0.3f));
        ImPlot::PopPlotClipRect();
    }

    // show that the curve can be dragged, also while it is dragged and the cursor has left the plot
    if (draggable && (ImGui::IsWindowHovered() ? in_tone_plot(ImGui::GetIO().MousePos)
                                               : ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                                                     in_tone_plot(ImGui::GetIO().MouseClickedPos[0])))
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    return true;
}

void ToneCurve(const char *name, const float *ys, ImVec4 color, float weight)
{
    float xs[ToneCurveSamples];
    for (int i = 0; i < ToneCurveSamples; ++i) xs[i] = ToneCurveX(i);

    ImPlotSpec spec;
    spec.LineWeight = weight;
    spec.LineColor  = color;
    ImPlot::PlotLine(name, xs, ys, ToneCurveSamples, spec);
}

void ToneCurveMarkerX(const char *name, float value, ImVec4 color)
{
    const float xs[2] = {value, value};
    const float ys[2] = {ToneCurveMin, ToneCurveMax};

    ImPlotSpec spec;
    spec.LineWeight = 1.f;
    spec.LineColor  = color;
    ImPlot::PlotLine(name, xs, ys, 2, spec);
}

void ToneCurveHandle(float2 at, ImVec4 color)
{
    const float xs[1] = {at.x};
    const float ys[1] = {at.y};

    ImPlotSpec spec;
    spec.Marker          = ImPlotMarker_Circle;
    spec.MarkerSize      = 4.f;
    spec.MarkerFillColor = color;
    spec.MarkerLineColor = color;
    ImPlot::PlotScatter("handle", xs, ys, 1, spec);
}

bool ToneCurveDrag(float2 &position, float2 *pressed_at)
{
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return false;

    // ImGui records where each button was pressed, so we test that point to decide whether this drag belongs to
    // the plot, instead of storing state across frames
    const ImVec2 began = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    if (!in_tone_plot(began))
        return false;

    position = tone_plot_pos(ImGui::GetIO().MousePos);
    if (pressed_at)
        *pressed_at = tone_plot_pos(began);
    return true;
}

void EndToneCurvePlot()
{
    // Squaring the plot area usually reduces the height, because the tick labels at the left are wider than those at
    // the bottom are tall. The correction may therefore be negative.
    const ImVec2 area = ImPlot::GetPlotSize();
    if (area.x > 0.f && area.y > 0.f)
        s_tone_extra = std::clamp(s_tone_extra + (area.x - area.y), -0.5f * s_tone_width, s_tone_width);

    ImPlot::EndPlot();
}

} // namespace ImGui
