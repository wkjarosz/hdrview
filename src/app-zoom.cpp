#include "app.h"
#include "image.h"
#include "imgui_internal.h"
#include "platform_utils.h"

#include <cmath>

using namespace std;
using namespace HelloImGui;

namespace
{
/// The display window the view shows \p img in, empty without one.
Box2f display_window_of(const ConstImagePtr &img) { return img ? Box2f{img->display_window} : Box2f{float2{0.f}}; }

/// The display window of the image \p preview shows: a reshaping edit's result, or else \p img.
Box2f previewed_window(const EditPreview &preview, const ConstImagePtr &img)
{
    const auto window = preview.window();
    return window ? Box2f{*window} : display_window_of(img);
}
} // namespace

/**
    Mirrors a pixel coordinate about a display window, along whichever axes are flipped.

    Pixel coordinates are continuous, with pixel \c i covering <tt>[i, i+1)</tt>, so the mirror of the
    whole window <tt>[0, max)</tt> is <tt>max - p</tt>, the same convention image_position() passes to the
    shader. Since this is an involution, pixel_at_vp_pos() and vp_pos_at_pixel() are inverses, flipped or not.
*/
float2 HDRViewApp::flip_pixel(float2 pixel, const Box2f &display_window) const
{ return select(m_flip, display_window.max - pixel, pixel); }

float2 HDRViewApp::pixel_at_vp_pos(float2 vp_pos) const
{ return pixel_at_vp_pos(vp_pos, display_window_of(current_image())); }

float2 HDRViewApp::vp_pos_at_pixel(float2 pixel) const
{ return vp_pos_at_pixel(pixel, display_window_of(current_image())); }

float2 HDRViewApp::pixel_at_vp_pos(float2 vp_pos, const Box2f &display_window) const
{ return flip_pixel((vp_pos - (m_translate + center_offset(display_window))) / m_zoom, display_window); }

float2 HDRViewApp::vp_pos_at_pixel(float2 pixel, const Box2f &display_window) const
{ return m_zoom * flip_pixel(pixel, display_window) + (m_translate + center_offset(display_window)); }

void HDRViewApp::set_zoom(float zoom)
{
    // The fit-to-window ratios divide by a window's size, which is zero for a degenerate window, and clamp()
    // passes the resulting NaN through, since both of its comparisons are false for NaN.
    m_zoom = std::isfinite(zoom) ? clamp(zoom, MIN_ZOOM, MAX_ZOOM) : 1.f;
}

void HDRViewApp::fit_window(const Box2f &window, bool fill)
{
    const float2 ratios = viewport_size() / window.size();
    set_zoom(fill ? maxelem(ratios) : minelem(ratios));
    reposition_pixel_to_vp_pos(viewport_size() / 2.f, window.center());
}

void HDRViewApp::fit_view(ViewWindow window, bool fill)
{
    auto img = current_image();
    if (!img)
        return;
    const Box2i box = window == ViewWindow_Display ? img->display_window
                      : window == ViewWindow_Data  ? img->data_window
                                                   : m_roi;
    if (box.has_volume())
        fit_window(Box2f{box}, fill);
}

void HDRViewApp::auto_fit_viewport()
{
    for (bool fill : {false, true})
        for (ViewWindow w = 0; w < ViewWindow_COUNT; ++w)
            if (m_fit.automatic[fill][w])
                fit_view(w, fill);
}

float HDRViewApp::zoom_level() const { return log(m_zoom * pixel_ratio()) / log(m_zoom_sensitivity); }

void HDRViewApp::set_zoom_level(float level) { set_zoom(std::pow(m_zoom_sensitivity, level) / pixel_ratio()); }

void HDRViewApp::zoom_at_vp_pos(float amount, float2 focus_vp_pos)
{
    if (amount != 0.f)
        scale_at_vp_pos(std::pow(m_zoom_sensitivity, amount), focus_vp_pos);
}

void HDRViewApp::scale_at_vp_pos(float scale, float2 focus_vp_pos)
{
    const float2 focused_pixel = pixel_at_vp_pos(focus_vp_pos);
    set_zoom(scale * m_zoom);
    reposition_pixel_to_vp_pos(focus_vp_pos, focused_pixel);
}

void HDRViewApp::zoom_step(int direction, float2 focus_vp_pos)
{
    // This offset prevents float error in log2() from rounding a power-of-two zoom to the wrong side. It is far too
    // small to reach the neighboring stop.
    constexpr float epsilon = 1e-4f;

    // the next power of two strictly above or below the current zoom, whether or not the zoom is one itself
    const float level = std::log2(m_zoom);
    const float next  = direction > 0 ? std::floor(level + epsilon) + 1.f : std::ceil(level - epsilon) - 1.f;
    scale_at_vp_pos(std::pow(2.f, next) / m_zoom, focus_vp_pos);
}

void HDRViewApp::zoom_in() { zoom_step(1, viewport_size() / 2.f); }
void HDRViewApp::zoom_out() { zoom_step(-1, viewport_size() / 2.f); }

void HDRViewApp::reposition_pixel_to_vp_pos(float2 position, float2 pixel)
{
    // Calculate where the new offset must be in order to satisfy the image position equation.
    const Box2f w = display_window_of(current_image());
    m_translate   = position - (flip_pixel(pixel, w) * m_zoom) - center_offset(w);
}

float HDRViewApp::pixel_ratio() const { return ImGui::GetIO().DisplayFramebufferScale.x; }

float2 HDRViewApp::center_offset(const Box2f &display_window) const
{
    const Box2f dw{display_window.min * m_zoom, display_window.max * m_zoom};
    // We center the display window in the viewport. Unflipped, the mapping is zoom*pixel + offset, so we must
    // shift the window's min corner back to the viewport's margin; flipped, it is
    // zoom*(display_window.max - pixel) + offset, which already puts that corner at zero.
    return (viewport_size() - dw.size()) / 2.f - select(m_flip, float2{0.f}, dw.min);
}

// The quad over which the image shader samples an image spans its data window, with uv 0 at the min corner and
// uv 1 at the max corner. Both ends come from vp_pos_at_pixel(), so the drawn image, the overlays and the pixel
// readouts share one transform, including the display window a flip mirrors about, always the current image's.
float2 HDRViewApp::image_position(ConstImagePtr img) const
{
    const Box2f dw = img ? Box2f{img->data_window} : Box2f{{0, 0}, {0, 0}};
    return vp_pos_at_pixel(dw.min) / viewport_size();
}

float2 HDRViewApp::image_scale(ConstImagePtr img) const
{
    const Box2f dw = img ? Box2f{img->data_window} : Box2f{{0, 0}, {0, 0}};
    return (vp_pos_at_pixel(dw.max) - vp_pos_at_pixel(dw.min)) / viewport_size();
}

int HDRViewApp::next_visible_image_index(int index, Direction_ direction) const
{
    return next_matching_index(m_images, index, [](size_t, const ImagePtr &img) { return img->visible; }, direction);
}

int HDRViewApp::nth_visible_image_index(int n) const
{
    return int(n < (int)m_visible_images.size() ? m_visible_images[n] : m_images.size());
    // nth_matching_index(m_images, (size_t)n, [](size_t, const ImagePtr &img) { return img->visible; });
}

int HDRViewApp::image_index(ConstImagePtr img) const
{
    for (int i = 0; i < num_images(); ++i)
        if (m_images[i] == img)
            return i;
    return -1; // not found
}

float4 HDRViewApp::pixel_value(int2 p, bool raw, int which_image) const
{
    auto img1 = current_image();
    auto img2 = reference_image();

    // the channels the viewer shows of one image, isolated with that image's own alpha as the shader does
    auto shown = [&](const ConstImagePtr &img, Target_ target)
    {
        return img ? shader::choose_channel(img->rgba_pixel(p, target), m_channel,
                                            img->transparency == TransparencyType_Straight)
                   : float4{0.f};
    };

    float4 value{0.f};
    if (which_image == 0)
        value = raw ? (img1 ? img1->raw_pixel(p, Target_Primary) : float4{0.f}) : shown(img1, Target_Primary);
    else if (which_image == 1)
        value = raw ? (img2 ? img2->raw_pixel(p, Target_Secondary) : float4{0.f}) : shown(img2, Target_Secondary);
    else if (which_image == 2)
        // the shader blends only when there is a reference to blend with
        value = img2 ? blend(shown(img1, Target_Primary), shown(img2, Target_Secondary), m_blend_mode)
                     : shown(img1, Target_Primary);

    return raw ? value : tonemap_value(value);
}

float4 HDRViewApp::tonemap_value(float4 value) const { return tonemap_value(value, m_rolloff); }

float4 HDRViewApp::tonemap_value(float4 value, const Rolloff &rolloff) const
{
    // the image shader's exposure, tonemap and rolloff steps, as main() in image-shader.sglsl applies them
    float4 shown = ::tonemap(shader::expose(value, powf(2.f, m_exposure_live), m_offset_live), m_gamma_live,
                             m_tonemap, m_colormaps[m_colormap_index], m_reverse_colormap);
    if (rolloff.enabled)
        shown =
            shader::roll_off(shown, m_tonemap, rolloff.preserve_hue, rolloff.ceiling, rolloff.has_peak, rolloff.peak);
    return shown;
}

void HDRViewApp::calculate_viewport()
{
    auto &io = ImGui::GetIO();
    // The viewport is the central dockspace node, or the whole window before the dockspace exists. Both are in
    // logical pixels, the same space as io.DisplaySize and ImGui's MousePos.
    spdlog::trace("DisplayFramebufferScale: {}, DpiWindowSizeFactor: {}, FontScaleDpi: {}",
                  float2{io.DisplayFramebufferScale}, DpiWindowSizeFactor(), ImGui::GetStyle().FontScaleDpi);
    m_viewport_min  = {0.f, 0.f};
    m_viewport_size = io.DisplaySize;
    if (auto id = m_params.dockingParams.dockSpaceIdFromName("MainDockSpace"))
        if (auto central_node = ImGui::DockBuilderGetCentralNode(*id))
        {
            m_viewport_size = central_node->Size;
            m_viewport_min  = central_node->Pos;
        }
}

/// One notch of a discrete mouse wheel, in the units a precise scrolling device reports.
static constexpr float k_units_per_notch = 10.f;

/// Converts a wheel delta to one scale, for any kind of device.
/**
    Every desktop backend reports a discrete wheel as one whole unit per notch, and a precise device
    (a trackpad) as a stream of small fractions adding up to many units over a gesture. Only the magnitude
    distinguishes the two, so we treat a whole-numbered delta as notches and scale it to the rate of the
    fractions. We keep the classification for the length of a gesture, so a precise device that reports a
    whole unit partway through does not cause a jump.

    A browser reports every device in pixels, which the web backend divides by 100, about one notch. The precise
    devices of the desktop backends report pixels divided by 10, so on the web we multiply every delta by 10.
*/
static float2 scroll_units(float2 wheel)
{
#if defined(__EMSCRIPTEN__)
    return wheel * k_units_per_notch;
#else
    // the number of frames without wheel input after which we treat the next event as a new gesture
    constexpr int k_scroll_gesture_gap = 10;

    static bool discrete         = true;
    static int  last_input_frame = 0;

    if (wheel == float2{0.f})
        return wheel;

    const int frame = ImGui::GetFrameCount();
    if (frame - last_input_frame > k_scroll_gesture_gap)
        discrete = true;
    last_input_frame = frame;

    if (wheel != round(wheel))
        discrete = false;

    return discrete ? wheel * k_units_per_notch : wheel;
#endif
}

std::optional<float2> HDRViewApp::preview_uv(float2 vp_pos) const
{
    const EditPreview *preview = edit_preview();
    if (!preview)
        return std::nullopt;
    const Box2f w = previewed_window(*preview, current_image());
    return (pixel_at_vp_pos(vp_pos, w) - w.min) / w.size();
}

void HDRViewApp::handle_mouse_interaction()
{
    auto       &io             = ImGui::GetIO();
    const float trackpad_pinch = take_trackpad_pinch(); // every frame, so that a pinch elsewhere is discarded
#if defined(__EMSCRIPTEN__)
    // Safari hides the system's cursor on every key press, and a held Space repeats, so we have Dear ImGui draw the
    // cursor while Space pans
    io.MouseDrawCursor = space_pans() && mouse_over_viewport();
#endif
    if (!current_image())
        return;

    // Two fingers move and scale the image with them. RectPinch() clips its rectangle to the current window, which
    // here is Dear ImGui's fallback window, so we replace that window's clip rectangle around the call. We do not
    // use PushClipRect(), because it marks the window as used, which shows it.
    const ImRect viewport{app_pos_at_vp_pos(float2{0.f}), app_pos_at_vp_pos(viewport_size())};
    ImRect      &clip_rect      = ImGui::GetCurrentWindowRead()->ClipRect;
    const ImRect saved          = clip_rect;
    clip_rect                   = viewport;
    const ImGuiTouchPinch pinch = ImGuiTouch::RectPinch(ImHashStr("ViewportPinch"), viewport.Min, viewport.Max);
    clip_rect                   = saved;
    m_pinching                  = pinch.Active || pinch.Ended;
    if (pinch.Active)
    {
        const float2 to    = vp_pos_at_app_pos(pinch.Center);
        const float2 pixel = pixel_at_vp_pos(to - float2{pinch.CenterDelta});
        set_zoom(pinch.ScaleDelta * m_zoom);
        reposition_pixel_to_vp_pos(to, pixel);
        cancel_autofit();
    }
    if (pinch.Started)
    {
        // the first finger was a press until the second one landed, so the selected tool has already responded to it
        m_toolbox.current().cancel();
        m_roi_live = m_roi;
    }

    // the selected tool processes this frame's input
    auto update_tool = [this]
    {
        // A dialog may edit the image, so we first finish what the tool has in progress. We do not for a menu or
        // popup: the tool's own options open them, and an action chosen from one finishes the tool if it edits.
        if (ImGui::GetTopMostPopupModal())
            m_toolbox.finish();
        ToolContext ctx = tool_context();
        m_toolbox.current().update(ctx);
    };

    // A save or edit dialog is modal, but the user can still pan and zoom the viewport around it: when the mouse is
    // over the viewport and no window (under a modal, only it and its popups can be hovered), and for a drag only if
    // it began there. We check last frame's dialog, since this runs before this frame's dialogs.
    bool navigate_only = false, may_scroll = true, may_drag = true;
    if (io.WantCaptureMouse)
    {
        const bool around = ImGui::GetFrameCount() - m_navigable_dialog_frame <= 1 &&
                            app_pos_in_viewport(io.MousePos) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_dragging_around_dialog = around;
            // a drag that begins on a preview that responds to drags controls it until release; one beside it pans
            const auto at      = preview_uv(vp_pos_at_app_pos(io.MousePos));
            m_steering_preview = around && at && all(gequal(*at, float2{0.f})) && all(lequal(*at, float2{1.f}));
        }
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            m_dragging_around_dialog = m_steering_preview = false;
        navigate_only = true;
        if (!around && !m_dragging_around_dialog)
        {
            update_tool();
            return;
        }
        // a drag of one of the dialog's widgets that moves over the viewport belongs to the widget
        may_drag   = m_dragging_around_dialog;
        may_scroll = around && (m_dragging_around_dialog || !ImGui::IsMouseDown(ImGuiMouseButton_Left));
    }

    auto vp_mouse_pos   = vp_pos_at_app_pos(io.MousePos);
    bool cancel_autofit = false;

    auto scroll = scroll_units(float2{io.MouseWheelH, io.MouseWheel});

    if (may_scroll && length2(scroll) > 0.f)
    {
        cancel_autofit = true;
        // Shift swaps panning and zooming
        const bool shift = ImGui::IsKeyDown(ImGuiMod_Shift);
        if (m_toolbox.scroll_pans != shift)
        {
            // a trackpad reports a tenth of the distance in pixels, so at a factor of 10 the image follows the fingers
            const float2 by = scroll * (m_toolbox.scroll_pans ? 10.f : 4.f);
            reposition_pixel_to_vp_pos(vp_mouse_pos + by, pixel_at_vp_pos(vp_mouse_pos));
        }
        else
        {
            // some systems, such as macOS, report a mouse wheel as horizontal scrolling while Shift is held
            const bool sideways = shift && std::abs(scroll.x) > std::abs(scroll.y);
            zoom_at_vp_pos((sideways ? scroll.x : scroll.y) / 4.f, vp_mouse_pos);
        }
    }
    if (may_scroll && trackpad_pinch != 1.f)
    {
        cancel_autofit = true;
        scale_at_vp_pos(trackpad_pinch, vp_mouse_pos);
    }

    // under a dialog or while Space is held, ctx.hovered is false and a drag pans the view, as under the pan and
    // zoom tool
    update_tool();
    // the move cursor: an open hand on macOS, four arrows elsewhere
    if ((space_pans() || m_toolbox.mode == MouseMode_PanZoom) && mouse_over_viewport())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (navigate_only || space_pans() || m_toolbox.mode == MouseMode_PanZoom)
    {
        if (may_drag && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            // A drag that began on a preview that responds to drags moves it by the drag's motion, in the uv of
            // the previewed image; with Alt, the drag pans the view instead.
            const float2 delta{ImGui::GetMouseDragDelta(ImGuiMouseButton_Left)};
            bool         steered = false;
            if (m_steering_preview && !ImGui::IsKeyDown(ImGuiMod_Alt))
                if (const auto from = preview_uv(vp_mouse_pos - delta), to = preview_uv(vp_mouse_pos); from && to)
                {
                    // a tool's preview, such as a gradient's, has no command for a drag to modify
                    const EditPreview *p = edit_preview();
                    steered              = p && p->command &&
                              p->command->drag_preview(*from, *to, previewed_window(*p, current_image()).size());
                }

            if (!steered)
            {
                cancel_autofit = true;
                reposition_pixel_to_vp_pos(vp_mouse_pos + delta, pixel_at_vp_pos(vp_mouse_pos));
            }
            ImGui::ResetMouseDragDelta();
        }
    }

    if (cancel_autofit)
        this->cancel_autofit();
}
