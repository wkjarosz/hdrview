//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

// This file implements the annotate tool and the Annotations panel, which create, select and edit annotations.
// It also draws the caret and selection over a text annotation during typing. annotations.{h,cpp} define
// annotations and convert them into drawing commands.

#include "edit/tools/annotate.h"

#include "edit/edit_ops.h"
#include "edit/rasterize.h"
#include "edit/undo.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"

#include "imgui_internal.h"
#include <spdlog/fmt/fmt.h>
#include <hello_imgui/hello_imgui.h>

using namespace std;
using namespace HelloImGui;

/// The icon the shape picker shows for \p shape.
static const char *annotation_shape_icon(Annotation::Shape shape)
{
    switch (shape)
    {
    case Annotation::Shape::Rect: return ICON_MY_SHAPE_RECT;
    case Annotation::Shape::Ellipse: return ICON_MY_SHAPE_ELLIPSE;
    case Annotation::Shape::Line: return ICON_MY_LINE;
    case Annotation::Shape::Arrow: return ICON_MY_SHAPE_ARROW;
    case Annotation::Shape::Text: return ICON_MY_SHAPE_TEXT;
    case Annotation::Shape::Freehand: return ICON_MY_SHAPE_FREEHAND;
    case Annotation::Shape::Path: return ICON_MY_SHAPE_PATH;
    default: return ICON_MY_ANNOTATE;
    }
}

/// The icon the panel shows for \p a.
static const char *annotation_icon(const Annotation &a)
{ return a.whole ? ICON_MY_SHAPE_WHOLE : annotation_shape_icon(a.shape); }

AnnotateTool::AnnotateTool() :
    Tool(Info{"Annotate", ICON_MY_SHAPE_RECT, ImGuiKey_A, "Draw shapes and text over the image."})
{
    for (int n = 0; n < int(Annotation::Shape::COUNT); ++n)
    {
        const auto shape = Annotation::Shape(n);
        m_variants.push_back({annotation_shape_icon(shape), annotation_shape_name(shape)});
    }
    m_style.smooth = true; // a new scribble is a smooth curve through the points the mouse passed
    // Each command acts on the active annotation and is available only while \p applies returns true, and only
    // while the annotation is unlocked unless \p when_locked. \p edit receives the list and the active
    // annotation's index, and its changes form one undo entry named after the command.
    using Applies  = std::function<bool(const std::vector<Annotation> &, int)>;
    using Edit     = std::function<void(std::vector<Annotation> &, int, ToolContext &)>;
    const auto add = [this](const char *name, const char *icon, Applies applies, Edit edit, bool when_locked = false)
    {
        m_commands.push_back({name, icon,
                              [this, applies, when_locked](const ConstImagePtr &img)
                              {
                                  const int i = when_locked ? active(img) : editable(img);
                                  return i >= 0 && applies(img->annotations, i);
                              },
                              [this, name, edit](ToolContext &ctx)
                              {
                                  Image &img = *ctx.edit.image;
                                  record_annotation_edit(img);
                                  edit(img.annotations, active(ctx.edit.image), ctx);
                                  record_annotation_edit(img, name);
                              }});
    };
    // the selected anchor of the active path, as an index into its points, or -1
    const auto anchor = [this](const std::vector<Annotation> &list, int i)
    {
        const Annotation &a = list[size_t(i)];
        const int         k = m_pen.anchor;
        return a.has_anchors() && k >= 0 && k < path_anchor_count(a) ? k * 3 + 1 : -1;
    };
    const auto can_spare_anchor = [anchor](const std::vector<Annotation> &list, int i)
    { return anchor(list, i) >= 0 && path_anchor_count(list[size_t(i)]) > 2; };

    // Neither this nor "Delete annotation" has its own shortcut. While this tool is selected, update() sends
    // Delete and Backspace to this command first.
    add("Delete anchor", ICON_MY_TRASH_CAN, can_spare_anchor,
        [this, anchor](auto &list, int i, ToolContext &)
        {
            remove_path_anchor(list[size_t(i)], anchor(list, i) / 3);
            m_pen.anchor = -1;
        });
    // applies only when "Delete anchor" does not
    add(
        "Delete annotation", ICON_MY_DELETE,
        [can_spare_anchor](const auto &list, int i) { return !can_spare_anchor(list, i); },
        [this](auto &list, int i, ToolContext &)
        {
            list.erase(list.begin() + i);
            set_active(-1);
        });
    add(
        "Make anchor a corner", "",
        [anchor](const auto &list, int i)
        {
            const int   at = anchor(list, i);
            const auto &p  = list[size_t(i)].points;
            return at >= 0 && (p[size_t(at) - 1] != p[size_t(at)] || p[size_t(at) + 1] != p[size_t(at)]);
        },
        [anchor](auto &list, int i, ToolContext &)
        {
            auto        &p  = list[size_t(i)].points;
            const size_t at = size_t(anchor(list, i));
            p[at - 1] = p[at + 1] = p[at];
        });
    // remove a quarter of the spans, at least one, choosing the anchors whose removal adds the least error
    add(
        "Simplify path", ICON_MY_SHAPE_PATH,
        [](const auto &list, int i) { return list[size_t(i)].has_anchors() && path_anchor_count(list[size_t(i)]) > 2; },
        [](auto &list, int i, ToolContext &)
        {
            const int spans = path_span_count(list[size_t(i)]);
            simplify_path(list[size_t(i)], std::min(spans - 1, int(std::lround(0.75f * spans))));
        });

    // each command of a pair applies only while the flag has the other value
    struct Toggle
    {
        const char                             *on, *on_icon, *off, *off_icon;
        std::function<bool(const Annotation &)> applies;
        bool Annotation::*flag;
        bool              when_locked = false;
    };
    const Toggle toggles[] = {
        {"Smooth scribble", ICON_MY_SMOOTH, "Unsmooth scribble", ICON_MY_POLYLINE,
         [](const Annotation &a) { return a.shape == Annotation::Shape::Freehand; }, &Annotation::smooth},
        {"Close path", ICON_MY_LINK, "Open path", ICON_MY_UNLINK, [](const Annotation &a) { return a.has_anchors(); },
         &Annotation::closed},
        {"Lock annotation", ICON_MY_LOCK, "Unlock annotation", ICON_MY_LOCK_OPEN,
         [](const Annotation &) { return true; }, &Annotation::locked, true},
        {"Show annotation", ICON_MY_VISIBILITY, "Hide annotation", ICON_MY_VISIBILITY_OFF,
         [](const Annotation &) { return true; }, &Annotation::visible, true},
    };
    for (const Toggle &t : toggles)
        for (bool to : {true, false})
            add(
                to ? t.on : t.off, to ? t.on_icon : t.off_icon, [t, to](const auto &list, int i)
                { return t.applies(list[size_t(i)]) && list[size_t(i)].*t.flag != to; },
                [this, t, to](auto &list, int i, ToolContext &)
                {
                    list[size_t(i)].*t.flag = to;
                    // the next scribble uses the smoothing this one was left with
                    if (t.flag == &Annotation::smooth)
                        m_style.smooth = to;
                },
                t.when_locked);

    add(
        "Convert annotation to path", ICON_MY_SHAPE_PATH,
        [](const auto &list, int i) { return becomes_path(list[size_t(i)]); },
        [](auto &list, int i, ToolContext &) { list[size_t(i)] = to_path(list[size_t(i)]); });
    add(
        "Convert path to shape", ICON_MY_SHAPE_WHOLE,
        [](const auto &list, int i) { return list[size_t(i)].has_anchors(); },
        [this](auto &list, int i, ToolContext &)
        {
            list[size_t(i)].whole = true;
            m_pen                 = {};
        });
    add(
        "Duplicate annotation", ICON_MY_DUPLICATE, [](const auto &, int) { return true; },
        [this](auto &list, int i, ToolContext &ctx)
        {
            // offset 10 screen pixels down and right, so that the copy is visible, and unlocked, so it can be edited
            Annotation copy = list[size_t(i)];
            for (auto &p : copy.points) p += float2{10.f} / std::max(ctx.view.scale, 1e-6f);
            copy.locked = false;
            list.insert(list.begin() + i + 1, copy);
            set_active(i + 1, ctx.edit.image);
        },
        true);
    // later annotations draw over earlier ones
    add(
        "Bring annotation to front", "", [](const auto &list, int i) { return i + 1 < int(list.size()); },
        [this](auto &list, int i, ToolContext &ctx)
        {
            std::rotate(list.begin() + i, list.begin() + i + 1, list.end());
            set_active(int(list.size()) - 1, ctx.edit.image);
        });
    add(
        "Send annotation to back", "", [](const auto &, int i) { return i > 0; },
        [this](auto &list, int i, ToolContext &ctx)
        {
            std::rotate(list.begin(), list.begin() + i, list.begin() + i + 1);
            set_active(0, ctx.edit.image);
        });

    // these record their own history: typing becomes an entry when it ends, and rasterizing records a pixel edit
    m_commands.push_back({"Edit annotation text", ICON_MY_FONT,
                          [this](const ConstImagePtr &img)
                          {
                              const int i = editable(img);
                              return i >= 0 && img->annotations[size_t(i)].shape == Annotation::Shape::Text;
                          },
                          [this](ToolContext &) { m_edit_text = true; }});
    m_commands.push_back({"Rasterize annotation", ICON_MY_BRUSH,
                          [this](const ConstImagePtr &img) { return editable(img) >= 0 && can_edit(img); },
                          [this](ToolContext &ctx) { rasterize(ctx, {active(ctx.edit.image)}); }});
    // "Rasterize all annotations" skips the locked ones
    const auto unlocked = [](const ConstImagePtr &img)
    {
        std::vector<int> which;
        if (img)
            for (int i = 0; i < int(img->annotations.size()); ++i)
                if (!img->annotations[size_t(i)].locked)
                    which.push_back(i);
        return which;
    };
    m_commands.push_back({"Rasterize all annotations", ICON_MY_BRUSH,
                          [unlocked](const ConstImagePtr &img) { return !unlocked(img).empty() && can_edit(img); },
                          [this, unlocked](ToolContext &ctx) { rasterize(ctx, unlocked(ctx.edit.image)); }});
}

bool AnnotateTool::draw_options(ToolContext &ctx)
{
    // the Annotations panel's row of controls, for the active annotation or the next one drawn
    ctx.icon(ICON_MY_ANNOTATE);
    const int active = this->active(ctx.edit.image);
    // The controls are in a table. Its vertical cell padding would push the row off the bar, which is one frame
    // tall.
    ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, 0.f);
    draw_controls(ctx, active >= 0 ? ctx.edit.image->annotations[size_t(active)] : m_style, EmSize(18.f));
    ImGui::PopStyleVar();
    ImGui::SameLine();
    ImGui::Checkbox("Show in viewport", ctx.show_annotations);
    return true;
}

void AnnotateTool::update(ToolContext &ctx)
{
    // Delete, or Backspace on laptops without a Delete key, removes the selected anchor if the path can spare one,
    // and otherwise the active annotation. We call tool_shortcut() for both keys every frame to keep them routed
    // to this tool.
    const bool del = tool_shortcut(ImGuiKey_Delete), backspace = tool_shortcut(ImGuiKey_Backspace);
    if (del || backspace)
        for (const char *name : {"Delete anchor", "Delete annotation"})
            if (const Command &c = command(name); c.applies(ctx.edit.image))
            {
                c.run(ctx);
                break;
            }
    if (ctx.hovered)
        handle_mouse(ctx);
}

/// The step that Shift snaps an annotation's angle to: 15 degrees.
static constexpr float k_rotation_step = float(M_PI) / 12.f;

/// Whether a drag of one of \p a's handles would rotate it instead of resizing it.
static bool rotates(const Annotation &a) { return a.boxed() && ImGui::GetIO().KeyCtrl; }

void AnnotateTool::draw(const ToolContext &ctx) const
{
    auto               draw_list = ImGui::GetBackgroundDrawList();
    const auto        &img       = ctx.edit.image;
    const VgTransform &xform     = ctx.view;
    if (!img)
        return;

    const float  radius   = annotation_handle_radius();
    const float2 mouse    = ImGui::GetIO().MousePos;
    const int    editable = this->editable(img);
    const bool   idle     = ctx.hovered && m_drag == Drag::None;

    // what a click with the pen would do; target.point is the path point under the mouse
    const PathPen::Target target =
        idle ? m_pen.target(img->annotations, editable, shape() == Annotation::Shape::Path, xform) : PathPen::Target{};

    // We highlight the handle or path point that a click would grab, or the one being dragged, and show the move
    // cursor over it.
    const bool drags_point = m_drag == Drag::PathPoint && !m_pen.drawing;
    int        hot_handle = -1, hot_point = -1;
    if (editable >= 0)
    {
        const auto &a = img->annotations[size_t(editable)];
        hot_handle    = m_drag == Drag::Resizing || m_drag == Drag::Rotating ? m_hot_handle
                        : idle ? handle_at(a, mouse, xform, resize_handle_radius())
                               : -1;
        hot_point     = drags_point ? m_pen.point : target.point;
    }

    // We draw the active annotation's handles over everything, so the user can grab them even where another
    // annotation covers the shape. White on black is visible over any image. We skip them while a shape is being
    // created: the shape under the cursor already shows the drag, and a bounding box looks wrong on a scribble.
    // A locked annotation has no handles.
    if (editable >= 0 && *ctx.show_annotations && m_drag != Drag::Creating)
    {
        const auto &a      = img->annotations[size_t(editable)];
        const auto  square = [&](float2 at, bool hot, bool selected)
        {
            const float r = hot ? radius * 1.35f : radius;
            draw_list->AddRectFilled(at - r, at + r,
                                     hot || selected ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32_WHITE);
            draw_list->AddRect(at - r, at + r, IM_COL32_BLACK);
        };

        float2    handles[Annotation::MaxHandles];
        const int count = annotation_handles(a, handles, xform);
        for (int i = 0; i < count; ++i)
            ImGui::DrawResizeHandle(draw_list, xform.to_screen(handles[i]), resize_handle_radius());

        // For a path, we draw its anchors, highlight the selected one, and draw its handles with their lines.
        // While the path is being drawn, we also preview the span the next click would add.
        const int n = a.has_anchors() ? path_anchor_count(a) : 0;
        if (const int k = m_pen.anchor; k >= 0 && k < n)
            for (int index : {k * 3, k * 3 + 2})
            {
                // We skip an open path's two outer handles, which do not affect its shape, except while the
                // path is being drawn. Then the last anchor's out-handle shapes the span the next click adds,
                // and both handles of a new anchor, the first included, follow the drag that pulls them out.
                if (!m_pen.drawing && !path_handle_used(a, index))
                    continue;
                if (a.points[size_t(index)] == a.points[size_t(k) * 3 + 1])
                    continue;
                const float2 at = xform.to_screen(a.points[size_t(index)]);
                const float  r  = index == hot_point ? radius * 1.35f : radius;
                draw_list->AddLine(xform.to_screen(a.points[size_t(k) * 3 + 1]), at, IM_COL32_BLACK, 2.f);
                draw_list->AddLine(xform.to_screen(a.points[size_t(k) * 3 + 1]), at, IM_COL32_WHITE, 1.f);
                draw_list->AddCircleFilled(
                    at, r, index == hot_point ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32_WHITE);
                draw_list->AddCircle(at, r, IM_COL32_BLACK);
            }
        for (int k = 0; k < n; ++k)
            square(xform.to_screen(a.points[size_t(k) * 3 + 1]), k * 3 + 1 == hot_point, k == m_pen.anchor);

        // We preview the span the next click would add, in the path's stroke. It runs from the last anchor along
        // its out-handle to the mouse. If the click would close the path, it ends at the first anchor instead,
        // along that anchor's in-handle.
        if (m_pen.drawing && n > 0 && idle)
        {
            const bool   closes = target.click == PathPen::Click::ClosePath;
            const size_t last   = size_t(n) * 3 - 2;
            draw_list->AddBezierCubic(xform.to_screen(a.points[last]), xform.to_screen(a.points[last + 1]),
                                      closes ? xform.to_screen(a.points[0]) : mouse,
                                      closes ? xform.to_screen(a.points[1]) : mouse,
                                      ImGui::ColorConvertFloat4ToU32(a.stroke_color),
                                      std::max(1.f, a.stroke_width * stroke_width_scale(a, xform.scale)));
        }
    }

    // The viewport draws the tool's icon by the mouse. Beside it, we draw a mark for what a click with the pen
    // would do, or a rotation icon where a drag would rotate, since Dear ImGui has no cursor for that. Over a point
    // that a drag would move, we set the move cursor instead.
    const bool turns =
        m_drag == Drag::Rotating || (idle && hot_handle >= 0 && rotates(img->annotations[size_t(editable)]));
    const char *mark = turns ? ICON_MY_ROTATE_CW : idle ? PathPen::mark(target.click) : nullptr;
    if (mark)
    {
        ImGui::PushFont((ImFont *)xform.font_for("sans-bold"), ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
        // The tool's icon is centered 18 pixels right of and below the mouse. The pen's marks are small enough for its
        // upper right corner, and the rotation icon goes to its right.
        const float  widths = ImGui::CalcTextSize(m_info.icon.c_str()).x + ImGui::CalcTextSize(mark).x;
        const float2 beside = mouse + (turns ? float2{18.f + 0.5f * widths + 4.f, 18.f} : float2{31.f, 7.f});
        ImGui::AddTextAligned(draw_list, beside + float2{1.f}, IM_COL32_BLACK, mark, {0.5f, 0.5f});
        ImGui::AddTextAligned(draw_list, beside, IM_COL32_WHITE, mark, {0.5f, 0.5f});
        ImGui::PopFont();
    }
    else if (hot_handle >= 0)
        ImGui::SetMouseCursor(resize_cursor(img->annotations[size_t(editable)], hot_handle, xform));
    else if (drags_point || (idle && PathPen::moves(target.click)))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
}

void AnnotateTool::frame(ToolContext &ctx)
{
    draw_menu(ctx);

    // We record annotation edits only when no drag, widget interaction or rename is in progress, so that each of
    // these becomes one undo entry.
    if (ctx.edit.image && m_drag == Drag::None && m_renaming < 0 && !ImGui::IsAnyMouseDown() &&
        !ImGui::IsAnyItemActive())
        record_annotation_edit(*ctx.edit.image);
}

void AnnotateTool::settle()
{
    cancel_drag();
    m_renaming = -1;
}

void AnnotateTool::history_stepped(const ImagePtr &img, const std::vector<Annotation> &before)
{
    // We select the annotation that the undo or redo changed, so that undoing a rasterize or delete selects the
    // restored annotation.
    if (img)
        if (const int changed = changed_annotation(before, img->annotations); changed >= 0)
            set_active(changed, img);

    // If the active path was being drawn, drawing continues with one anchor more or fewer. Otherwise we reset
    // the pen, since `m_pen.anchor` may be out of range after the undo or redo.
    const int  i    = active(img);
    const bool path = i >= 0 && img->annotations[size_t(i)].has_anchors();
    m_pen           = {path && m_pen.drawing};
}

int AnnotateTool::active(const ConstImagePtr &img) const
{
    if (!img || m_active_on != img || m_active < 0 || m_active >= int(img->annotations.size()))
        return -1;
    return m_active;
}

int AnnotateTool::editable(const ConstImagePtr &img) const
{
    const int i = active(img);
    return i >= 0 && !img->annotations[size_t(i)].locked ? i : -1;
}

void AnnotateTool::set_active(int index, const ImagePtr &img)
{
    // a different annotation is not the path the pen was editing
    if (index != m_active)
        m_pen = {};
    m_active    = index;
    m_active_on = index < 0 ? nullptr : img;
}

void AnnotateTool::cancel_drag()
{
    const bool creating = m_drag == Drag::Creating || (m_drag == Drag::PathPoint && m_drag_start.points.empty());

    // We act on the image where the drag began, which may no longer be the current image.
    if (const int index = active(m_active_on); index >= 0)
    {
        auto &list = m_active_on->annotations;
        if (creating)
            list.erase(list.begin() + index);
        else if (m_drag != Drag::None)
            list[size_t(index)] = m_drag_start;
    }

    if (creating)
        set_active(-1);

    m_drag        = Drag::None;
    m_drag_handle = -1;
}

void AnnotateTool::rasterize(ToolContext &ctx, const std::vector<int> &which)
{
    if (!ctx.edit.image)
        return;
    settle();

    // the font files for each face the overlay uses; Dear ImGui keeps their data alive as long as the font
    const VgTransform &xform = ctx.view;
    const FontLookup   fonts = [&xform](const std::string &face)
    {
        std::vector<FontFile> files;
        if (const auto *font = (const ImFont *)xform.font_for(face))
            for (const ImFontConfig *source : font->Sources)
                files.push_back({(const unsigned char *)source->FontData, int(source->FontNo)});
        return files;
    };

    // sizes in screen pixels are converted at the current zoom
    if (rasterize_annotations(ctx.edit, which, xform.scale, fonts) > 0)
        set_active(-1);
}

const Tool::Command &AnnotateTool::command(const char *name) const
{
    return *std::find_if(m_commands.begin(), m_commands.end(), [name](const Command &c) { return c.name == name; });
}

void AnnotateTool::draw_menu(ToolContext &ctx)
{
    if (m_menu.open)
        ImGui::OpenPopup("##AnnotationMenu");
    m_menu.open = false;
    if (!ImGui::BeginPopup("##AnnotationMenu"))
        return;

    auto      img = ctx.edit.image;
    const int i   = active(ctx.edit.image);
    if (i < 0)
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    auto       &list = img->annotations;
    Annotation &a    = list[size_t(i)];
    auto       &menu = m_menu;

    ImGui::TextDisabled("%s %s", annotation_icon(a), a.display_label().c_str());
    ImGui::Separator();

    // Each item runs a command, which the command palette also lists while it applies. Running one may change
    // the list, so we copy the annotation's state before drawing any item.
    const Annotation::Shape shape  = a.shape;
    const bool              has_anchors = a.has_anchors(), convertible = becomes_path(a);
    const bool              smooth = a.smooth, closed = a.closed, locked = a.locked, visible = a.visible;
    const auto              item = [this, &ctx](const char *name, const char *label, bool checked = false)
    {
        const Command &c = command(name);
        if (ImGui::MenuItemEx(label, c.icon.c_str(), "", checked, c.applies(ctx.edit.image)))
            c.run(ctx);
    };

    // what only one kind of annotation has
    if (shape == Annotation::Shape::Freehand)
    {
        item(smooth ? "Unsmooth scribble" : "Smooth scribble", "Smooth", smooth);
        ImGui::Separator();
    }
    else if (has_anchors)
    {
        // on an anchor, its commands; on the curve, an insert at the click, which is not a command because it
        // needs the click position
        if (menu.point >= 0)
        {
            item("Make anchor a corner", "Make anchor a corner");
            item("Delete anchor", "Delete anchor");
        }
        else if (menu.span >= 0 && menu.span < path_span_count(a) &&
                 ImGui::MenuItemEx("Insert anchor here", "", nullptr, false, !locked))
        {
            m_pen.anchor = insert_path_anchor(a, menu.span, menu.t);
            record_annotation_edit(*img, "Insert anchor");
        }
        item("Simplify path", "Simplify path");
        item(closed ? "Open path" : "Close path", "Closed", closed);
        ImGui::Separator();
    }
    else if (shape == Annotation::Shape::Text)
    {
        item("Edit annotation text", "Edit text");
        ImGui::Separator();
    }

    if (convertible)
        item("Convert annotation to path", "Convert to path");
    else if (has_anchors)
        item("Convert path to shape", "Convert to shape");
    item("Rasterize annotation", "Rasterize");
    item("Duplicate annotation", "Duplicate");
    item("Bring annotation to front", "Bring to front");
    item("Send annotation to back", "Send to back");
    item(locked ? "Unlock annotation" : "Lock annotation", "Locked", locked);
    item(visible ? "Hide annotation" : "Show annotation", "Visible", visible);
    // deletes the annotation even when an anchor is selected, unlike the Delete key
    if (ImGui::MenuItemEx("Delete", ICON_MY_TRASH_CAN, nullptr, false, !locked))
    {
        list.erase(list.begin() + i);
        set_active(-1);
        record_annotation_edit(*img, "Delete annotation");
    }
    ImGui::EndPopup();
}

// The distance the cursor must move before a scribble adds a point, and the tolerance for simplifying the
// scribble on release. Both are in screen pixels, so a stroke records the same shape at any zoom.
static constexpr float k_scribble_step = 2.f, k_scribble_tolerance = 1.f;

void AnnotateTool::handle_mouse(ToolContext &ctx)
{
    auto  img = ctx.edit.image;
    auto &io  = ImGui::GetIO();

    // We cancel a drag whose image is no longer current, including a half-drawn shape. Playback or closing an
    // image can change the current image during a drag.
    if (m_drag != Drag::None && m_active_on != img)
    {
        cancel_drag();
        set_active(-1);
    }

    if (m_drag != Drag::None && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        cancel_drag();
        return;
    }

    // in screen pixels, like everything else about how an annotation looks
    const float        slop = annotation_slop(), radius = annotation_handle_radius();
    const VgTransform &xform = ctx.view;

    auto        &list  = img->annotations;
    const float2 pixel = ctx.pixel_at_app_pos(io.MousePos);

    // A right click on an annotation selects it and opens its menu. For a path, the menu also offers commands
    // for the anchor or span under the click.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && m_drag == Drag::None)
    {
        if (const int i = annotation_at(list, io.MousePos, xform, slop); i >= 0)
        {
            set_active(i, ctx.edit.image);
            const Annotation &a = list[size_t(i)];
            m_menu              = {true};
            if (!a.has_anchors())
                return;
            if (const int hit = path_point_at(a, io.MousePos, xform, radius, -1); hit >= 0)
                m_pen.anchor = (m_menu.point = hit) / 3;
            else
                path_span_at(a, io.MousePos, xform, path_curve_tolerance(a, xform), m_menu.span, m_menu.t);
            return;
        }
    }

    // The pen handles input for the selected path unless another kind of drag is in progress; see PathPen.
    // cancel_drag() cancels a drag of a path point like any other, restoring the copy the pen stored in
    // m_drag_start.
    if (m_drag == Drag::None || m_drag == Drag::PathPoint)
        switch (m_pen.update(*img, editable(ctx.edit.image), pixel, xform, m_drag == Drag::PathPoint,
                             m_drag_start))
        {
        case PathPen::Result::Ignored: break;
        case PathPen::Result::DragBegan: m_drag = Drag::PathPoint; return;
        case PathPen::Result::DragEnded: m_drag = Drag::None; return;
        case PathPen::Result::Discarded: set_active(-1); return;
        case PathPen::Result::Handled: return;
        }

    // Double-clicking a text annotation in the viewport edits its text.
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        if (const int i = annotation_at(list, io.MousePos, xform, slop);
            i >= 0 && list[size_t(i)].shape == Annotation::Shape::Text)
        {
            set_active(i, ctx.edit.image);
            m_edit_text = true;

            // The first click of the double click had already begun a move.
            m_drag = Drag::None;
            return;
        }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        const int active = editable(ctx.edit.image);

        // We test the active annotation's handles first, because they are drawn over everything and often
        // overlap a neighboring annotation.
        if (active >= 0)
            if (const int h = handle_at(list[size_t(active)], io.MousePos, xform, resize_handle_radius()); h >= 0)
            {
                m_drag        = rotates(list[size_t(active)]) ? Drag::Rotating : Drag::Resizing;
                m_drag_handle = m_hot_handle = h;
                m_grab        = pixel;
                m_drag_start  = list[size_t(active)];
                return;
            }

        if (const int i = annotation_at(list, io.MousePos, xform, slop); i >= 0)
        {
            set_active(i, ctx.edit.image);
            m_drag       = Drag::Moving;
            m_drag_start = list[size_t(i)];
            m_grab       = pixel;
            return;
        }

        // A click on empty space begins a new annotation; the user pans with the pan tool or by scrolling. On
        // release we remove a shape that was never dragged out, so clicking away clears the selection. A path
        // starts with one anchor, whose handles this drag pulls out, and later clicks add anchors.
        Annotation a    = m_style;
        a.shape         = shape();
        const bool path = a.shape == Annotation::Shape::Path;
        a.points.assign(path ? 3 : 2, pixel);
        list.push_back(a);
        set_active(int(list.size()) - 1, img);
        m_drag_start = a;
        m_drag       = path ? Drag::PathPoint : Drag::Creating;
        if (path)
        {
            m_pen = {true, 0, 1, true};
            m_drag_start.points.clear();
        }
        return;
    }

    const int active = this->active(ctx.edit.image);
    if (m_drag == Drag::None || active < 0)
        return;

    Annotation &a = list[size_t(active)];

    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
    {
        switch (m_drag)
        {
        case Drag::Creating:
            if (a.shape == Annotation::Shape::Freehand)
            {
                // A point per frame would make the point spacing depend on cursor speed, so we add one only
                // after the cursor has moved k_scribble_step screen pixels.
                const float step = k_scribble_step / std::max(xform.scale, 1e-6f);
                if (length(pixel - a.points.back()) >= step)
                    a.points.push_back(pixel);
            }
            else
                a.p1() = pixel;
            break;

        case Drag::Moving:
        {
            // We offset the annotation as it was at mouse-down, so rounding errors do not accumulate.
            const float2 delta = pixel - m_grab;
            a.points           = m_drag_start.points;
            for (auto &p : a.points) p += delta;
        }
        break;

        case Drag::Resizing:
            // We resize the annotation as it was at mouse-down, by the mouse's motion since then, so the handle does
            // not jump to the mouse, and Shift keeps the original proportions.
            a            = m_drag_start;
            m_hot_handle = drag_annotation_handle(a, m_drag_handle, pixel - m_grab, xform, io.KeyShift);
            break;

        case Drag::Rotating:
        {
            // the angle the mouse has turned about the center since the drag began
            const float2 center = m_drag_start.bounds().center(), from = m_grab - center, to = pixel - center;
            float        angle = m_drag_start.angle + std::atan2(from.x * to.y - from.y * to.x, dot(from, to));
            if (io.KeyShift)
                angle = std::round(angle / k_rotation_step) * k_rotation_step;
            a.angle = std::remainder(angle, 2.f * float(M_PI));
        }
        break;

        default: break;
        }
    }
    else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (m_drag == Drag::Creating)
        {
            // A captured scribble has far more points than its shape requires. We simplify it once, on
            // release, so that the simplification sees the whole stroke.
            if (a.shape == Annotation::Shape::Freehand)
                a.points = simplify_polyline(a.points, k_scribble_tolerance / std::max(xform.scale, 1e-6f));

            // We remove a shape from a click without a drag, since a shape with no extent is invisible and
            // cannot be selected. Text is the exception: a click places a text annotation, and the panel then
            // opens it for typing.
            if (a.shape == Annotation::Shape::Text)
                m_edit_text = true;
            else if (a.bounds().min == a.bounds().max)
            {
                list.pop_back();
                set_active(-1);
            }
        }

        m_drag        = Drag::None;
        m_drag_handle = -1;
    }
}

void AnnotateTool::draw_text_editing(const ToolContext &ctx) const
{
    const int active = this->active(ctx.edit.image);
    if (active < 0 || !*ctx.show_annotations)
        return;

    const Annotation &a = ctx.edit.image->annotations[size_t(active)];
    if (a.shape != Annotation::Shape::Text)
        return;

    const auto xform = ctx.view;

    // We use the hit test's box, so the outline shows what can be clicked.
    float2 lo, hi;
    if (!text_screen_box(a, xform, lo, hi))
        return;

    auto *draw_list = ImGui::GetBackgroundDrawList();

    // We outline the box to show that the text is selected. The outline is on the box itself, not outside it,
    // because the handles sit at its corners.
    draw_list->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Border));

    // Dear ImGui draws the caret and selection inside InputTextEx, which we cannot call here. Instead we read
    // the field's ImGuiInputTextState and draw the same marks from it.
    ImGuiInputTextState *state = ImGui::GetInputTextState(m_rename_id);
    if (!state || m_renaming != active)
        return;

    // place() returns the x position of a byte offset into the string, measured as the box was. The text is
    // one line, as in the overlay's Text command.
    const float line_h = hi.y - lo.y;
    auto        place  = [&](int offset)
    {
        const int n = std::clamp(offset, 0, int(a.text.size()));
        return xform.measure_text(a.font_face, a.font_size, a.text.substr(0, size_t(n))).x *
               font_size_scale(a, xform.scale);
    };

    if (state->HasSelection())
    {
        const float from = place(std::min(state->GetSelectionStart(), state->GetSelectionEnd()));
        const float to   = place(std::max(state->GetSelectionStart(), state->GetSelectionEnd()));
        draw_list->AddRectFilled(lo + float2{from, 0.f}, lo + float2{to, line_h},
                                 ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
    }

    // blink with the same timing as Dear ImGui's caret
    if (std::fmod(state->CursorAnim, 1.20f) <= 0.80f)
    {
        const float x = place(state->GetCursorPos());
        draw_list->AddLine(lo + float2{x, 0.f}, lo + float2{x, line_h}, ImGui::GetColorU32(ImGuiCol_Text));
    }
}

/// The name a row shows for an annotation, truncated with an ellipsis to fit \p width.
/**
    An unlabeled text annotation shows its text, which can be long, so we truncate it to fit.
*/
static std::string row_name(const Annotation &a, float width)
{
    std::string name = a.display_label();

    if (ImGui::CalcTextSize(name.c_str()).x <= width)
        return name;

    const float ellipsis = ImGui::CalcTextSize("...").x;
    while (!name.empty() && ImGui::CalcTextSize(name.c_str()).x + ellipsis > width) name.pop_back();
    return name + "...";
}

/// A drag field for a size, with a menu at its end that sets the unit.
/**
    The protocol stores a scale kind with each of its two sizes, so we offer both units: image pixels, which
    scale with the zoom, and screen pixels, which do not. Switching units converts \p value at the current
    \p scale, so the size on screen stays the same.
*/
static bool size_drag(const char *id, float &value, bool &relative, float speed, float lo_limit, float hi_limit,
                      float scale, float width)
{
    const ImGuiStyle &style  = ImGui::GetStyle();
    const float       arrow  = ImGui::GetFrameHeight();
    const char       *format = relative ? "%.2f img" : "%.1f px";

    ImGui::PushID(id);

    // DragFloat always centers its value across the whole frame, which in a narrow field puts it under the
    // menu. We give the drag an empty format and draw the value ourselves, centered in the space left of the
    // menu. While the user types, the input box draws the value.
    const bool typing = ImGui::TempInputIsActive(ImGui::GetID("##value"));

    // The drag spans the whole width and the menu button overlaps its right end, so the two look like one
    // frame.
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetNextItemWidth(width);
    bool changed = ImGui::DragFloat("##value", &value, speed, lo_limit, hi_limit, typing ? format : "");
    ImGui::SetItemTooltip("%s", relative ? "Image pixels: zooms with what it marks."
                                         : "Screen pixels: the same size however far the view is zoomed.");

    const ImVec2 field_lo = ImGui::GetItemRectMin(), field_hi = ImGui::GetItemRectMax();

    // We draw the button as BeginCombo draws its arrow: a button-colored box over the end of the frame,
    // rounded on the right, with a full-size arrow inset by the frame padding.
    const ImVec2 at{field_hi.x - arrow, field_lo.y};
    ImGui::SetCursorScreenPos(at);
    const bool clicked = ImGui::InvisibleButton("##units", ImVec2(arrow, field_hi.y - field_lo.y));

    auto *draw_list = ImGui::GetWindowDrawList();
    draw_list->AddRectFilled(at, field_hi,
                             ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button),
                             style.FrameRounding, ImDrawFlags_RoundRight);
    ImGui::RenderArrow(draw_list, ImVec2(at.x + style.FramePadding.y, at.y + style.FramePadding.y),
                       ImGui::GetColorU32(ImGuiCol_Text), ImGuiDir_Down, 1.f);

    ImGui::SetItemTooltip("The unit this size is measured in.");

    if (!typing)
    {
        char shown[64];
        snprintf(shown, sizeof(shown), format, value);

        // centered in the space left of the menu and clipped there, so a long value in a narrow panel does
        // not run under the arrow
        ImGui::RenderTextClipped(ImVec2(field_lo.x + style.FramePadding.x, field_lo.y), ImVec2(at.x, field_hi.y), shown,
                                 nullptr, nullptr, ImVec2(0.5f, 0.5f));
    }

    // We placed the menu button by hand, so we report the whole field's size to the layout.
    ImGui::SetCursorScreenPos(field_lo);
    ImGui::Dummy(ImVec2(field_hi.x - field_lo.x, field_hi.y - field_lo.y));

    if (clicked)
        ImGui::OpenPopup("##units");

    // open the menu at the field's bottom-left corner, where a combo opens its list
    ImGui::SetNextWindowPos(ImVec2(field_lo.x, field_hi.y));
    if (ImGui::BeginPopup("##units"))
    {
        // convert at the current zoom, so the size on screen stays the same
        const float zoom = std::max(scale, 1e-6f);
        if (ImGui::Selectable("Relative px (zooms with the image)", relative) && !relative)
        {
            value /= zoom;
            relative = changed = true;
        }
        if (ImGui::Selectable("Absolute px (fixed on screen)", !relative) && relative)
        {
            value *= zoom;
            relative = false;
            changed  = true;
        }
        ImGui::EndPopup();
    }

    ImGui::PopID();
    return changed;
}

void AnnotateTool::draw_panel(ToolContext &ctx)
{
    auto img = ctx.edit.image;
    if (!img)
    {
        ImGui::TextDisabled("No image loaded.");
        return;
    }

    auto     &list   = img->annotations;
    const int active = this->active(ctx.edit.image);

    // We save these before the rows set them to zero, so that the font popup can restore them. The rows zero
    // them so that their buttons touch and each row stays one line tall.
    const ImVec2 frame_padding  = ImGui::GetStyle().FramePadding;
    const float  item_spacing_x = ImGui::GetStyle().ItemSpacing.x;

    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 0.f);
    ImGui::Checkbox("Show annotations in viewport", &*ctx.show_annotations);
    ImGui::PopStyleVar();

    // one row of controls, for the selected annotation or, when none is selected, the style of the next one
    Annotation &edited = active >= 0 ? list[size_t(active)] : m_style;
    draw_controls(ctx, edited);

    // m_edit_text is set when the user places a text annotation, double-clicks one, or runs "Edit annotation
    // text". We then open its row for typing.
    if (m_edit_text && editable(img) >= 0)
    {
        m_renaming   = active;
        m_rename_was = list[size_t(active)].text;
        snprintf(m_rename, sizeof(m_rename), "%s", m_rename_was.c_str());
    }

    // We apply these after drawing the list, since removing a row mid-list renumbers the rows after it.
    int erase = -1, rasterize = -1;

    // the row positions, to find the row under the cursor during a drag
    float first_row_top = 0.f, row_height = 0.f;

    // We use the same table style as the Images panel's list: an outer border, striped rows, and rows that span
    // the full width. A child window would inset the rows by its padding.
    static constexpr ImGuiTableFlags table_flags = ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingFixedFit |
                                                   ImGuiTableFlags_BordersOuter | ImGuiTableFlags_RowBg |
                                                   ImGuiTableFlags_ScrollY;

    if (ImGui::BeginTable("AnnotationList", 1, table_flags))
    {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

        // Rows are as tall as their text, as in the Images panel, and their buttons touch, since each has its
        // own highlight. We also remove the frame padding, which ImGui would subtract from a square button,
        // pushing its glyph off center.
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.f, 0.f));
        ImGui::PushStyleVarX(ImGuiStyleVar_ItemSpacing, 0.f);

        // The buttons are square and as wide as the widest icon they show. An icon can be wider than its font
        // size, so a square of the font size would clip it.
        float side = ImGui::GetTextLineHeight();
        for (const char *icon : {ICON_MY_VISIBILITY, ICON_MY_VISIBILITY_OFF, ICON_MY_LOCK, ICON_MY_LOCK_OPEN,
                                 ICON_MY_SMOOTH, ICON_MY_POLYLINE, ICON_MY_FONT, ICON_MY_TRASH_CAN, ICON_MY_BRUSH,
                                 ICON_MY_SHAPE_PATH, ICON_MY_SHAPE_WHOLE, ICON_MY_LINK, ICON_MY_UNLINK})
            side = std::max(side, ImGui::CalcTextSize(icon).x);
        const ImVec2 icon_sz{side, side};

        auto flat_toggle = [icon_sz](const char *on, const char *off, bool &value, const char *tooltip)
        {
            const bool clicked = ImGui::FlatButton(value ? on : off, false, icon_sz);
            if (clicked)
                value = !value;
            ImGui::SetItemTooltip("%s", tooltip);
            ImGui::SameLine();
            return clicked;
        };

        // We list the renderer's overlay but do not edit it, since it belongs to the process sending it. This
        // row is the only place to show or hide the overlay.
        if (!img->vector_overlay.empty())
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            flat_toggle(ICON_MY_VISIBILITY, ICON_MY_VISIBILITY_OFF, img->vector_overlay_visible,
                        "Draw the renderer's overlay.");
            ImGui::TextDisabled(ICON_MY_LIST_VIEW " Renderer overlay");
            ImGui::Tooltip("Drawing commands streamed in by a renderer. They can be hidden here, but only "
                           "the process sending them can change them.");
        }

        for (int i = 0; i < int(list.size()); ++i)
        {
            auto &a = list[size_t(i)];
            ImGui::PushID(i);

            ImGui::TableNextRow();
            ImGui::TableNextColumn();

            const float row_x = ImGui::GetCursorPosX();
            const float row_w = ImGui::GetContentRegionAvail().x;
            // trailing buttons: convert to a path or back to a shape if possible, rasterize, and delete
            const bool  convertible = becomes_path(a) || a.has_anchors();
            const float ending      = (convertible ? 3.f : 2.f) * icon_sz.x;

            // We draw the selectable first, spanning the row, and the other widgets over it, so the
            // selection highlight covers the whole row.
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::Selectable("##row", i == active,
                                  ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_SpanAllColumns,
                                  ImVec2(0.f, icon_sz.y)))
                set_active(i, ctx.edit.image);

            // a right click selects the row's annotation and opens its menu
            if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            {
                set_active(i, ctx.edit.image);
                m_menu = {true};
            }

            // We record which row the mouse press grabbed. ImGui's active item ID comes from the row index,
            // and reordering moves annotations between indices. The active item would stay on the row number,
            // and the list would flicker between two orders.
            if (ImGui::IsItemActivated() && !a.locked)
                m_row_drag = i;

            // We test for the double click while the selectable is the last item, and act on it below, after
            // drawing the name.
            const bool renamed_here =
                !a.locked && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

            // We record the row positions for the reorder below. We measure the pitch between the first two
            // rows because the table sets row heights itself.
            if (i == 0)
            {
                first_row_top = ImGui::GetItemRectMin().y;
                row_height    = ImGui::GetItemRectSize().y;
            }
            else if (i == 1)
                row_height = ImGui::GetItemRectMin().y - first_row_top;

            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(row_x);

            flat_toggle(ICON_MY_VISIBILITY, ICON_MY_VISIBILITY_OFF, a.visible, "Draw this annotation.");
            // We dim the closed lock, as we dim a locked row's other buttons.
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(a.locked ? ImGuiCol_TextDisabled : ImGuiCol_Text));
            if (ImGui::FlatButton(a.locked ? ICON_MY_LOCK : ICON_MY_LOCK_OPEN, false, icon_sz))
                a.locked = !a.locked;
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("A locked annotation cannot be selected in the viewport or changed until it is "
                                  "unlocked.");
            ImGui::SameLine();

            // A locked row's other buttons are disabled, and it cannot be renamed or dragged.
            ImGui::BeginDisabled(a.locked);

            // This column holds a button that depends on the shape: smoothing for a scribble, closing for a
            // path, and the font for text. Other shapes get a spacer, so that the shape icons line up.
            if (a.shape == Annotation::Shape::Freehand)
            {
                if (flat_toggle(ICON_MY_SMOOTH, ICON_MY_POLYLINE, a.smooth,
                                "Draw this scribble as a curve through its points."))
                    m_style.smooth = a.smooth;
            }
            else if (a.has_anchors())
                flat_toggle(ICON_MY_LINK, ICON_MY_UNLINK, a.closed, "Join this path's last anchor to its first.");
            else if (a.shape == Annotation::Shape::Text)
            {
                if (ImGui::FlatButton(ICON_MY_FONT, false, icon_sz))
                    ImGui::OpenPopup("##font");
                ImGui::SetItemTooltip("The face and size this text is drawn in.");
                ImGui::SameLine();
                draw_font_popup(ctx, a, frame_padding, item_spacing_x);
            }
            else
            {
                ImGui::Dummy(icon_sz);
                ImGui::SameLine();
            }
            ImGui::EndDisabled();

            if (m_renaming == i)
            {
                // Only the name becomes a text field, and the icons stay in place, so the row layout does
                // not change during a rename.
                ImGui::TextUnformatted(annotation_icon(a));
                ImGui::SameLine();

                // We focus the field when it appears, so the user can type at once. Once focused, it is the
                // active item, and we stop requesting focus. Enter or clicking away keeps the name. Escape
                // reverts it, and InputText restores its own buffer.
                if (!ImGui::IsAnyItemActive())
                    ImGui::SetKeyboardFocusHere();

                const float field_w = row_x + row_w - ending - ImGui::GetCursorPosX();

                ImGui::SetNextItemWidth(field_w);
                const bool typed =
                    ImGui::InputTextWithHint("##rename", a.display_label().c_str(), m_rename, sizeof(m_rename));

                // draw_text_editing() uses this ID to draw the field's caret and selection on the image.
                m_rename_id = ImGui::GetItemID();

                // Focusing a field from code selects all its text. An edit opened from the image continues
                // the existing text, so we move the caret to the end instead.
                if (m_edit_text)
                    if (auto *state = ImGui::GetInputTextState(m_rename_id))
                    {
                        state->ReloadUserBufAndMoveToEnd();
                        m_edit_text = false;
                    }

                // For a text annotation, the row's name is its text, so this field edits the text. We apply
                // each keystroke at once, so the image updates while the user types.
                auto &named = a.shape == Annotation::Shape::Text ? a.text : a.label;
                if (typed)
                    named = m_rename;

                if (ImGui::IsItemDeactivated())
                {
                    // Every keystroke has already been applied, so on Escape we restore the saved name.
                    if (!ImGui::IsItemDeactivatedAfterEdit())
                        named = m_rename_was;
                    m_renaming  = -1;
                    m_edit_text = false;

                    // We delete a text annotation left empty, as we delete a shape from a click without a
                    // drag.
                    if (a.shape == Annotation::Shape::Text && a.text.empty())
                        erase = i;
                }
            }
            else
            {
                const float name_w = row_x + row_w - ending - ImGui::GetCursorPosX() -
                                     ImGui::CalcTextSize(annotation_icon(a)).x - ImGui::CalcTextSize(" ").x;
                ImGui::TextUnformatted(fmt::format("{} {}", annotation_icon(a), row_name(a, name_w)).c_str());

                // Double-clicking the row renames it in place.
                if (renamed_here)
                {
                    m_renaming   = i;
                    m_rename_was = a.shape == Annotation::Shape::Text ? a.text : a.label;
                    snprintf(m_rename, sizeof(m_rename), "%s", m_rename_was.c_str());
                }
            }

            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(row_x + row_w - ending);
            ImGui::BeginDisabled(a.locked);
            if (convertible)
            {
                const bool to_shape = a.has_anchors();
                if (ImGui::FlatButton(to_shape ? ICON_MY_SHAPE_WHOLE : ICON_MY_SHAPE_PATH, false, icon_sz))
                {
                    if (to_shape)
                        a.whole = true;
                    else
                        a = to_path(a);
                    m_pen = {};
                    set_active(i, ctx.edit.image);
                }
                ImGui::SetItemTooltip("%s", to_shape ? "Make this a shape, which a box around it resizes and rotates."
                                                     : "Make this a path, whose anchors and handles the annotate tool "
                                                       "edits.");
                ImGui::SameLine();
            }
            ImGui::BeginDisabled(!can_edit(img));
            if (ImGui::FlatButton(ICON_MY_BRUSH, false, icon_sz))
                rasterize = i;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Rasterize: paint this annotation into the image's pixels and remove it. Undo "
                                  "brings it back.");
            ImGui::SameLine();
            if (ImGui::FlatButton(ICON_MY_TRASH_CAN, false, icon_sz))
                erase = i;
            ImGui::SetItemTooltip("Delete this annotation.");
            ImGui::EndDisabled();

            ImGui::PopID();
        }

        ImGui::PopStyleVar(2);
        ImGui::EndTable();
    }

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        m_row_drag = -1;

    // We move the dragged row to the row under the cursor, which after a fast drag can be several rows away.
    // Annotations are drawn in list order, so reordering the rows changes which annotation is in front.
    if (erase < 0 && m_row_drag >= 0 && m_row_drag < int(list.size()) && row_height > 0.f)
    {
        const int to =
            std::clamp(int((ImGui::GetIO().MousePos.y - first_row_top) / row_height), 0, int(list.size()) - 1);
        if (to != m_row_drag)
        {
            m_renaming = -1;

            Annotation moved = list[size_t(m_row_drag)];
            list.erase(list.begin() + m_row_drag);
            list.insert(list.begin() + to, moved);

            // the selection follows the annotation, not the row
            if (active == m_row_drag)
                set_active(to, ctx.edit.image);
            else if (active > m_row_drag && active <= to)
                set_active(active - 1, img);
            else if (active < m_row_drag && active >= to)
                set_active(active + 1, ctx.edit.image);

            m_row_drag = to;
        }
    }

    if (rasterize >= 0)
        this->rasterize(ctx, {rasterize});

    if (erase >= 0)
    {
        // the row being renamed will hold a different annotation, or none
        m_renaming = -1;

        list.erase(list.begin() + erase);
        // the indices after the erased row decrease by one, and so must the selection
        if (active == erase)
            set_active(-1);
        else if (active > erase)
            set_active(active - 1, img);
    }
}

/// Draw the "Add:" label and the picker for the shape the tool draws next, in one table cell.
void AnnotateTool::draw_shape_picker(bool named, bool labeled)
{
    ImGui::TableNextColumn();
    const auto &style = ImGui::GetStyle();
    if (labeled)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Add:");
        ImGui::SameLine(0.f, style.ItemInnerSpacing.x);
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    const Variant    &current = m_variants[size_t(m_variant)];
    const std::string preview = named ? fmt::format("{} {}", current.icon, current.name) : current.icon;
    if (ImGui::BeginCombo("##shape", preview.c_str()))
    {
        for (int n = 0; n < int(m_variants.size()); ++n)
        {
            // the list always shows names, even when the closed combo shows only the icon
            const bool is_selected = n == m_variant;
            if (ImGui::Selectable(fmt::format("{} {}", m_variants[size_t(n)].icon, m_variants[size_t(n)].name).c_str(),
                                  is_selected))
                set_variant(n);
            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Which shape the annotate tool draws next.");
}

void AnnotateTool::draw_font_popup(const ToolContext &ctx, Annotation &a, const ImVec2 &frame_padding,
                                   float item_spacing_x)
{
    if (!ImGui::BeginPopup("##font"))
        return;

    // The rows zero their padding to stay one line tall. This popup is an ordinary window, so we restore the
    // frame padding, and we space its two rows closer than the default.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, frame_padding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(item_spacing_x, frame_padding.y));

    const auto &faces = annotation_font_faces();
    const char *shown = faces.front().label;
    for (const auto &f : faces)
        if (a.font_face == f.name)
            shown = f.label;

    ImGui::SetNextItemWidth(EmSize(8));
    if (ImGui::BeginCombo("##face", shown))
    {
        for (const auto &f : faces)
        {
            const bool is_selected = a.font_face == f.name;
            if (ImGui::Selectable(f.label, is_selected))
            {
                a.font_face       = f.name;
                m_style.font_face = a.font_face;
            }
            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (size_drag("size", a.font_size, a.font_size_relative, 0.25f, Annotation::MinFontSize, Annotation::MaxFontSize,
                  ctx.view.scale, EmSize(9)))
    {
        m_style.font_size          = a.font_size;
        m_style.font_size_relative = a.font_size_relative;
    }

    // A 3x3 grid sets which corner or edge of the text sits on its placement point, as NanoVG's align flags
    // do. Each square has a dot at its anchor position. We draw dots because FontAwesome has no diagonal
    // arrows, so four of the nine squares would be blank. Baseline alignment has no square; only a renderer
    // sends it.
    constexpr int h_of[3] = {VgCommand::TextAlign_Left, VgCommand::TextAlign_Center, VgCommand::TextAlign_Right};
    constexpr int v_of[3] = {VgCommand::TextAlign_Top, VgCommand::TextAlign_Middle, VgCommand::TextAlign_Bottom};

    static const char *const rows[3] = {"top", "middle", "bottom"};
    static const char *const cols[3] = {"left", "center", "right"};

    const float side = ImGui::GetFrameHeight() * 0.8f;
    const float grid = 3.f * side + 2.f;

    // We center the label vertically against the grid. The offset goes inside the label's group; outside it,
    // the offset would move only the first square, and the other two would align with the label's line.
    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 0.5f * (grid - ImGui::GetTextLineHeight()));
    ImGui::TextUnformatted("Anchor");
    ImGui::EndGroup();
    ImGui::SameLine(0.f, item_spacing_x);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.f, 1.f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::BeginGroup();
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
        {
            ImGui::PushID(row * 3 + col);
            if (col)
                ImGui::SameLine();

            const bool on = (a.text_align & h_of[col]) != 0 && (a.text_align & v_of[row]) != 0;
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(on ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
            if (ImGui::Button("##cell", ImVec2(side, side)))
            {
                a.text_align       = h_of[col] | v_of[row];
                m_style.text_align = a.text_align;
            }
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Anchor the text at its %s %s", rows[row], cols[col]);

            // the dot marks the anchor position this square selects
            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            const float  inset = 0.25f * side;
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(ImLerp(lo.x + inset, hi.x - inset, 0.5f * float(col)),
                                                               ImLerp(lo.y + inset, hi.y - inset, 0.5f * float(row))),
                                                        ImMax(1.5f, side * 0.1f), ImGui::GetColorU32(ImGuiCol_Text));

            ImGui::PopID();
        }
    ImGui::EndGroup();
    ImGui::PopStyleVar(2);

    ImGui::PopStyleVar(2);
    ImGui::EndPopup();
}

void AnnotateTool::draw_controls(const ToolContext &ctx, Annotation &a, float width)
{
    const auto &style = ImGui::GetStyle();

    // The picker shows the icon alone, or the icon and name when the row is wide enough. It switches between
    // these two widths instead of growing with the panel. Both widths include the drop-down arrow, which is
    // one frame wide.
    const float arrow_w   = ImGui::GetFrameHeight();
    const float combo_pad = 2.f * style.FramePadding.x + arrow_w;

    float names_w = 0.f;
    for (const Variant &v : m_variants) names_w = std::max(names_w, ImGui::CalcTextSize(v.name.c_str()).x);

    const float combo_narrow = ImGui::IconSize().x + combo_pad;
    const float combo_wide   = ImGui::IconSize().x + style.ItemInnerSpacing.x + names_w + combo_pad;

    // "Add:" and the picker share a column. In separate columns, the cell padding would put the label farther
    // from the picker than from the drag beside it.
    const float add_text_w = ImGui::CalcTextSize("Add:").x + style.ItemInnerSpacing.x;
    const float colors_w   = ImGui::GetFrameHeight();
    const float width_min  = EmSize(3.5f);

    // Spare width goes to the width drag until the row is wide enough for the picker to show names.
    const float avail = width > 0.f ? width : ImGui::GetContentRegionAvail().x;
    const bool  named = avail >= colors_w + width_min + add_text_w + combo_wide + 3.f * style.CellPadding.x;

    // In a narrower row we also drop the "Add:" label, before the columns overlap; the picker's icon is enough
    // to identify it.
    const bool  labeled = avail >= colors_w + width_min + add_text_w + combo_narrow + 3.f * style.CellPadding.x;
    const float add_w   = (labeled ? add_text_w : 0.f) + (named ? combo_wide : combo_narrow);

    if (ImGui::BeginTable("##AnnotationControls", 3,
                          ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX |
                              ImGuiTableFlags_SizingFixedFit,
                          ImVec2(width, 0.f)))
    {
        ImGui::TableSetupColumn("add", ImGuiTableColumnFlags_WidthFixed, add_w);
        ImGui::TableSetupColumn("colors", ImGuiTableColumnFlags_WidthFixed, colors_w);
        ImGui::TableSetupColumn("width", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableNextRow();

        draw_shape_picker(named, labeled);

        // the picker sets the next shape, so only the colors and width are disabled for a locked annotation
        ImGui::BeginDisabled(a.locked);
        ImGui::TableNextColumn();
        bool restyled = ImGui::StrokeFillSwatches("Colors", a.stroke_color, a.fill_color);

        ImGui::TableNextColumn();
        restyled |= size_drag("width", a.stroke_width, a.stroke_width_relative, 0.05f, 0.01f, 512.f, ctx.view.scale,
                              ImGui::GetContentRegionAvail().x);

        // Restyling the selected annotation also sets the style of the next one, so a chosen color or width
        // persists after deselection.
        if (restyled && &a != &m_style)
        {
            m_style.stroke_color          = a.stroke_color;
            m_style.fill_color            = a.fill_color;
            m_style.stroke_width          = a.stroke_width;
            m_style.stroke_width_relative = a.stroke_width_relative;
        }
        ImGui::EndDisabled();

        ImGui::EndTable();
    }
}
