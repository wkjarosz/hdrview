//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "edit/pen.h"

#include "edit/undo.h"
#include "image.h"

#include <hello_imgui/hello_imgui.h>
#include <imgui.h>

float resize_handle_radius() { return std::round(0.375f * HelloImGui::EmSize()); }
float annotation_handle_radius() { return 0.3f * HelloImGui::EmSize(); }
float annotation_slop() { return 0.25f * HelloImGui::EmSize(); }
float path_curve_tolerance(const Annotation &a, const VgTransform &xform)
{
    return annotation_slop() + 0.5f * a.stroke_width * stroke_width_scale(a, xform.scale);
}

ImGuiMouseCursor resize_cursor(const Annotation &a, int index, const VgTransform &xform)
{
    if (index < 0 || index >= Annotation::MaxHandles || a.shape == Annotation::Shape::Line ||
        a.shape == Annotation::Shape::Arrow)
        return ImGuiMouseCursor_ResizeAll;

    // the outward direction at each handle before the rotation, in the order of annotation_handles()
    static constexpr float out[Annotation::MaxHandles][2] = {{-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}, {-1.f, 1.f},
                                                             {0.f, -1.f},  {1.f, 0.f},  {0.f, 1.f}, {-1.f, 0.f}};
    const float            c = std::cos(a.angle), s = std::sin(a.angle), x = out[index][0], y = out[index][1];
    // that direction on screen, after the rotation
    const float2 way = xform.to_screen(a.p0() + float2{c * x - s * y, s * x + c * y}) - xform.to_screen(a.p0());

    // the nearest multiple of 45 degrees; opposite directions share a cursor
    static constexpr ImGuiMouseCursor cursors[4] = {ImGuiMouseCursor_ResizeEW, ImGuiMouseCursor_ResizeNWSE,
                                                    ImGuiMouseCursor_ResizeNS, ImGuiMouseCursor_ResizeNESW};
    const int                         eighth     = int(std::lround(std::atan2(way.y, way.x) / (0.25f * float(M_PI))));
    return cursors[(eighth + 8) % 4];
}

PathPen::Target PathPen::target(const std::vector<Annotation> &list, int selected, bool draws_paths,
                                const VgTransform &xform) const
{
    const auto  &io     = ImGui::GetIO();
    const float2 mouse  = io.MousePos;
    const float  radius = annotation_handle_radius();
    Target       target;

    // with no path selected, a click on empty space begins a path if the tool draws paths
    if (selected < 0 || selected >= int(list.size()) || !list[size_t(selected)].has_anchors())
    {
        if (draws_paths && annotation_at(list, mouse, xform, annotation_slop()) < 0)
            target.click = Click::AddAnchor;
        return target;
    }

    const Annotation &a = list[size_t(selected)];
    if (drawing)
    {
        const bool closes = path_anchor_count(a) >= 2 && path_point_at(a, mouse, xform, radius, -1) == 1;
        target.click      = closes ? Click::ClosePath : Click::AddAnchor;
        return target;
    }

    if (target.point = path_point_at(a, mouse, xform, radius, anchor); target.point >= 0)
    {
        if (target.point % 3 != 1)
            target.click = io.KeyAlt ? Click::BreakHandle : Click::MoveHandle;
        else if (io.KeyCtrl && path_anchor_count(a) > 2)
            target.click = Click::RemoveAnchor;
        else
            target.click = io.KeyAlt ? Click::PullHandles : Click::MoveAnchor;
    }
    else if (io.KeyCtrl && path_span_at(a, mouse, xform, path_curve_tolerance(a, xform), target.span, target.t))
        target.click = Click::InsertAnchor;
    return target;
}

const char *PathPen::mark(Click click)
{
    switch (click)
    {
    case Click::AddAnchor:
    case Click::InsertAnchor: return "+";
    case Click::RemoveAnchor: return "-";
    case Click::ClosePath: return "o";
    case Click::PullHandles:
    case Click::BreakHandle: return "^";
    default: return nullptr;
    }
}

PathPen::Result PathPen::update(Image &img, int selected, float2 pixel, const VgTransform &xform, bool dragging,
                                Annotation &before)
{
    auto &list = img.annotations;
    if (selected < 0 || selected >= int(list.size()) || !list[size_t(selected)].has_anchors())
        return Result::Ignored;

    auto        &io    = ImGui::GetIO();
    const float2 mouse = io.MousePos;
    Annotation  &a     = list[size_t(selected)];
    const int    n     = path_anchor_count(a);
    anchor             = std::min(anchor, n - 1);

    if (dragging)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            return Result::DragEnded;
        if (pulling)
            pull_path_handles(a, point / 3, pixel);
        else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) // a click only selects the point
            // with Alt the opposite handle stays put, which makes the anchor a corner
            move_path_point(a, point, pixel + grab, !io.KeyAlt);
        return Result::Handled;
    }

    if (drawing)
    {
        // a path with one anchor is invisible and cannot be selected again
        const auto end_or_discard = [&]
        {
            if (n >= 2)
                return Result::Handled;
            list.erase(list.begin() + selected);
            *this = {};
            return Result::Discarded;
        };

        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) ||
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            drawing = false;
            return end_or_discard();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            if (n < 2)
                return end_or_discard();
            a.points.resize(size_t(n - 1) * 3);
            anchor = n - 2;
        }
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            before = a;
            if (target(list, selected, true, xform).click == Click::ClosePath)
            {
                a.closed = true;
                drawing  = false;
                anchor   = 0;
            }
            else
            {
                append_path_anchor(a, pixel);
                anchor  = n;
                point   = n * 3 + 1;
                pulling = true;
                return Result::DragBegan;
            }
        }
        return Result::Handled;
    }

    // A double click on the curve, away from the existing anchors, inserts an anchor there.
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        int   span;
        float t;
        if (path_point_at(a, mouse, xform, annotation_handle_radius(), anchor) < 0 &&
            path_span_at(a, mouse, xform, path_curve_tolerance(a, xform), span, t))
        {
            anchor = insert_path_anchor(a, span, t);
            record_annotation_edit(img, "Insert anchor");
            return Result::Handled;
        }
    }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        const Target hit = target(list, selected, true, xform);
        switch (hit.click)
        {
        case Click::RemoveAnchor:
            remove_path_anchor(a, hit.point / 3);
            anchor = -1;
            record_annotation_edit(img, "Delete anchor");
            return Result::Handled;
        case Click::InsertAnchor:
            anchor = insert_path_anchor(a, hit.span, hit.t);
            record_annotation_edit(img, "Insert anchor");
            return Result::Handled;
        case Click::MoveAnchor:
        case Click::PullHandles:
        case Click::MoveHandle:
        case Click::BreakHandle:
            before  = a;
            point   = hit.point;
            anchor  = hit.point / 3;
            pulling = hit.click == Click::PullHandles;
            grab    = a.points[size_t(point)] - pixel;
            return Result::DragBegan;
        // any other click deselects the anchor and is left to the caller, which handles the whole path
        default: anchor = -1; break;
        }
    }
    return Result::Ignored;
}
