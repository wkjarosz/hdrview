#pragma once

#include "common.h"
#include "fwd.h"

#include "box.h"

#include <spdlog/sinks/dup_filter_sink.h>
#include <spdlog/spdlog.h>

#include "imgui.h"
#include "ringbuffer_color_sink.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ImGui
{

struct ScopedFont : ScopeGuard<std::function<void()>>
{
public:
    explicit ScopedFont(ImFont *font, float font_size_base_unscaled) : ScopeGuard([]() { ImGui::PopFont(); })
    {
        ImGui::PushFont(font, font_size_base_unscaled);
    }

    ScopedFont(ScopedFont &&)                 = delete;
    ScopedFont &operator=(ScopedFont &&)      = delete;
    ScopedFont(const ScopedFont &)            = delete;
    ScopedFont &operator=(const ScopedFont &) = delete;
};

class SpdLogWindow
{
public:
    using BadgeState = spdlog::sinks::ringbuffer_color_sink_mt::BadgeState;

    SpdLogWindow(int max_items = 1024);

    void draw(ImFont *console_font = nullptr, float size = 0.f);

    std::shared_ptr<spdlog::sinks::dup_filter_sink_mt> &sink() { return m_filter_sink; }

    /// set the pattern of the underlying spdlog sink.
    /**
        This also adds the custom flag %*, which shows the log level icon.
    */
    void set_pattern(const std::string &pattern);

    void clear();

    /// The level below which the window discards messages.
    spdlog::level::level_enum level() const { return m_ringbuffer_sink->level(); }
    /// Discard messages below \p level; SetLogVerbosity() also sets the console's level.
    void set_level(spdlog::level::level_enum level);

    void  set_level_color(spdlog::level::level_enum level, ImU32 color);
    /// The color of \p level's messages, adjusted to be readable on the style color \p background.
    ImU32 get_level_color(spdlog::level::level_enum level, ImGuiCol background = ImGuiCol_FrameBg);

    /// snapshot of the highest-severity activity logged since the last mark_log_seen()
    BadgeState badge_state() { return m_ringbuffer_sink->badge_state(); }
    /// clears the badge state; called when this window regains focus
    void mark_log_seen() { m_ringbuffer_sink->mark_badge_seen(); }

    /// scrolls the log view to the item with the given seq (see ringbuffer_color_sink::LogItem::seq) on the next draw()
    void scroll_to(uint64_t seq) { m_scroll_to_seq = seq; }

protected:
    std::shared_ptr<spdlog::sinks::dup_filter_sink_mt>       m_filter_sink;
    std::shared_ptr<spdlog::sinks::ringbuffer_color_sink_mt> m_ringbuffer_sink;
    std::array<ImU32, spdlog::level::n_levels>               m_level_colors;
    ImGuiTextFilter                                          m_filter;
    bool                                                     m_auto_scroll = true;
    bool                                                     m_wrap_text   = false;
    std::optional<uint64_t>                                  m_scroll_to_seq;
};

// reference to a global SpdLogWindow instance
SpdLogWindow &GlobalSpdLogWindow();

/// The verbosity when neither the command line nor the saved settings specify one.
inline constexpr spdlog::level::level_enum DefaultLogVerbosity = spdlog::level::info;
/// The level below which the console and the log window discard messages.
spdlog::level::level_enum LogVerbosity();
/// Discard log messages below \p level, in the console and the log window alike.
void SetLogVerbosity(spdlog::level::level_enum level);

// icon representing a given spdlog level, from the app's active icon set
const char *LogLevelIcon(spdlog::level::level_enum level);

/// \p color, or if its contrast with \p background is below 2.25 to 1, a mix with \p text that reaches that.
ImVec4 ReadableColor(const ImVec4 &color, const ImVec4 &background, const ImVec4 &text);

/// The flags of every table that is a panel's list: an outer border, striped rows, and scrolling inside the border.
constexpr ImGuiTableFlags ListTableFlags = ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingFixedFit |
                                           ImGuiTableFlags_BordersOuter | ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_ScrollY;

ImVec2 IconSize();
ImVec2 IconButtonSize();

/// Give the next item, a text filter, the width that the items after it on the same row leave free.
/**
    \p after is the width of those items, with the spacing before each one. The filter has a minimum width, so in a
    narrow window the last items of the row are cut off.
*/
void SetNextFilterWidth(float after);

/// Exclude what is cut off at the window's right edge from its content size, so that the window does not scroll to it.
void IgnoreContentWidth();

/// A square button that shows an icon; with \p v, a toggle, filled with ImGuiCol_ButtonActive while it is on.
bool   IconButton(const char *icon, bool *v = nullptr, const ImVec2 &size = ImVec2(-1, -1));

/// An option of ChoiceButtons().
struct Choice
{
    /// Draws an icon in a color, within the box between two corners.
    using DrawIcon = std::function<void(ImDrawList *, float2, float2, ImU32)>;

    const char *label;               ///< The text or icon on the button
    const char *tooltip   = nullptr; ///< The button's tooltip, or null for none
    bool        enabled   = true;    ///< Whether the user can select it
    DrawIcon    draw_icon = nullptr; ///< The button's icon, for a \p label whose text is hidden by "##"
};

/// An icon that plots \p f, which maps [0, 1] to [0, 1].
Choice::DrawIcon PlotIcon(std::function<float(float)> f);

/// A row of touching buttons for selecting one of several options; the button of option \p current is on.
/**
    \param label   Drawn after the row unless it starts with "##"; it scopes the IDs of the buttons, which are their
                   own labels
    \param current The index of the selected option
    \param choices The options, from left to right
    \param width   The width of the row, or 0 to fit the labels. All labels get the same padding.
    \return        Whether the user changed \p current
*/
bool ChoiceButtons(const char *label, int &current, const std::vector<Choice> &choices, float width = 0.f);

/// ChoiceButtons() for two icons, as wide as two icon buttons: \p second is whether the second one is on.
bool IconSwitch(const char *id, bool &second, const char *const (&icons)[2], const char *const (&tooltips)[2]);

// A button with no background or border at rest (only a hover and press highlight), sized to fit its label
// instead of a fixed square like IconButton. `active` fills the resting state with ImGuiCol_ButtonActive to show it
// as toggled on, without affecting the return value.
bool FlatButton(const char *label, bool active = false, const ImVec2 &size = ImVec2(0, 0));

/// Options for a ColorSwatch() beyond the color it edits.
struct ColorSwatchOptions
{
    ImGuiColorEditFlags   picker_flags = ImGuiColorEditFlags_AlphaBar;
    const ImVec4         *shown        = nullptr; ///< The color to draw, when it differs from the edited one
    const char           *tooltip      = nullptr; ///< Shown instead of Dear ImGui's readout of the color
    float                *exposure     = nullptr; ///< An exposure in stops, edited with a slider below the picker
};

/// A square color swatch of a stated size, opening a picker when clicked.
/**
    ColorEdit4's own swatch is always one frame tall, too tall to pair two of them in a control that lines up
    with the widgets beside it.
*/
bool ColorSwatch(const char *id, float4 &color, float size, const ColorSwatchOptions &options = {});

/// Stroke and fill as one control, the way an illustration tool shows them.
/**
    We draw the fill in front and the stroke behind it as a ring. The overlap distinguishes the two, so neither
    needs a label. The control is one frame tall, so it fits on a line with ordinary widgets.
*/
bool StrokeFillSwatches(const char *id, float4 &stroke, float4 &fill);

/// A simple abstraction for a GUI action, which can be shown as a menu item, button, Checkbox, etc.
struct Action
{
    std::vector<std::string> names; // first element is primary name, rest are aliases
    std::string              icon       = "";
    ImGuiKeyChord            chord      = ImGuiKey_None;
    ImGuiInputFlags          flags      = ImGuiInputFlags_None;
    std::function<void()>    callback   = []() { return; };
    std::function<bool()>    enabled    = []() { return true; };
    bool                     needs_menu = false;
    bool                    *p_selected = nullptr;
    std::string              tooltip    = "";
    int                      last_used  = 0; // incremented whenever the action is used
};

void MenuItem(const Action &a, bool inlude_name = true);
/// MenuItem() with an explicit label instead of the action's name.
/**
    This is for an item whose text depends on state outside the action ("Undo Rotate 90 degrees clockwise").
    The registry and the command palette identify the action by its name, so the name stays fixed.
*/
void MenuItem(const Action &a, const std::string &label);
void IconButton(const Action &a, bool include_name = false);
void Checkbox(const Action &a);

// ===== Modal dialog helpers =====
// Shared code for HDRViewApp's modal dialogs: a shell that calls OpenPopup on request, and a Cancel/Confirm
// footer. ConfirmDialog uses both for simple yes/no prompts; dialogs with custom bodies use them separately
// (see e.g. HDRViewApp::draw_save_dialog and draw_confirm_load_session_dialog).

enum class DialogPosition
{
    TopCenter, ///< centered horizontally, near the top of the viewport
    Center,    ///< centered both horizontally and vertically in the viewport
    None       ///< no positioning; the caller may call SetNextWindowPos/SetNextWindowSize
};

/// Draw a dialog's soft shadow around the current window, over whatever is behind it.
void DrawWindowShadow();

/// Draw a smaller shadow around every tooltip, menu and other popup without one. Call it after the whole GUI.
void DrawPopupShadows();

/// Position the next window, called \p name, when it appears and whenever the size of the app's window changes.
/**
    While the user drags the window, we stop it at the top edge of the viewport. Above that, its draggable part would
    be out of reach.

    With \p grow_from_center, a change in the window's own size leaves its center in place instead of its top edge.
*/
void SetNextDialogPos(const char *name, DialogPosition position, bool grow_from_center = false);

/// Begin a modal dialog, opening it on request and positioning it, as ImGui::BeginPopupModal() does.
/**
    This calls ImGui::OpenPopup(title) in the frame \p open becomes true (after HelloImGui's startup frames, so a
    dialog can be open at startup), resets \p open, applies \p position, and then calls ImGui::BeginPopupModal().
    Call ImGui::EndPopup() only when this returns true, as with BeginPopupModal().

    With \p folded, the title bar also has the collapse arrow of an ordinary window, which Dear ImGui omits from a
    modal, and folding shows only the title bar. The contents still run while hidden, so their per-frame work
    continues.

    With \p closable, the title bar also has a close button, which closes the dialog without running its contents.
    A dialog whose Cancel does more than close can detect this case: the dialog was open before the call
    (ImGui::IsPopupOpen()) and this returns false.
*/
bool BeginModalDialog(const char *title, bool &open, DialogPosition position = DialogPosition::TopCenter,
                      ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize, bool *folded = nullptr,
                      bool closable = false);

/// Whether a BeginModalDialog() dialog showed this frame or the last, for UI that should pause behind one.
bool AnyModalDialogOpen();

/// A scope whose items adopt the window's width instead of setting it.
/**
    This is for items sized to the remaining space, such as wrapped text or a strip as wide as the window. In an
    auto-resizing window such an item is as wide as the window, so without this scope the window could not shrink
    to fit the rest of its contents.
*/
class FillsWidth
{
public:
    FillsWidth();
    ~FillsWidth();
    FillsWidth(const FillsWidth &)            = delete;
    FillsWidth &operator=(const FillsWidth &) = delete;

private:
    float m_max_x, m_ideal_x;
};

/// Text wrapped at the window's width, without preventing an auto-resizing window from shrinking.
void TextWrappedToWidth(const char *text);

/// A scope whose items, \p width wide, end at the window's right edge but add only their own width to it.
/**
    We indent the cursor so that the items end at the edge, but size the window as if they started at the original
    cursor position, so they do not prevent an auto-resizing window from shrinking.
*/
class RightAligned
{
public:
    explicit RightAligned(float width);
    ~RightAligned();
    RightAligned(const RightAligned &)            = delete;
    RightAligned &operator=(const RightAligned &) = delete;

private:
    float m_max_x, m_ideal_x, m_natural_right;
};

enum class DialogResult
{
    None,
    Cancel,
    Confirm
};

// Draws a Cancel/<confirm_label> button pair on one line. With use_shortcuts, Escape or Ctrl+. also trigger
// Cancel and Ctrl+Enter triggers Confirm (ignored while ImGui nav is active). Returns the button pressed this
// frame, if any. The caller handles each button and calls ImGui::CloseCurrentPopup() where appropriate, so the
// Cancel button can perform an in-place action that leaves the popup open.
DialogResult DialogButtons(const char *confirm_label = "OK", const char *cancel_label = "Cancel",
                           bool use_shortcuts = true, bool confirm_enabled = true);

// Draws `message`, wrapped at 30em, plus a Cancel/confirm_label footer (via DialogButtons, with shortcuts enabled)
// inside a BeginModalDialog shell. Returns Confirm or Cancel in the frame a button is pressed, and also closes the
// popup then; otherwise returns None.
DialogResult ConfirmDialog(const char *title, bool &open, const char *message, const char *confirm_label = "OK",
                           DialogPosition position = DialogPosition::Center);

inline bool BeginComboButton(const char *id, const char *preview_icon, ImGuiComboFlags flags = ImGuiComboFlags_None)
{
    // Calculate the padding needed to center an icon in a ComboBox
    // Solve for NewPadding.x:
    // NewPadding.x + IconWidth + NewPadding.x = button_size.x
    // NewPadding.x + FontSize + NewPadding.x = FontSize + style.FramePadding.y * 2
    // 2 * NewPadding.x = style.FramePadding.y * 2
    // NewPadding.x = style.FramePadding.y
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ImGui::GetStyle().FramePadding.y, ImGui::GetStyle().FramePadding.y));
    ImGui::SetNextItemWidth(IconButtonSize().x);
    bool ret =
        ImGui::BeginCombo(id, preview_icon, flags | ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLargest);
    ImGui::PopStyleVar();
    return ret;
}

inline void Text(const std::string &text) { return Text("%s", text.c_str()); }

inline void TextUnformatted(const std::string &text) { return TextUnformatted(text.c_str()); }

template <typename... T>
inline void TextFmt(fmt::format_string<T...> fmt, T &&...args)
{
    std::string str = fmt::format(fmt, std::forward<T>(args)...);
    ImGui::TextUnformatted(str.c_str());
}

// return true when activated.
inline bool MenuItem(const std::string &label, const std::string &shortcut = "", bool selected = false,
                     bool enabled = true)
{
    return MenuItem(label.c_str(), shortcut.c_str(), selected, enabled);
}

// return true when activated + toggle (*p_selected) if p_selected != NULL
inline bool MenuItem(const std::string &label, const std::string &shortcut, bool *p_selected, bool enabled = true)
{
    return MenuItem(label.c_str(), shortcut.c_str(), p_selected, enabled);
}

bool MenuItemEx(const std::string &label, const std::string &icon, const std::string &shortcut, bool *p_selected,
                bool enabled = true);

void AddTextAligned(ImDrawList *draw_list, float2 pos, ImU32 color, const std::string &text,
                    float2 align = float2{0.f});

/// The dashes along the polyline through \p points that lie within the box from \p clip_min to \p clip_max.
/**
    Dashes and the gaps between them are \p dash long, and the pattern continues around the corners. The loop
    over each edge counts whole dashes across its clipped part, so the work is bounded by the box's size over
    \p dash for any coordinates. We skip the edges that end at a point that is not finite. \p offset moves the
    pattern along the line.
*/
std::vector<std::pair<float2, float2>> DashedPolyline(const float2 *points, int count, bool closed, float dash,
                                                      float2 clip_min, float2 clip_max, float offset = 0.f);

/// Strokes the dashes of DashedPolyline() that lie in the draw list's clip rectangle; returns whether any do.
bool AddDashedPolyline(ImDrawList *draw_list, const float2 *points, int count, ImU32 color, bool closed,
                       float thickness, float dash, float offset = 0.f);

/// The current theme's accent color, opaque.
/** Themes differ in which widgets have the accent, so this is the most colorful of four widget colors. */
ImVec4 AccentColor();

/// ImGui::Checkbox() with a smaller box, centered in a row as tall as a button.
/**
    Dear ImGui makes the box as tall as a button. We halve the vertical frame padding for the box alone, so its size
    follows the font and the style, and it has the usual size where the padding is zero, as in a table row.
*/
bool CompactCheckbox(const char *label, bool *v);
bool CompactCheckboxFlags(const char *label, int *flags, int flags_value);
bool CompactCheckboxFlags(const char *label, unsigned int *flags, unsigned int flags_value);

/// ImGui::RadioButton() with the size of CompactCheckbox() and its dot in the accent color.
/** Dear ImGui draws the dot in ImGuiCol_CheckMark, which a theme may set to contrast with a checked box. */
bool CompactRadioButton(const char *label, bool active);
bool CompactRadioButton(const char *label, int *v, int v_button); ///< Selects by setting \p v to \p v_button

/// Draws the round handle that resizes a shape or the selection, in the theme's accent color.
void DrawResizeHandle(ImDrawList *draw_list, const float2 &at, float radius);

/// Draws a selection's outline, white dashes over a black line; returns whether any dashes are visible.
/**
    The outline surrounds \p rect without covering any of it, so that a selection one pixel wide stays visible.
    \p offset moves the dashes clockwise, in pixels. If \p handle_radius is positive, we also draw a handle at
    each corner and at the middle of each edge.
*/
bool DrawMarquee(ImDrawList *draw_list, const Box2f &rect, float offset, float handle_radius = 0.f);

void ScrollWhenDraggingOnVoid(const ImVec2 &delta, ImGuiMouseButton mouse_button);

void PlotMultiLines(const char *label, int num_datas, const char **names, const ImColor *colors,
                    float (*getter)(const void *data, int idx, int tableIndex), const void *datas, int values_count,
                    float scale_min = FLT_MAX, float scale_max = FLT_MAX, ImVec2 graph_size = ImVec2(0, 0));

void PlotMultiHistograms(const char *label, int num_hists, const char **names, const ImColor *colors,
                         float (*getter)(const void *data, int idx, int tableIndex), const void *datas,
                         int values_count, float scale_min = FLT_MAX, float scale_max = FLT_MAX,
                         ImVec2 graph_size = ImVec2(0, 0));

/// How a ChannelValuesRow's numeric boxes render their values.
/**
    Raw and ExposureAdjusted show the row's `raw` array (ExposureAdjusted scaled by `exposure_gain`).
    Displayed32, Displayed8 and Hex show its `displayed` array, which has been through the app's exposure,
    tonemap, gamma and sRGB pipeline.
*/
using ChannelDisplayMode = int;
enum ChannelDisplayMode_ : ChannelDisplayMode
{
    ChannelDisplayMode_Raw = 0,
    ChannelDisplayMode_ExposureAdjusted,
    ChannelDisplayMode_Displayed32,
    ChannelDisplayMode_Displayed8,
    ChannelDisplayMode_DisplayedHex,
    ChannelDisplayMode_COUNT
};
using ChannelDisplayModeMask                                    = unsigned int;
constexpr ChannelDisplayModeMask ChannelDisplayMode_RawOnlyMask = 1u << ChannelDisplayMode_Raw;
constexpr ChannelDisplayModeMask ChannelDisplayMode_NoDisplayMask =
    (1u << ChannelDisplayMode_Raw) | (1u << ChannelDisplayMode_ExposureAdjusted);
constexpr ChannelDisplayModeMask ChannelDisplayMode_AllMask = (1u << ChannelDisplayMode_COUNT) - 1u;

/// Draws `num_components` read-only numeric boxes side by side, plus an optional swatch and/or text label.
/**
    The whole row is one click target, which opens a popup with "Copy to clipboard" (if `allow_copy`) and a
    "Display as:" list of ChannelDisplayMode_ entries; `enabled_modes` disables entries rather than omitting them.
    `content_disabled` grays out the boxes, swatch and label but leaves the click target active. `*mode` is
    the caller-owned current selection, `raw` is required, `displayed` may be null unless a Displayed* mode
    is enabled, and `id` scopes the row's widget IDs. `extra_popup_items` is drawn at the top of the popup.

    `total_width`, if nonzero, overrides the row's natural (CalcItemWidth-based) width.
    `show_color_markers` tints each box's left edge per component, and applies only with `show_swatch`. The row
    height follows the current FramePadding, so push ImGuiStyleVar_FramePadding for a more compact row.
*/
void ChannelValuesRow(const char *id, const float *raw, const float *displayed, int num_components,
                      ImGuiDataType data_type, const char *format, float exposure_gain, int *mode,
                      ChannelDisplayModeMask enabled_modes = ChannelDisplayMode_AllMask, bool allow_copy = true,
                      bool show_swatch = false, const ImVec4 &swatch_color = ImVec4(0, 0, 0, 1),
                      const std::string &label = {}, float total_width = 0.f, bool content_disabled = false,
                      bool show_color_markers = false, const std::function<void()> &extra_popup_items = {});

/// Draws a row of `num_components` text labels (e.g. channel names) as a header above ChannelValuesRows.
/**
    Each label is left-aligned over the column ChannelValuesRow draws for the same `total_width`. Pass
    `reserve_swatch_gap` when any of those rows reserves a swatch column within that `total_width`.
*/
void ChannelValuesRowHeader(const std::string *names, int num_components, float total_width = 0.f,
                            bool reserve_swatch_gap = false);

inline void AlignCursor(float width, float align)
{
    if (auto shift = align * (GetContentRegionAvail().x - width))
        SetCursorPosX(GetCursorPosX() + shift);
}

inline void AlignCursor(const std::string &text, float align) { AlignCursor(CalcTextSize(text.c_str()).x, align); }

/// The part of \p text that fits in the rest of the line beside \p icon, followed by \p suffix.
/**
    We always keep \p suffix. With \p keep_tail we elide the front of \p text, for drawing right-aligned;
    otherwise we elide the end and prepend a space, for drawing left-aligned directly after the icon.
*/
std::string TruncatedText(const std::string &text, const std::string &icon, bool keep_tail = true,
                          const std::string &suffix = "");

/// Push the Header/HeaderHovered/HeaderActive colors an image-list row is drawn with.
/**
    A row can be current, selected, the reference, or both current and reference, which uses the average of
    the two colors. `reference_mod` previews a shift-click by tinting a hovered row in the reference color.
*/
void PushRowColors(bool is_current, bool is_reference, bool reference_mod = false, bool is_selected = false);

/// One row of a table-as-tree view: TableNextRow(), `leading_column` in column 0, then a tree node.
/**
    `leading_column` may be null. TreeNodeEx(id, flags, "%s", label) is drawn in column 1 and its
    open/closed result returned. `before_node` runs just before the TreeNodeEx call and must push exactly 3
    style colors (e.g. PushRowColors()), which are popped here; a one-off Indent()/Unindent() for this row's
    label column also goes there. `label` may be "" for a caller that draws its own content afterwards, since
    with SpanAllColumns the whole row is the click target either way.
*/
bool TreeRow(const void *id, ImGuiTreeNodeFlags flags, const char *label, const std::function<void()> &leading_column,
             const std::function<void()> &before_node);

void TextAlignedV2(float align_x, float size_x, const char *fmt, va_list args);
void TextAligned2(float align_x, float size_x, const char *fmt, ...);

void Tooltip(const char *description, bool questionMark = false, float wrap_width = -1.f);
/// Deleted, since a second string would otherwise convert to \p questionMark and show the format with a "?".
void Tooltip(const char *description, const char *, float wrap_width = -1.f) = delete;
/// The tooltip of the last item: \p description, followed by whatever \p more draws, such as a table.
void Tooltip(const char *description, const std::function<void()> &more);
/// The tooltip of the last item: \p description, followed by a line for each option, with its name in bold.
void OptionsTooltip(const char *description, std::initializer_list<std::pair<const char *, const char *>> options);

/// ImPlot::DragLineX() with the thicker handles at the line's ends centered on it.
/** By default, Dear ImGui draws the whole thickness of such a handle to one side of the line. */
bool PlotDragLineX(int id, double *x, const ImVec4 &color, float thickness = 1.f, int flags = 0,
                   bool *clicked = nullptr);
/// ImPlot::DragLineY() with its handles centered, as in PlotDragLineX().
bool PlotDragLineY(int id, double *y, const ImVec4 &color, float thickness = 1.f, int flags = 0,
                   bool *clicked = nullptr);

/**
    The square plot of a tone curve that the tonal dialogs draw above their sliders. It plots output level
    against input level over [0,1], with a margin to show the curve beyond black and white. Usage follows
    ImPlot:

        if (ImGui::BeginToneCurvePlot("##Curve"))
        {
            ImGui::ToneCurve("gamma", ys, ImVec4(1, 1, 1, 0.85f));
            ImGui::EndToneCurvePlot();
        }
*/

/// Samples along the horizontal axis.
constexpr int ToneCurveSamples = 129;
/// The range both axes span: [0,1] with a margin either side.
constexpr float ToneCurveMin = -0.1f, ToneCurveMax = 1.1f;
/// The input level at sample \p i, at which we evaluate every curve drawn here.
inline float ToneCurveX(int i)
{ return ToneCurveMin + (ToneCurveMax - ToneCurveMin) * float(i) / float(ToneCurveSamples - 1); }

/// Open the plot, returning false if ImPlot did not, in which case call nothing else.
/**
    \p draggable marks the curve as responding to ToneCurveDrag(), and the cursor over the plot then shows
    this. A plot that only draws leaves the cursor unchanged.
*/
bool BeginToneCurvePlot(const char *id, bool draggable = false);
/// One curve, \p ys being ToneCurveSamples outputs for the inputs ToneCurveX(0)...
void ToneCurve(const char *name, const float *ys, ImVec4 color, float weight = 2.f);
/// A vertical line, for marking the input level a curve pivots about.
void ToneCurveMarkerX(const char *name, float value, ImVec4 color);
/// A small marker at \p at, for a point of the curve that the user can drag.
void ToneCurveHandle(float2 at, ImVec4 color);
/// The position of a left-button drag inside the plot, in plot coordinates.
/**
    These are not the widget's coordinates, which include the frame and tick labels. We track a drag that began
    inside after it leaves, and \p pressed_at receives its start, which identifies the dragged element.
*/
bool ToneCurveDrag(float2 &position, float2 *pressed_at = nullptr);
void EndToneCurvePlot();

/// The right-hand extent of a run of rows, for a control that spans all of them.
/**
    Call take() after each item that belongs to a row. It records the widest right edge and the vertical
    positions of the first and last rows. RowBracketButton() uses the result.
*/
struct RowSpan
{
    float right = 0.f;             ///< Right edge of the widest row so far
    float first = 0.f, last = 0.f; ///< Vertical centers of the first and most recent rows
    int   count = 0;

    /// Record the item just drawn.
    void take();
};

/**
    A button at the open end of a bracket joining \p rows, as Photoshop joins a width to a height.

    The bracket shows which rows are linked. It is whole when \p bracketed and broken in the middle when not,
    like the chain icon of an open link. We position the button entirely from \p rows and leave the cursor
    unchanged, so it can be called after the rows are laid out without affecting what follows them.

    \returns Whether the button was pressed this frame.
*/
bool RowBracketButton(const char *icon, const RowSpan &rows, bool bracketed, const char *tooltip);

// draw a horizontal line under the last item, raised by a factor of the current font size
// (e.g. raise=0.5 would strikethrough the previous text)
void UnderLine(ImColor c, float raise = 0.05f);

// Replacement for ImGui::TextLinkOpenURL which uses default font for tooltip
void HyperlinkText(const char *label, const char *url = nullptr);

// Like ImGui::GetKeyChordName, but returns the translated name of the key chord.
const char *GetKeyChordNameTranslated(ImGuiKeyChord key_chord);

/// Draw each key of a chord in a rounded box, as on a keyboard, aligned horizontally within the available width.
/**
    On macOS, we draw the modifier keys as icons, in the order that macOS lists them in menus.
*/
void KeyCaps(ImGuiKeyChord key_chord, float align_x = 0.f);
// Used for global key chords, e.g. for menu shortcuts.
bool GlobalShortcut(const ImGuiKeyChord &chord, ImGuiInputFlags flags = 0);

// linalg::float3 wrapper for ImGui function
// Convert rgb floats ([0-1],[0-1],[0-1]) to hsv floats ([0-1],[0-1],[0-1])
inline float3 ColorConvertRGBtoHSV(const float3 &rgb)
{
    float3 hsv;
    ColorConvertRGBtoHSV(rgb.x, rgb.y, rgb.z, hsv.x, hsv.y, hsv.z);
    return hsv;
}

// linalg::float3 wrapper for ImGui function
// Convert hsv floats ([0-1],[0-1],[0-1]) to rgb floats ([0-1],[0-1],[0-1])
inline float3 ColorConvertHSVtoRGB(const float3 &hsv)
{
    float3 rgb;
    ColorConvertHSVtoRGB(hsv.x, hsv.y, hsv.z, rgb.x, rgb.y, rgb.z);
    return rgb;
}

/// Outlines \p rect, in absolute coordinates, with a tab-like label if \p draw_label is true.
/**
    The outline is two pixels thick and just outside \p rect. \p align selects the corner that the label is at, with 0
    or 1 in each dimension.
*/
void DrawLabeledRect(ImDrawList *draw_list, const Box2f &rect, ImU32 col, const std::string &text, const float2 &align,
                     bool draw_label);

// draw a crosshair icon with an optional subscript at the ImGui absolute coordinates pos
void DrawCrosshairs(ImDrawList *draw_list, const float2 &pos, const std::string &subscript = "");

// bool DragInt4(const char *label, int *values, const char *formats[], ImGuiSliderFlags flags = 0);

// bool InputFloat4(const char *label, float *values, const char *formats[], ImGuiSliderFlags flags = 0);

namespace PropertyEditor
{
bool Begin(const char     *label = "PE::Table",
           ImGuiTableFlags flag  = ImGuiTableFlags_BordersOuter | ImGuiTableFlags_Resizable);
void End();
bool Entry(const std::string &property_name, const std::function<bool()> &content_fct, const std::string &tooltip = {},
           const std::function<void()> &tooltip_more = {});
/// Width in pixels of a column of the innermost table, or 0 outside one; valid between Begin and End.
float       ColumnWidth(int column_n);
inline void Entry(const std::string &property_name, const std::string &value)
{
    Entry(property_name,
          [&]
          {
              ImGui::Text("%s", value.c_str());
              return false;
          });
}
bool TreeNode(const char *name, ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth);
void TreePop();

/// Font used by Entry()/TreeNode() for the property-name column only; the content column keeps the current one.
/**
    One push around a table makes all its labels bold. We push the font at the current size, so row heights do
    not change, and onto a stack, so nested sections restore the enclosing choice.
*/
void PushLabelFont(ImFont *font);
void PopLabelFont();

/**
    Displays a property with wrapped text in a property editor.

    This function renders a property name and its value, wrapping the value text to fit within a specified width.
    Optionally, a custom font can be used. If the value is clicked, it is copied to the clipboard.
    When hovered, the mouse cursor changes to a hand icon. A tooltip can be displayed for additional information.

    @param property_name The name of the property to display.
    @param value The value of the property to display, shown as wrapped text.
    @param tooltip Tooltip text to show when hovering over the property.
    @param font Optional font to use for rendering the property value. If nullptr, the default font is used.
    @param wrap_em The width (in em units) to wrap the text at. If 0 or less, wraps to the available content region
                   width.
    @param tooltip_more Optional drawing that follows the tooltip's text inside it, such as a table.
*/
void WrappedText(const std::string &property_name, const std::string &value, const std::string &tooltip,
                 ImFont *font = nullptr, float wrap_em = 0.f, const std::function<void()> &tooltip_more = {});
void Hyperlink(const char *name, const char *desc, const char *url = nullptr);

// ===== PropertyEditor: explicit named widget forwarders =====
// These provide PropertyEditor::XXX(property_name, widget_args..., tooltip)
// and forward into the central Entry(property_name, content_fct, tooltip).

inline bool SliderFloat(const std::string &property_name, float *v, float v_min, float v_max,
                        const char *format = "%.3f", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::SliderFloat("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}
inline bool SliderFloat2(const std::string &property_name, float v[2], float v_min, float v_max,
                         const char *format = "%.3f", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::SliderFloat2("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}
inline bool SliderFloat3(const std::string &property_name, float v[3], float v_min, float v_max,
                         const char *format = "%.3f", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::SliderFloat3("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}
inline bool SliderFloat4(const std::string &property_name, float v[4], float v_min, float v_max,
                         const char *format = "%.3f", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::SliderFloat4("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}

inline bool SliderInt(const std::string &property_name, int *v, int v_min, int v_max, const char *format = "%d",
                      ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::SliderInt("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}
inline bool SliderInt2(const std::string &property_name, int v[2], int v_min, int v_max, const char *format = "%d",
                       ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::SliderInt2("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}
inline bool SliderInt3(const std::string &property_name, int v[3], int v_min, int v_max, const char *format = "%d",
                       ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::SliderInt3("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}

inline bool SliderInt4(const std::string &property_name, int v[4], int v_min, int v_max, const char *format = "%d",
                       ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::SliderInt4("##hidden", v, v_min, v_max, format, flags); }, tooltip);
}

inline bool VSliderFloat(const std::string &property_name, const ImVec2 &size, float *v, float v_min, float v_max,
                         const char *format = "%.3f", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::VSliderFloat("##hidden", size, v, v_min, v_max, format, flags); }, tooltip);
}
inline bool VSliderInt(const std::string &property_name, const ImVec2 &size, int *v, int v_min, int v_max,
                       const char *format = "%d", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::VSliderInt("##hidden", size, v, v_min, v_max, format, flags); }, tooltip);
}

inline bool DragFloat(const std::string &property_name, float *v, float v_speed = 1.0f, float v_min = 0.0f,
                      float v_max = 0.0f, const char *format = "%.3f", ImGuiSliderFlags flags = 0,
                      const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragFloat("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragFloat2(const std::string &property_name, float v[2], float v_speed = 1.0f, float v_min = 0.0f,
                       float v_max = 0.0f, const char *format = "%.3f", ImGuiSliderFlags flags = 0,
                       const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragFloat2("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragFloat3(const std::string &property_name, float v[3], float v_speed = 1.0f, float v_min = 0.0f,
                       float v_max = 0.0f, const char *format = "%.3f", ImGuiSliderFlags flags = 0,
                       const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragFloat3("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragFloat4(const std::string &property_name, float v[4], float v_speed = 1.0f, float v_min = 0.0f,
                       float v_max = 0.0f, const char *format = "%.3f", ImGuiSliderFlags flags = 0,
                       const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragFloat4("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}

inline bool DragInt(const std::string &property_name, int *v, float v_speed = 1.0f, int v_min = 0, int v_max = 0,
                    const char *format = "%d", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragInt("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragInt2(const std::string &property_name, int v[2], float v_speed = 1.0f, int v_min = 0, int v_max = 0,
                     const char *format = "%d", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragInt2("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragInt3(const std::string &property_name, int v[3], float v_speed = 1.0f, int v_min = 0, int v_max = 0,
                     const char *format = "%d", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragInt3("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}
inline bool DragInt4(const std::string &property_name, int v[4], float v_speed = 1.0f, int v_min = 0, int v_max = 0,
                     const char *format = "%d", ImGuiSliderFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::DragInt4("##hidden", v, v_speed, v_min, v_max, format, flags); }, tooltip);
}

inline bool InputFloat(const std::string &property_name, float *v, float step = 0.0f, float step_fast = 0.0f,
                       const char *format = "%.3f", ImGuiInputTextFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&] { return ImGui::InputFloat("##hidden", v, step, step_fast, format, flags); }, tooltip);
}
inline bool InputFloat2(const std::string &property_name, float v[2], const char *format = "%.3f",
                        ImGuiInputTextFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputFloat2("##hidden", v, format, flags); }, tooltip);
}
inline bool InputFloat3(const std::string &property_name, float v[3], const char *format = "%.3f",
                        ImGuiInputTextFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputFloat3("##hidden", v, format, flags); }, tooltip);
}
inline bool InputFloat4(const std::string &property_name, float v[4], const char *format = "%.3f",
                        ImGuiInputTextFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputFloat4("##hidden", v, format, flags); }, tooltip);
}

inline bool InputInt(const std::string &property_name, int *v, int step = 1, int step_fast = 100,
                     ImGuiInputTextFlags flags = 0, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputInt("##hidden", v, step, step_fast, flags); }, tooltip);
}
inline bool InputInt2(const std::string &property_name, int v[2], ImGuiInputTextFlags flags = 0,
                      const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputInt2("##hidden", v, flags); }, tooltip);
}
inline bool InputInt3(const std::string &property_name, int v[3], ImGuiInputTextFlags flags = 0,
                      const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputInt3("##hidden", v, flags); }, tooltip);
}
inline bool InputInt4(const std::string &property_name, int v[4], ImGuiInputTextFlags flags = 0,
                      const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::InputInt4("##hidden", v, flags); }, tooltip);
}

inline bool Checkbox(const std::string &property_name, bool *v, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::CompactCheckbox("##hidden", v); }, tooltip);
}
inline bool CheckboxFlags(const std::string &property_name, int *flags, int flags_value,
                          const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::CompactCheckboxFlags("##hidden", flags, flags_value); }, tooltip);
}
inline bool CheckboxFlags(const std::string &property_name, unsigned int *flags, unsigned int flags_value,
                          const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::CompactCheckboxFlags("##hidden", flags, flags_value); }, tooltip);
}

inline bool RadioButton(const std::string &property_name, bool active, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::CompactRadioButton("##hidden", active); }, tooltip);
}
inline bool RadioButton(const std::string &property_name, int *v, int v_button, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::CompactRadioButton("##hidden", v, v_button); }, tooltip);
}

inline bool Button(const std::string &property_name, const ImVec2 &size = ImVec2(0, 0), const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::Button("##hidden", size); }, tooltip);
}
inline bool SmallButton(const std::string &property_name, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::SmallButton("##hidden"); }, tooltip);
}

inline bool Combo(const std::string &property_name, int *current_item, const char *const items[], int items_count,
                  int popup_max_height_in_items = -1, const std::string &tooltip = {})
{
    return Entry(
        property_name,
        [&] { return ImGui::Combo("##hidden", current_item, items, items_count, popup_max_height_in_items); }, tooltip);
}
inline bool Combo(const std::string &property_name, int *current_item, const char *items_separated_by_zeros,
                  int popup_max_height_in_items = -1, const std::string &tooltip = {})
{
    return Entry(
        property_name,
        [&] { return ImGui::Combo("##hidden", current_item, items_separated_by_zeros, popup_max_height_in_items); },
        tooltip);
}
inline bool Combo(const std::string &property_name, int *current_item, const char *(*getter)(void *user_data, int idx),
                  void *user_data, int items_count, int popup_max_height_in_items = -1, const std::string &tooltip = {})
{
    return Entry(
        property_name, [&]
        { return ImGui::Combo("##hidden", current_item, getter, user_data, items_count, popup_max_height_in_items); },
        tooltip);
}

/// A dropdown of \p options, given as names and descriptions, which the tooltip lists as OptionsTooltip() does.
bool Combo(const std::string &property_name, int *current_item,
           std::initializer_list<std::pair<const char *, const char *>> options, const std::string &tooltip);

inline bool ColorEdit3(const std::string &property_name, float col[3], ImGuiColorEditFlags flags = 0,
                       const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::ColorEdit3("##hidden", col, flags); }, tooltip);
}
inline bool ColorEdit4(const std::string &property_name, float col[4], ImGuiColorEditFlags flags = 0,
                       const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::ColorEdit4("##hidden", col, flags); }, tooltip);
}
inline bool ColorPicker3(const std::string &property_name, float col[3], ImGuiColorEditFlags flags = 0,
                         const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::ColorPicker3("##hidden", col, flags); }, tooltip);
}
inline bool ColorPicker4(const std::string &property_name, float col[4], ImGuiColorEditFlags flags = 0,
                         const float *ref_col = NULL, const std::string &tooltip = {})
{
    return Entry(property_name, [&] { return ImGui::ColorPicker4("##hidden", col, flags, ref_col); }, tooltip);
}
inline bool ColorButton(const char *label, const ImVec4 &col, ImGuiColorEditFlags flags = 0,
                        const ImVec2 &size = ImVec2(0, 0), const std::string &tooltip = {})
{
    return Entry(label, [&] { return ImGui::ColorButton("##hidden", col, flags, size); }, tooltip);
}

} // namespace PropertyEditor

namespace PE = PropertyEditor; // short alias

} // namespace ImGui