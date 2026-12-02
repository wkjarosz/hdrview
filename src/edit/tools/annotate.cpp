//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

// The annotate tool and the Annotations panel: creating, picking up and editing a user's markup, and the
// marks drawn over a text annotation while it is being typed. What an annotation is, and how it flattens
// into drawing commands, is annotations.{h,cpp}.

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
#include <numeric>

using namespace std;
using namespace HelloImGui;

/// The icon the panel and the shape picker show for \p shape.
static const char *annotation_shape_icon(Annotation::Shape shape)
{
    switch (shape)
    {
    case Annotation::Shape::Rect: return ICON_MY_SHAPE_RECT;
    case Annotation::Shape::Ellipse: return ICON_MY_SHAPE_ELLIPSE;
    case Annotation::Shape::Line: return ICON_MY_SHAPE_LINE;
    case Annotation::Shape::Arrow: return ICON_MY_SHAPE_ARROW;
    case Annotation::Shape::Text: return ICON_MY_SHAPE_TEXT;
    case Annotation::Shape::Freehand: return ICON_MY_SHAPE_FREEHAND;
    case Annotation::Shape::Path: return ICON_MY_SHAPE_PATH;
    default: return ICON_MY_ANNOTATE;
    }
}

AnnotateTool::AnnotateTool() :
    Tool(Info{"Annotate", ICON_MY_SHAPE_RECT, ImGuiKey_A, "Draw shapes and text over the image."})
{
    // What can be done to the active annotation, each only while it applies. \p edit is handed the list and the
    // active annotation's place in it, and what it does is one entry in the history, under the command's name.
    using Applies  = std::function<bool(const std::vector<Annotation> &, int)>;
    using Edit     = std::function<void(std::vector<Annotation> &, int, ToolContext &)>;
    const auto add = [this](const char *name, const char *icon, Applies applies, Edit edit)
    {
        m_commands.push_back({name, icon,
                              [this, applies](const ConstImagePtr &img)
                              {
                                  const int i = active(img);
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
        return a.shape == Annotation::Shape::Path && k >= 0 && k < path_anchor_count(a) ? k * 3 + 1 : -1;
    };
    const auto can_spare_anchor = [anchor](const std::vector<Annotation> &list, int i)
    { return anchor(list, i) >= 0 && path_anchor_count(list[size_t(i)]) > 2; };

    // Neither this nor "Delete annotation" has a key of its own: Delete and Backspace are the tool's while it is
    // the selected one, which gives them to this one first.
    add("Delete anchor", ICON_MY_TRASH_CAN, can_spare_anchor,
        [this, anchor](auto &list, int i, ToolContext &)
        {
            remove_path_anchor(list[size_t(i)], anchor(list, i) / 3);
            m_pen.anchor = -1;
        });
    // only once no anchor is selected that the path can spare, which goes first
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
    // down to three quarters of its spans, the ones it misses least going, and one at least; again for more
    add(
        "Simplify path", ICON_MY_SHAPE_PATH,
        [](const auto &list, int i) { return path_anchor_count(list[size_t(i)]) > 2; },
        [](auto &list, int i, ToolContext &)
        {
            const int spans = path_span_count(list[size_t(i)]);
            simplify_path(list[size_t(i)], std::min(spans - 1, int(std::lround(0.75f * spans))));
        });

    // each of a pair is there only while its state is the other one's
    struct Toggle
    {
        const char                             *on, *on_icon, *off, *off_icon;
        std::function<bool(const Annotation &)> applies;
        bool Annotation::*flag;
    };
    const Toggle toggles[] = {
        {"Smooth scribble", ICON_MY_SMOOTH, "Unsmooth scribble", ICON_MY_POLYLINE,
         [](const Annotation &a) { return a.shape == Annotation::Shape::Freehand; }, &Annotation::smooth},
        {"Close path", ICON_MY_LINK, "Open path", ICON_MY_UNLINK,
         [](const Annotation &a) { return a.shape == Annotation::Shape::Path; }, &Annotation::closed},
        {"Lock annotation", ICON_MY_LOCK, "Unlock annotation", ICON_MY_LOCK_OPEN,
         [](const Annotation &) { return true; }, &Annotation::locked},
        {"Show annotation", ICON_MY_VISIBILITY, "Hide annotation", ICON_MY_VISIBILITY_OFF,
         [](const Annotation &) { return true; }, &Annotation::visible},
    };
    for (const Toggle &t : toggles)
        for (bool to : {true, false})
            add(
                to ? t.on : t.off, to ? t.on_icon : t.off_icon, [t, to](const auto &list, int i)
                { return t.applies(list[size_t(i)]) && list[size_t(i)].*t.flag != to; },
                [this, t, to](auto &list, int i, ToolContext &)
                {
                    list[size_t(i)].*t.flag = to;
                    // the next scribble is drawn the way this one was left
                    if (t.flag == &Annotation::smooth)
                        m_style.smooth = to;
                });

    add(
        "Convert annotation to path", ICON_MY_SHAPE_PATH,
        [](const auto &list, int i) { return becomes_path(list[size_t(i)].shape); },
        [](auto &list, int i, ToolContext &) { list[size_t(i)] = to_path(list[size_t(i)]); });
    add(
        "Duplicate annotation", ICON_MY_DUPLICATE, [](const auto &, int) { return true; },
        [this](auto &list, int i, ToolContext &ctx)
        {
            // a little down and to the right in the view, so that it shows
            Annotation copy = list[size_t(i)];
            for (auto &p : copy.points) p += float2{10.f} / std::max(ctx.view.scale, 1e-6f);
            list.insert(list.begin() + i + 1, copy);
            set_active(i + 1, ctx.edit.image);
        });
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

    // these record themselves: typing is an edit of its own once it ends, and rasterizing one that carries pixels
    m_commands.push_back({"Edit annotation text", ICON_MY_FONT,
                          [this](const ConstImagePtr &img)
                          {
                              const int i = active(img);
                              return i >= 0 && img->annotations[size_t(i)].shape == Annotation::Shape::Text;
                          },
                          [this](ToolContext &) { m_edit_text = true; }});
    m_commands.push_back({"Rasterize annotation", ICON_MY_BRUSH,
                          [this](const ConstImagePtr &img) { return active(img) >= 0 && can_edit(img); },
                          [this](ToolContext &ctx) { rasterize(ctx, {active(ctx.edit.image)}); }});
    m_commands.push_back({"Rasterize all annotations", ICON_MY_BRUSH,
                          [](const ConstImagePtr &img) { return img && !img->annotations.empty() && can_edit(img); },
                          [this](ToolContext &ctx)
                          {
                              std::vector<int> all(ctx.edit.image->annotations.size());
                              std::iota(all.begin(), all.end(), 0);
                              rasterize(ctx, all);
                          }});
}

bool AnnotateTool::draw_options(ToolContext &ctx)
{
    // the Annotations panel's own row of controls, for the active annotation or the next one drawn
    ctx.icon(ICON_MY_ANNOTATE);
    const int active = this->active(ctx.edit.image);
    // The controls sit in a table, whose cells pad their rows above and below: here that would push the row down
    // and off the bar, which is a frame tall.
    ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, 0.f);
    draw_controls(ctx, active >= 0 ? ctx.edit.image->annotations[size_t(active)] : m_style, EmSize(18.f));
    ImGui::PopStyleVar();
    ImGui::SameLine();
    ImGui::Checkbox("Show in viewport", ctx.show_annotations);
    return true;
}

void AnnotateTool::update(ToolContext &ctx)
{
    // Delete, or Backspace, which is what a laptop's keyboard has without Fn, removes the selected anchor while
    // the path can spare one, and otherwise the active annotation. Both keys are asked for every frame, which is
    // what keeps them routed here.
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

void AnnotateTool::draw(const ToolContext &ctx) const
{
    auto               draw_list = ImGui::GetBackgroundDrawList();
    const auto        &img       = ctx.edit.image;
    const VgTransform &xform     = ctx.view;

    // The handles of the active annotation, drawn over everything so they can be picked up even where the shape
    // runs under another. White on black reads over any image. Not while one is being drawn: the shape under the
    // cursor already says what is happening, and a box around a scribble is a shape the scribble is not.
    if (const int active = this->active(img); active >= 0 && *ctx.show_annotations && m_drag != Drag::Creating)
    {
        const float radius = annotation_handle_radius();
        const auto &a      = img->annotations[size_t(active)];

        // The one a press would take hold of, lit so the handle says so before it is pressed; during a
        // resize it is whichever the drag is already holding.
        const int hot = m_drag == Drag::Resizing ? m_drag_handle : handle_at(a, ImGui::GetIO().MousePos, xform, radius);

        float2    handles[Annotation::MaxHandles];
        const int count = annotation_handles(a, handles, &xform);
        for (int i = 0; i < count; ++i)
        {
            const float2 at = xform.to_screen(handles[i]);
            const float  r  = i == hot ? radius * 1.35f : radius;
            draw_list->AddRectFilled(at - r, at + r,
                                     i == hot ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32_WHITE);
            draw_list->AddRect(at - r, at + r, IM_COL32_BLACK);
        }

        // A path shows its anchors, the selected one lit, with its handles on stalks; and while it is being
        // drawn, where the next click would take it.
        const int n = path_anchor_count(a);
        if (const int k = m_pen.anchor; k >= 0 && k < n)
            for (int index : {k * 3, k * 3 + 2})
            {
                // An open path's two outer handles shape nothing and are left out, but not while it is drawn:
                // the one the last anchor leaves by shapes the span the next click adds, and both follow the
                // drag that pulls them out of a new anchor, the first among them.
                if (!m_pen.drawing && !path_handle_used(a, index))
                    continue;
                if (a.points[size_t(index)] == a.points[size_t(k) * 3 + 1])
                    continue;
                const float2 at = xform.to_screen(a.points[size_t(index)]);
                draw_list->AddLine(xform.to_screen(a.points[size_t(k) * 3 + 1]), at, IM_COL32_BLACK, 2.f);
                draw_list->AddLine(xform.to_screen(a.points[size_t(k) * 3 + 1]), at, IM_COL32_WHITE, 1.f);
                draw_list->AddCircleFilled(at, radius, IM_COL32_WHITE);
                draw_list->AddCircle(at, radius, IM_COL32_BLACK);
            }
        for (int k = 0; k < n; ++k)
        {
            const float2 at = xform.to_screen(a.points[size_t(k) * 3 + 1]);
            draw_list->AddRectFilled(at - radius, at + radius,
                                     k == m_pen.anchor ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32_WHITE);
            draw_list->AddRect(at - radius, at + radius, IM_COL32_BLACK);
        }
        // The span the next click would add, drawn as the path is: from the last anchor by the handle it leaves
        // by, to the mouse, or over the first anchor to it by the handle it is reached by, which closes the path.
        if (m_pen.drawing && n > 0 && m_drag == Drag::None && ctx.hovered)
        {
            const float2 mouse{ImGui::GetIO().MousePos};
            const bool   closes = n >= 2 && path_point_at(a, mouse, xform, radius, -1) == 1;
            const size_t last   = size_t(n) * 3 - 2;
            draw_list->AddBezierCubic(xform.to_screen(a.points[last]), xform.to_screen(a.points[last + 1]),
                                      closes ? xform.to_screen(a.points[0]) : mouse,
                                      closes ? xform.to_screen(a.points[1]) : mouse,
                                      ImGui::ColorConvertFloat4ToU32(a.stroke_color),
                                      std::max(1.f, a.stroke_width * stroke_width_scale(a, xform.scale)));
        }
    }

    // Beside the tool's icon, which the viewport draws by the mouse, what a click with the pen would do; a drag
    // that moves what is under the mouse says so with the mouse's own cursor.
    if (!img || !ctx.hovered || m_drag != Drag::None)
        return;
    const auto click = m_pen.target(img->annotations, active(img), m_shape == Annotation::Shape::Path, xform).click;
    if (const char *mark = PathPen::mark(click))
    {
        const float2 beside = float2{ImGui::GetIO().MousePos} + float2{31.f, 7.f};
        ImGui::PushFont((ImFont *)xform.font_for("sans-bold"), ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
        ImGui::AddTextAligned(draw_list, beside + float2{1.f}, IM_COL32_BLACK, mark, {0.5f, 0.5f});
        ImGui::AddTextAligned(draw_list, beside, IM_COL32_WHITE, mark, {0.5f, 0.5f});
        ImGui::PopFont();
    }
    else if (PathPen::moves(click))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
}

void AnnotateTool::frame(ToolContext &ctx)
{
    draw_menu(ctx);

    // An edit of the annotations joins the history once it has settled: with no drag under way, no widget held
    // and nothing being typed, so that each of those is one entry.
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
    // The annotation the step brought back or put back as it was is the active one afterwards, so that an
    // annotation rasterized or deleted is selected again once that is undone.
    if (img)
        if (const int changed = changed_annotation(before, img->annotations); changed >= 0)
            set_active(changed, img);

    // A path still being drawn goes on being drawn, an anchor shorter or longer; anything else lets go of the
    // anchor the pen had, which may no longer be there.
    const int  i    = active(img);
    const bool path = i >= 0 && img->annotations[size_t(i)].shape == Annotation::Shape::Path;
    m_pen           = {path && m_pen.drawing};
}

void AnnotateTool::set_shape(Annotation::Shape shape)
{
    m_shape = shape;

    // The tool's button says which shape it will draw, so the palette shows the choice without being asked.
    m_info.icon = annotation_shape_icon(shape);
}

int AnnotateTool::active(const ConstImagePtr &img) const
{
    if (!img || m_active_on != img || m_active < 0 || m_active >= int(img->annotations.size()))
        return -1;
    return m_active;
}

void AnnotateTool::set_active(int index, const ImagePtr &img)
{
    // another annotation selected is not the path the pen had hold of
    if (index != m_active)
        m_pen = {};
    m_active    = index;
    m_active_on = index < 0 ? nullptr : img;
}

void AnnotateTool::cancel_drag()
{
    // Against the image the drag began on, which is not necessarily the one that is current now.
    const auto held  = m_active_on;
    const int  index = m_active;
    if (held && index >= 0 && index < int(held->annotations.size()))
    {
        if (m_drag == Drag::Creating)
            held->annotations.erase(held->annotations.begin() + index);
        else if (m_drag != Drag::None)
            held->annotations[size_t(index)] = m_drag_start;
    }

    if (m_drag == Drag::Creating)
        set_active(-1);

    m_drag        = Drag::None;
    m_drag_handle = -1;
}

void AnnotateTool::rasterize(ToolContext &ctx, const std::vector<int> &which)
{
    if (!ctx.edit.image)
        return;
    cancel_drag();
    m_renaming = -1;

    // the files behind the fonts the overlay draws each face in, which Dear ImGui keeps for as long as the font
    const VgTransform &xform = ctx.view;
    const FontLookup   fonts = [&xform](const std::string &face)
    {
        std::vector<FontFile> files;
        if (const auto *font = (const ImFont *)xform.font_for(face))
            for (const ImFontConfig *source : font->Sources)
                files.push_back({(const unsigned char *)source->FontData, int(source->FontNo)});
        return files;
    };

    // sized as the screen shows them at this zoom, for the sizes that are in screen pixels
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

    ImGui::TextDisabled("%s %s", annotation_shape_icon(a.shape), a.display_label().c_str());
    ImGui::Separator();

    // Each item is a command, which the command palette lists too while it applies. A choice may change the
    // list, so nothing below reads the annotation again once an item has been drawn.
    const Annotation::Shape shape  = a.shape;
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
    else if (shape == Annotation::Shape::Path)
    {
        // on an anchor, what can be done to it; on the curve, an anchor where it was clicked, which only a
        // click can say
        if (menu.point >= 0)
        {
            item("Make anchor a corner", "Make anchor a corner");
            item("Delete anchor", "Delete anchor");
        }
        else if (menu.span >= 0 && menu.span < path_span_count(a) && ImGui::MenuItemEx("Insert anchor here", ""))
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

    if (becomes_path(shape))
        item("Convert annotation to path", "Convert to path");
    item("Rasterize annotation", "Rasterize");
    item("Duplicate annotation", "Duplicate");
    item("Bring annotation to front", "Bring to front");
    item("Send annotation to back", "Send to back");
    item(locked ? "Unlock annotation" : "Lock annotation", "Locked", locked);
    item(visible ? "Hide annotation" : "Show annotation", "Visible", visible);
    // the annotation itself, whether or not an anchor of it is selected, which the Delete key would take first
    if (ImGui::MenuItemEx("Delete", ICON_MY_TRASH_CAN))
    {
        list.erase(list.begin() + i);
        set_active(-1);
        record_annotation_edit(*img, "Delete annotation");
    }
    ImGui::EndPopup();
}

// How far the cursor must travel before a scribble keeps another point, and how far a point may stray from
// its neighbors before being dropped again. Both screen pixels: a stroke should record the same shape
// however far the image is zoomed.
static constexpr float k_scribble_step = 2.f, k_scribble_tolerance = 1.f;

void AnnotateTool::handle_mouse(ToolContext &ctx)
{
    auto  img = ctx.edit.image;
    auto &io  = ImGui::GetIO();

    // A drag whose image is no longer current is abandoned, half-drawn shape and all: playback or a close
    // has put something else in its place.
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

    // Slop and handle radius are screen quantities, like everything else about how an annotation looks.
    const float slop = annotation_slop(), radius = annotation_handle_radius();

    // Screen pixels per image pixel, which turns the two scribble constants into the image distances the
    // points are actually kept in.
    const VgTransform xform_for_handles = ctx.view;
    const float       xform_scale       = xform_for_handles.scale;

    auto        &list  = img->annotations;
    const float2 pixel = ctx.pixel_at_app_pos(io.MousePos);

    // A right click on an annotation selects it and opens its menu, which for a path also offers what can
    // be done to the anchor or the span under the click.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && m_drag == Drag::None)
    {
        const auto xform = ctx.view;
        if (const int i = annotation_at(list, io.MousePos, xform, slop); i >= 0)
        {
            set_active(i, ctx.edit.image);
            const Annotation &a = list[size_t(i)];
            m_menu              = {true};
            if (const int hit = path_point_at(a, io.MousePos, xform, radius, -1); hit >= 0)
                m_pen.anchor = (m_menu.point = hit) / 3;
            else
                path_span_at(a, io.MousePos, xform, path_curve_tolerance(a, xform), m_menu.span, m_menu.t);
            return;
        }
    }

    // The selected path is the pen's, unless a drag of another kind is under way; see PathPen. A drag of one of
    // its points is canceled like any other, from the path as the pen handed it over when the drag began.
    if (m_drag == Drag::None || m_drag == Drag::PathPoint)
        switch (m_pen.update(*img, active(ctx.edit.image), pixel, xform_for_handles, m_drag == Drag::PathPoint,
                             m_drag_start))
        {
        case PathPen::Result::Ignored: break;
        case PathPen::Result::DragBegan: m_drag = Drag::PathPoint; return;
        case PathPen::Result::DragEnded: m_drag = Drag::None; return;
        case PathPen::Result::Discarded: set_active(-1); return;
        case PathPen::Result::Handled: return;
        }

    // Double-clicking a text annotation on the image edits what it says, which is where it is read.
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        if (const int i = annotation_at(list, io.MousePos, ctx.view, slop);
            i >= 0 && list[size_t(i)].shape == Annotation::Shape::Text)
        {
            set_active(i, ctx.edit.image);
            m_edit_text = true;

            // The press that opened it had already taken hold of the annotation to move it.
            m_drag = Drag::None;
            return;
        }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        const auto xform  = ctx.view;
        const int  active = this->active(ctx.edit.image);

        // Handles of the annotation already selected come first: they are drawn over everything, and often
        // lie over a neighbor that would otherwise take the click.
        if (active >= 0)
            if (const int h = handle_at(list[size_t(active)], io.MousePos, xform, radius); h >= 0)
            {
                m_drag        = Drag::Resizing;
                m_drag_handle = h;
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

        // Empty space draws a new one, this being a drawing tool; the pan tool and a scroll still move the
        // view. A click that never becomes a drag is undone on release, which is how clicking away clears
        // the selection.
        Annotation a = m_style;
        a.shape      = m_shape;
        a.points     = {pixel, pixel};
        a.closed     = false;
        // a path begins with one anchor, whose handles this drag pulls out, and takes the clicks that follow
        if (a.shape == Annotation::Shape::Path)
            a.points = {pixel, pixel, pixel};
        list.push_back(a);
        set_active(int(list.size()) - 1, img);
        m_drag       = Drag::Creating;
        m_drag_start = a;
        if (a.shape == Annotation::Shape::Path)
        {
            m_pen  = {true, 0, 1, true};
            m_drag = Drag::PathPoint;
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
                // A point per frame would record how fast the cursor moved, so one is kept only once the
                // last is a couple of screen pixels behind.
                const float step = k_scribble_step / std::max(xform_scale, 1e-6f);
                if (length(pixel - a.points.back()) >= step)
                    a.points.push_back(pixel);
            }
            else
                a.p1() = pixel;
            break;

        case Drag::Moving:
        {
            // Against the annotation as it was at mouse-down, so a move never accumulates rounding.
            const float2 delta = pixel - m_grab;
            a.points           = m_drag_start.points;
            for (auto &p : a.points) p += delta;
        }
        break;

        case Drag::Resizing:
            // Dragging a corner past its opposite renumbers the handles, so the drag follows the index
            // back and keeps hold of the corner under the cursor.
            m_drag_handle = move_annotation_handle(a, m_drag_handle, pixel, &xform_for_handles);
            break;

        default: break;
        }
    }
    else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (m_drag == Drag::Creating)
        {
            // A captured scribble holds far more points than its shape needs. Simplified once, on
            // release, so what is dropped is judged against the whole stroke.
            if (a.shape == Annotation::Shape::Freehand)
                a.points = simplify_polyline(a.points, k_scribble_tolerance / std::max(xform_scale, 1e-6f));

            // A click that never became a drag leaves nothing behind: a shape with no extent is invisible
            // and cannot be taken hold of again. Text is the exception, a click being how one is placed,
            // and the panel opens its name for typing straight afterwards.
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

    // The same box the hit test uses, so what is boxed is what can be clicked.
    float2 lo, hi;
    if (!text_screen_box(a, xform, lo, hi))
        return;

    auto *draw_list = ImGui::GetBackgroundDrawList();

    // Boxed, so a selected string reads as selected. On the box itself, not a couple of pixels outside it,
    // since its corners are where the handles are and a click has to land on what it can see.
    draw_list->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Border));

    // Dear ImGui draws the caret and the selection inside InputTextEx, which cannot be called from out
    // here; the state behind it can be read, so the same marks are drawn from it.
    ImGuiInputTextState *state = ImGui::GetInputTextState(m_rename_id);
    if (!state || m_renaming != active)
        return;

    // How far into the string a byte offset is, measured the way the box was. One line, as the overlay's
    // Text command is.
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

    // Blinking as Dear ImGui's own does, so it reads as the same caret.
    if (std::fmod(state->CursorAnim, 1.20f) <= 0.80f)
    {
        const float x = place(state->GetCursorPos());
        draw_list->AddLine(lo + float2{x, 0.f}, lo + float2{x, line_h}, ImGui::GetColorU32(ImGuiCol_Text));
    }
}

/// What a row calls an annotation, cut with an ellipsis at \p width.
/**
    A text annotation is named by what it says, which can be a paragraph, so the row shows as much of it as
    it has room for.
*/
static std::string row_name(const Annotation &a, float width)
{
    std::string name =
        a.shape == Annotation::Shape::Text && a.label.empty() && !a.text.empty() ? a.text : a.display_label();

    if (ImGui::CalcTextSize(name.c_str()).x <= width)
        return name;

    const float ellipsis = ImGui::CalcTextSize("...").x;
    while (!name.empty() && ImGui::CalcTextSize(name.c_str()).x + ellipsis > width) name.pop_back();
    return name + "...";
}

/// A size, with the unit it is measured in chosen from a menu at the end of the field.
/**
    The protocol carries a scale kind on each of the two sizes it has, so both are offered: image pixels,
    which zoom with what they mark, and screen pixels, which do not. Switching converts \p value at the
    current \p scale, so what is on screen does not jump when the unit under it changes.
*/
static bool size_drag(const char *id, float &value, bool &relative, float speed, float lo_limit, float hi_limit,
                      float scale, float width)
{
    const ImGuiStyle &style  = ImGui::GetStyle();
    const float       arrow  = ImGui::GetFrameHeight();
    const char       *format = relative ? "%.2f img" : "%.1f px";

    ImGui::PushID(id);

    // DragFloat centers its value across the whole frame with no way to ask for anything else, which in a
    // narrow field runs it under the menu. So the drag is given nothing to draw and the value is drawn
    // here, centered in what the menu leaves. While it is being typed into, the input box draws its own.
    const bool typing = ImGui::TempInputIsActive(ImGui::GetID("##value"));

    // The drag takes the whole width and the menu is laid over its right-hand end, so the two read as one
    // frame.
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetNextItemWidth(width);
    bool changed = ImGui::DragFloat("##value", &value, speed, lo_limit, hi_limit, typing ? format : "");
    ImGui::SetItemTooltip("%s", relative ? "Image pixels: zooms with what it marks."
                                         : "Screen pixels: the same size however far the view is zoomed.");

    const ImVec2 field_lo = ImGui::GetItemRectMin(), field_hi = ImGui::GetItemRectMax();
    const ImVec2 resume = ImGui::GetCursorScreenPos();

    // Drawn the way BeginCombo draws its own arrow: a button-colored box over the end of the frame, rounded
    // on the right, with the arrow inset by the frame padding at full size.
    const ImVec2 at{field_hi.x - arrow, field_lo.y};
    ImGui::SetCursorScreenPos(at);
    const bool clicked = ImGui::InvisibleButton("##units", ImVec2(arrow, field_hi.y - field_lo.y));

    auto *draw_list = ImGui::GetWindowDrawList();
    draw_list->AddRectFilled(at, field_hi,
                             ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button),
                             style.FrameRounding, ImDrawFlags_RoundCornersRight);
    ImGui::RenderArrow(draw_list, ImVec2(at.x + style.FramePadding.y, at.y + style.FramePadding.y),
                       ImGui::GetColorU32(ImGuiCol_Text), ImGuiDir_Down, 1.f);

    ImGui::SetItemTooltip("The unit this size is measured in.");

    if (!typing)
    {
        char shown[64];
        snprintf(shown, sizeof(shown), format, value);

        // Centered in what the menu leaves, and cut off there: a value too long for the room would run
        // under the arrow, which is what a narrow panel produces.
        ImGui::RenderTextClipped(ImVec2(field_lo.x + style.FramePadding.x, field_lo.y), ImVec2(at.x, field_hi.y), shown,
                                 nullptr, nullptr, ImVec2(0.5f, 0.5f));
    }

    // The menu was placed by hand, so the layout goes on from where the field left it.
    ImGui::SetCursorScreenPos(resume);

    if (clicked)
        ImGui::OpenPopup("##units");

    // Under the field's own bottom-left, where a combo puts its list, instead of wherever the cursor was.
    ImGui::SetNextWindowPos(ImVec2(field_lo.x, field_hi.y));
    if (ImGui::BeginPopup("##units"))
    {
        // Converted at the zoom it is switched under, so the size on screen is what it was.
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

    // Taken before anything below flattens them, for the popup that wants ordinary widgets: the rows put
    // both to nothing so their buttons sit against each other and stay one line tall.
    const ImVec2 frame_padding  = ImGui::GetStyle().FramePadding;
    const float  item_spacing_x = ImGui::GetStyle().ItemSpacing.x;

    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 0.f);
    ImGui::Checkbox("Show annotations in viewport", &*ctx.show_annotations);
    ImGui::PopStyleVar();

    // One row of controls, editing whichever annotation is selected, or the look the next one will be drawn
    // with when none is. The same widgets either way, so there is nothing to learn twice.
    Annotation &edited = active >= 0 ? list[size_t(active)] : m_style;
    draw_controls(ctx, edited);

    // The viewport asks for this when a text annotation is placed with a click, which leaves it saying
    // nothing, and when one is double-clicked to be edited. Both open its row for typing.
    if (m_edit_text && active >= 0)
    {
        m_renaming   = active;
        m_rename_was = list[size_t(active)].text;
        snprintf(m_rename, sizeof(m_rename), "%s", m_rename_was.c_str());
    }

    // Applied after the list is drawn: removing a row mid-list renumbers the ones still to come.
    int erase = -1, rasterize = -1;

    // Where the rows are, so a drag can say which one the cursor is over.
    float first_row_top = 0.f, row_height = 0.f;

    // The same table the Images panel's list is: an outer border, striped rows, and rows reaching the
    // full width. A child window would inset them by its padding.
    static constexpr ImGuiTableFlags table_flags = ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingFixedFit |
                                                   ImGuiTableFlags_BordersOuter | ImGuiTableFlags_RowBg |
                                                   ImGuiTableFlags_ScrollY;

    if (ImGui::BeginTable("AnnotationList", 1, table_flags))
    {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

        // A row is as tall as its text, like the Images panel's, and its buttons sit against each other:
        // each already carries its own highlight, which is all the separation they need. No frame padding
        // either, which would otherwise be subtracted from a square button and push its glyph off center.
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.f, 0.f));
        ImGui::PushStyleVarX(ImGuiStyleVar_ItemSpacing, 0.f);

        // Square, and big enough for the widest glyph any of these buttons draws: an icon is wider than the
        // font size it is drawn at, so a square of that would clip it.
        float side = ImGui::GetTextLineHeight();
        for (const char *icon : {ICON_MY_VISIBILITY, ICON_MY_VISIBILITY_OFF, ICON_MY_LOCK, ICON_MY_LOCK_OPEN,
                                 ICON_MY_SMOOTH, ICON_MY_POLYLINE, ICON_MY_FONT, ICON_MY_TRASH_CAN, ICON_MY_BRUSH,
                                 ICON_MY_SHAPE_PATH, ICON_MY_LINK, ICON_MY_UNLINK})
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

        // The renderer's own overlay, listed but never edited: it belongs to the process sending it, and
        // this is the one place overlays are switched on and off.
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
            // the buttons the row ends with: rasterize and delete, and before them one that makes it a path
            const bool  convertible = becomes_path(a.shape);
            const float ending      = (convertible ? 3.f : 2.f) * icon_sz.x;

            // The highlight goes down first and spans the row, with everything else drawn back over it,
            // so selecting reads across the whole row.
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

            // Which row a press took hold of. ImGui's active item cannot say: its id is this row's index,
            // and reordering moves annotations between indices, so it would stay on the row number and the
            // list would flicker between two orders.
            if (ImGui::IsItemActivated())
                m_row_drag = i;

            // Taken while the selectable is the item under the cursor, and acted on below, once the name
            // it applies to has been drawn.
            const bool renamed_here = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

            // Where the rows sit, for the reorder below. The pitch is measured between the first two rather
            // than assumed, since a table decides row heights for itself.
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
            flat_toggle(ICON_MY_LOCK, ICON_MY_LOCK_OPEN, a.locked,
                        "A locked annotation cannot be picked up in the viewport.");

            // One column, whatever the shape has to put in it: a scribble runs a curve through its points,
            // a text annotation picks its face and size, and the rest hold the place so the shape icons
            // beside them still line up.
            if (a.shape == Annotation::Shape::Freehand)
            {
                if (flat_toggle(ICON_MY_SMOOTH, ICON_MY_POLYLINE, a.smooth,
                                "Draw this scribble as a curve through its points."))
                    m_style.smooth = a.smooth;
            }
            else if (a.shape == Annotation::Shape::Path)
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

            if (m_renaming == i)
            {
                // Only the name becomes a field; the icons stay where they are, so a row does not
                // rearrange itself the moment it is renamed.
                ImGui::TextUnformatted(annotation_shape_icon(a.shape));
                ImGui::SameLine();

                // Focused the frame it appears, so the name can be typed straight away; once it holds the
                // focus it is the active item, so this stops asking for it. Enter or clicking away keeps
                // the name, and Escape drops it, InputText restoring its own buffer.
                if (!ImGui::IsAnyItemActive())
                    ImGui::SetKeyboardFocusHere();

                const float field_w = row_x + row_w - ending - ImGui::GetCursorPosX();

                ImGui::SetNextItemWidth(field_w);
                const bool typed =
                    ImGui::InputTextWithHint("##rename", a.display_label().c_str(), m_rename, sizeof(m_rename));

                // So the viewport can find this field's caret and selection and show them on the image.
                m_rename_id = ImGui::GetItemID();

                // Focusing a field from code selects all of it; an edit opened from the image continues
                // what is already there, so the caret goes to the end instead.
                if (m_edit_text)
                    if (auto *state = ImGui::GetInputTextState(m_rename_id))
                    {
                        state->ReloadUserBufAndMoveToEnd();
                        m_edit_text = false;
                    }

                // For a text annotation the row's name is what it says, so this is how the text is typed,
                // and it is written as it is typed, so the image shows it before the field is left.
                auto &named = a.shape == Annotation::Shape::Text ? a.text : a.label;
                if (typed)
                    named = m_rename;

                if (ImGui::IsItemDeactivated())
                {
                    // Escape asks for what was there before, and every keystroke has already been applied.
                    if (!ImGui::IsItemDeactivatedAfterEdit())
                        named = m_rename_was;
                    m_renaming  = -1;
                    m_edit_text = false;

                    // A text annotation with nothing to say is not kept: placing one and thinking better
                    // of it leaves nothing behind, as a click that never became a drag does.
                    if (a.shape == Annotation::Shape::Text && a.text.empty())
                        erase = i;
                }
            }
            else
            {
                const float name_w = row_x + row_w - ending - ImGui::GetCursorPosX() -
                                     ImGui::CalcTextSize(annotation_shape_icon(a.shape)).x - ImGui::CalcTextSize(" ").x;
                ImGui::TextUnformatted(
                    fmt::format("{} {}", annotation_shape_icon(a.shape), row_name(a, name_w)).c_str());

                // Double-clicking the row renames it in place, which is where the name is read.
                if (renamed_here)
                {
                    m_renaming   = i;
                    m_rename_was = a.shape == Annotation::Shape::Text ? a.text : a.label;
                    snprintf(m_rename, sizeof(m_rename), "%s", m_rename_was.c_str());
                }
            }

            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(row_x + row_w - ending);
            if (convertible)
            {
                if (ImGui::FlatButton(ICON_MY_SHAPE_PATH, false, icon_sz))
                {
                    a = to_path(a);
                    set_active(i, ctx.edit.image);
                }
                ImGui::SetItemTooltip("Make this a path, whose anchors and handles the annotate tool edits.");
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

            ImGui::PopID();
        }

        ImGui::PopStyleVar(2);
        ImGui::EndTable();
    }

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        m_row_drag = -1;

    // The row the cursor is over now, which a fast drag can be several away from. The list is drawn in
    // order, so moving a row is what puts one annotation in front of another.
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

            // What is selected is the annotation, not the row it was in, so the selection follows it.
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
        // The row being renamed is about to be a different annotation, or none.
        m_renaming = -1;

        list.erase(list.begin() + erase);
        // The rows after it have shifted down, so what was selected has to shift with them.
        if (active == erase)
            set_active(-1);
        else if (active > erase)
            set_active(active - 1, img);
    }
}

/// The "Add:" label and the picker that says which shape the tool draws next, as one table cell.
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
    const std::string preview =
        named ? fmt::format("{} {}", annotation_shape_icon(m_shape), annotation_shape_name(m_shape))
              : annotation_shape_icon(m_shape);
    if (ImGui::BeginCombo("##shape", preview.c_str()))
    {
        for (int n = 0; n < int(Annotation::Shape::COUNT); ++n)
        {
            const auto shape = Annotation::Shape(n);
            // The names are always spelled out in the list, whatever the closed control has room for.
            const bool is_selected = shape == m_shape;
            if (ImGui::Selectable(
                    fmt::format("{} {}", annotation_shape_icon(shape), annotation_shape_name(shape)).c_str(),
                    is_selected))
                set_shape(shape);
            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Which shape the annotate tool draws next.");
}

bool AnnotateTool::draw_flyout(bool vertical)
{
    // a mark in the button's corner, as a palette has on a tool that keeps others behind it
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const float  s = 0.13f * (hi.x - lo.x), inset = 0.06f * (hi.x - lo.x);
    const ImVec2 corner(hi.x - inset, hi.y - inset);
    ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(corner.x - s, corner.y), corner,
                                                  ImVec2(corner.x, corner.y - s), ImGui::GetColorU32(ImGuiCol_Text));

    // Held down this long the button opens its shapes, where a click would have chosen the tool. The popup then
    // keeps the release from the button, so it is not also taken as that click.
    constexpr float k_hold = 0.35f;
    if (!ImGui::IsPopupOpen("##AnnotationShapes") &&
        ((ImGui::IsItemActive() && ImGui::GetIO().MouseDownDuration[ImGuiMouseButton_Left] > k_hold) ||
         ImGui::IsItemClicked(ImGuiMouseButton_Right)))
        ImGui::OpenPopup("##AnnotationShapes");

    if (!ImGui::BeginPopup("##AnnotationShapes"))
        return false;
    bool chosen = false;
    // across a palette that runs down, and down one that runs across
    for (int n = 0; n < int(Annotation::Shape::COUNT); ++n)
    {
        const auto shape    = Annotation::Shape(n);
        bool       selected = shape == m_shape;
        if (n && vertical)
            ImGui::SameLine();
        if (ImGui::IconButton(fmt::format("{}##{}", annotation_shape_icon(shape), annotation_shape_name(shape)).c_str(),
                              &selected))
        {
            set_shape(shape);
            chosen = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemTooltip("%s", annotation_shape_name(shape));
    }
    ImGui::EndPopup();
    return chosen;
}

void AnnotateTool::draw_font_popup(const ToolContext &ctx, Annotation &a, const ImVec2 &frame_padding,
                                   float item_spacing_x)
{
    if (!ImGui::BeginPopup("##font"))
        return;

    // The rows flatten their padding to stay one line tall; a popup off one of them is an ordinary window
    // and wants ordinary widgets. Its own two rows sit closer than the default, which is spaced for a
    // window.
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

    // Which corner or edge of the string lands on the point it was placed at, which is what NanoVG's
    // align flags say. Each square carries a dot where its own anchor sits, drawn because FontAwesome has
    // no diagonal arrows and four of the nine would be blank under it. Baseline is the tenth position and
    // has no square; only a renderer sends it.
    constexpr int h_of[3] = {VgCommand::TextAlign_Left, VgCommand::TextAlign_Center, VgCommand::TextAlign_Right};
    constexpr int v_of[3] = {VgCommand::TextAlign_Top, VgCommand::TextAlign_Middle, VgCommand::TextAlign_Bottom};

    static const char *const rows[3] = {"top", "middle", "bottom"};
    static const char *const cols[3] = {"left", "center", "right"};

    const float side = ImGui::GetFrameHeight() * 0.8f;
    const float grid = 3.f * side + 2.f;

    // Set against the middle of the grid. The offset goes inside the label's own group; outside it, it
    // would move the first square alone, the other two lining up with the line the label left behind.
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

            // The dot sits where this square's own anchor would, so a square says what it does.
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

    // Icon alone, or icon and name once the row can spare the difference. It snaps between the two rather
    // than growing with the panel, so the control does not change size as the panel is resized. Both widths
    // leave room for the drop-down arrow, which is a frame wide at the right-hand end.
    const float arrow_w   = ImGui::GetFrameHeight();
    const float combo_pad = 2.f * style.FramePadding.x + arrow_w;

    float names_w = 0.f;
    for (int n = 0; n < int(Annotation::Shape::COUNT); ++n)
        names_w = std::max(names_w, ImGui::CalcTextSize(annotation_shape_name(Annotation::Shape(n))).x);

    const float combo_narrow = ImGui::IconSize().x + combo_pad;
    const float combo_wide   = ImGui::IconSize().x + style.ItemInnerSpacing.x + names_w + combo_pad;

    // "Add:" and the picker share a column, separated by their own spacing: in columns of their own the
    // cell padding between them would set the label further from what it labels than from the drag beside.
    const float add_text_w = ImGui::CalcTextSize("Add:").x + style.ItemInnerSpacing.x;
    const float colors_w   = ImGui::GetFrameHeight();
    const float width_min  = EmSize(3.5f);

    // Spare width all goes to the width drag, until there is enough of it for the picker to spell its
    // names out as well.
    const float avail = width > 0.f ? width : ImGui::GetContentRegionAvail().x;
    const bool  named = avail >= colors_w + width_min + add_text_w + combo_wide + 3.f * style.CellPadding.x;

    // Narrower still and the word goes too, before the columns start running over one another; the picker's
    // own icon says what it is.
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

        ImGui::TableNextColumn();
        bool restyled = ImGui::StrokeFillSwatches("Colors", a.stroke_color, a.fill_color);

        ImGui::TableNextColumn();
        restyled |= size_drag("width", a.stroke_width, a.stroke_width_relative, 0.05f, 0.01f, 512.f, ctx.view.scale,
                              ImGui::GetContentRegionAvail().x);

        // Restyling the selected annotation also sets what the next one will look like, so a color or a
        // width chosen once carries forward instead of being forgotten when the selection is dropped.
        if (restyled && &a != &m_style)
        {
            m_style.stroke_color          = a.stroke_color;
            m_style.fill_color            = a.fill_color;
            m_style.stroke_width          = a.stroke_width;
            m_style.stroke_width_relative = a.stroke_width_relative;
        }

        ImGui::EndTable();
    }
}
