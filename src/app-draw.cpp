#include "app.h"

#include "edit/tools/annotate.h"

#include "imgui_internal.h"

#include "colormap.h"
#include "common.h"
#include "edit/tools.h"
#include "fonts.h"
#include "image.h"
#include "log_throttle.h"

#include <hello_imgui/hello_imgui.h>

#include <random>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

using namespace std;

namespace
{
/// The display window of the image a reshaping edit's preview shows in place of the current one, or none.
std::optional<Box2i> reshaped_window(const EditPreview *preview)
{ return preview ? preview->window() : std::nullopt; }

/// \p M padded into a 4x4, as a 3x3 matrix uniform requires.
/**
    Passed as a 3x3, the data arrives corrupted in MSL, which causes rapid flickering.
*/
float4x4 padded(const float3x3 &M) { return float4x4{{M[0], 0.f}, {M[1], 0.f}, {M[2], 0.f}, {0.f, 0.f, 0.f, 1.f}}; }

/// How many mip levels \p img's textures have: the whole chain where they minify through one, else only the finest.
int texture_levels(const ConstImagePtr &img)
{
    const Texture *t = img && !img->channels.empty() ? img->channels.front().texture.get() : nullptr;
    if (!t || t->min_interpolation_mode() != Texture::InterpolationMode::Trilinear)
        return 1;
    return int(std::floor(std::log2(float(la::maxelem(t->size()))))) + 1;
}
} // namespace

void HDRViewApp::draw_pixel_grid() const
{
    if (!current_image())
        return;

    static const int s_grid_threshold = 10;

    if (!m_draw_grid || (s_grid_threshold == -1) || (m_zoom <= s_grid_threshold))
        return;

    float factor = clamp((m_zoom - s_grid_threshold) / (2 * s_grid_threshold), 0.f, 1.f);
    float alpha  = lerp(0.0f, 1.0f, smoothstep(0.0f, 1.0f, factor));

    if (alpha <= 0.0f)
        return;

    ImDrawList *draw_list = ImGui::GetBackgroundDrawList();

    ImColor col_fg(1.0f, 1.0f, 1.0f, alpha);
    ImColor col_bg(0.2f, 0.2f, 0.2f, alpha);

    auto bounds =
        Box2i{int2(pixel_at_vp_pos({0.f, 0.f})), int2(pixel_at_vp_pos(viewport_size()))}.make_valid().expand(1);

    // draw vertical lines
    for (int x = bounds.min.x; x <= bounds.max.x; ++x)
        draw_list->AddLine(app_pos_at_pixel(float2((float)x, (float)bounds.min.y)),
                           app_pos_at_pixel(float2((float)x, (float)bounds.max.y)), col_bg, 4.f);

    // draw horizontal lines
    for (int y = bounds.min.y; y <= bounds.max.y; ++y)
        draw_list->AddLine(app_pos_at_pixel(float2((float)bounds.min.x, (float)y)),
                           app_pos_at_pixel(float2((float)bounds.max.x, (float)y)), col_bg, 4.f);

    // and now again with the foreground color
    for (int x = bounds.min.x; x <= bounds.max.x; ++x)
        draw_list->AddLine(app_pos_at_pixel(float2((float)x, (float)bounds.min.y)),
                           app_pos_at_pixel(float2((float)x, (float)bounds.max.y)), col_fg, 2.f);
    for (int y = bounds.min.y; y <= bounds.max.y; ++y)
        draw_list->AddLine(app_pos_at_pixel(float2((float)bounds.min.x, (float)y)),
                           app_pos_at_pixel(float2((float)bounds.max.x, (float)y)), col_fg, 2.f);
}

void HDRViewApp::draw_pixel_info() const
{
    // We hide this while an edit is previewed, since the stored values would contradict the colors shown. A tool's
    // cursor preview covers little and moves with the mouse, so we keep the readout for it.
    auto               img     = current_image();
    const EditPreview *preview = edit_preview();
    if (!img || !m_draw_pixel_info || (preview && !preview->cursor))
        return;

    // these numbers report the same pixel as the status bar, values and labels alike (see
    // m_status_pixel_target); the composite has no channel layout of its own, so it uses the current image's
    const bool from_reference = m_status_pixel_target == 1;
    auto       src            = from_reference ? reference_image() : img;
    if (!src)
        return; // the chosen reference has been closed

    static constexpr float2 align = {0.5f, 0.5f};

    auto  &group = src->groups[src->active_group_index(from_reference ? Target_Secondary : Target_Primary)];
    string names[4];
    string longest_name;
    for (int c = 0; c < group.num_channels; ++c)
    {
        auto &channel = src->channels[group.channels[c]];
        names[c]      = Channel::tail(channel.name);
        if (names[c].length() > longest_name.length())
            longest_name = names[c];
    }

    ImGui::PushFont(m_mono_bold, ImGui::GetStyle().FontSizeBase * 16.f / 14.f);
    static float line_height = ImGui::CalcTextSize("").y;
    const float2 channel_threshold2 =
        float2{ImGui::CalcTextSize((longest_name + ": 31.00000").c_str()).x, group.num_channels * line_height};
    const float2 coord_threshold2  = channel_threshold2 + float2{0.f, 2.f * line_height};
    const float  channel_threshold = maxelem(channel_threshold2);
    const float  coord_threshold   = maxelem(coord_threshold2);
    ImGui::PopFont();

    if (m_zoom <= channel_threshold)
        return;

    // fade value for the channel values shown at sufficient zoom
    float factor = clamp((m_zoom - channel_threshold) / (1.25f * channel_threshold), 0.f, 1.f);
    float alpha  = smoothstep(0.0f, 1.0f, factor);

    if (alpha <= 0.0f)
        return;

    // fade value for the (x,y) coordinates shown at further zoom
    float factor2 = clamp((m_zoom - coord_threshold) / (1.25f * coord_threshold), 0.f, 1.f);
    float alpha2  = smoothstep(0.0f, 1.0f, factor2);

    ImDrawList *draw_list = ImGui::GetBackgroundDrawList();

    ImGui::PushFont(m_mono_bold, ImGui::GetStyle().FontSizeBase * 16.f / 14.f);

    auto bounds =
        Box2i{int2(pixel_at_vp_pos({0.f, 0.f})), int2(pixel_at_vp_pos(viewport_size()))}.make_valid().expand(1);

    for (int y = bounds.min.y; y < bounds.max.y; ++y)
    {
        for (int x = bounds.min.x; x < bounds.max.x; ++x)
        {
            auto   pos     = app_pos_at_pixel(float2(x + 0.5f, y + 0.5f));
            float4 r_pixel = pixel_value({x, y}, true, m_status_pixel_target);
            float4 t_pixel = linear_to_sRGB(pixel_value({x, y}, false, m_status_pixel_target));
            float4 pixel   = m_status_color_mode == 0 ? r_pixel : t_pixel;
            // legibility depends on the displayed composite, whichever pixel the numbers show
            float4 displayed  = m_status_pixel_target == 2 ? t_pixel : linear_to_sRGB(pixel_value({x, y}, false, 2));
            float3 text_color = contrasting_color(displayed.xyz());
            float3 shadow     = contrasting_color(text_color);
            if (alpha2 > 0.f)
            {
                float2 c_pos = pos + float2{0.f, (-1 - 0.5f * (group.num_channels - 1)) * line_height};
                auto   text  = fmt::format("({},{})", x, y);
                ImGui::AddTextAligned(draw_list, c_pos + 1.f, ImColor(float4{shadow, alpha2}), text, align);
                ImGui::AddTextAligned(draw_list, c_pos, ImColor(float4{text_color, alpha2}), text, align);
            }

            for (int c = 0; c < group.num_channels; ++c)
            {
                float2 c_pos = pos + float2{0.f, (c - 0.5f * (group.num_channels - 1)) * line_height};
                auto   text  = fmt::format("{:>2s}:{: > 9.5f}", names[c], pixel[c]);
                ImGui::AddTextAligned(draw_list, c_pos + 1.f, ImColor(float4{shadow, alpha2}), text, align);
                ImGui::AddTextAligned(draw_list, c_pos, ImColor{float4{text_color, alpha2}}, text, align);
            }
        }
    }
    ImGui::PopFont();
}

void HDRViewApp::draw_image_border() const
{
    auto draw_list = ImGui::GetBackgroundDrawList();

    auto cimg = current_image();
    auto rimg = reference_image();

    if (!cimg && !rimg)
        return;

    if (const auto window = reshaped_window(edit_preview()))
    {
        // a reshaping edit's preview shows the result's window, the only part of the current image in view
        const Box2f w{*window};
        ImGui::PushRowColors(true, false);
        if (m_draw_data_window)
            ImGui::DrawLabeledRect(
                draw_list,
                Box2f{app_pos_at_vp_pos(vp_pos_at_pixel(w.min, w)), app_pos_at_vp_pos(vp_pos_at_pixel(w.max, w))}
                    .make_valid(),
                ImGui::GetColorU32(ImGuiCol_HeaderActive), "Data window", {0.f, 0.f}, true);
        ImGui::PopStyleColor(3);
    }
    else if (cimg && cimg->data_window.has_volume())
    {
        auto data_window =
            Box2f{app_pos_at_pixel(float2{cimg->data_window.min}), app_pos_at_pixel(float2{cimg->data_window.max})}
                .make_valid();
        auto display_window = Box2f{app_pos_at_pixel(float2{cimg->display_window.min}),
                                    app_pos_at_pixel(float2{cimg->display_window.max})}
                                  .make_valid();
        bool non_trivial = cimg->data_window != cimg->display_window || cimg->data_window.min != int2{0, 0};
        ImGui::PushRowColors(true, false);
        if (m_draw_data_window)
            ImGui::DrawLabeledRect(draw_list, data_window, ImGui::GetColorU32(ImGuiCol_HeaderActive), "Data window",
                                   {0.f, 0.f}, non_trivial);
        if (m_draw_display_window && non_trivial)
            ImGui::DrawLabeledRect(draw_list, display_window, ImGui::GetColorU32(ImGuiCol_Header), "Display window",
                                   {1.f, 1.f}, true);
        ImGui::PopStyleColor(3);
    }

    if (rimg && rimg->data_window.has_volume())
    {
        auto data_window =
            Box2f{app_pos_at_pixel(float2{rimg->data_window.min}), app_pos_at_pixel(float2{rimg->data_window.max})}
                .make_valid();
        auto display_window = Box2f{app_pos_at_pixel(float2{rimg->display_window.min}),
                                    app_pos_at_pixel(float2{rimg->display_window.max})}
                                  .make_valid();
        ImGui::PushRowColors(false, true, true);
        if (m_draw_data_window)
            ImGui::DrawLabeledRect(draw_list, data_window, ImGui::GetColorU32(ImGuiCol_HeaderActive),
                                   "Reference data window", {1.f, 0.f}, true);
        if (m_draw_display_window)
            ImGui::DrawLabeledRect(draw_list, display_window, ImGui::GetColorU32(ImGuiCol_Header),
                                   "Reference display window", {0.f, 1.f}, true);
        ImGui::PopStyleColor(3);
    }

    if (m_roi_live.has_volume() && !reshaped_window(edit_preview()))
    {
        Box2f crop_window =
            Box2f{app_pos_at_pixel(float2{m_roi_live.min}), app_pos_at_pixel(float2{m_roi_live.max})}.make_valid();
        // The dashes crawl unless the user has turned on the system's reduced motion setting. We request frames only
        // while some of them show, since HDRView would otherwise idle.
        constexpr double speed  = 15.0; // pixels per second
        const bool       crawls = !HelloImGui::PrefersReducedMotion();
        const float      offset = crawls ? float(std::fmod(speed * ImGui::GetTime(), 1e4)) : 0.f;
        const bool  resizable = m_toolbox.mode == MouseMode_RectangularSelection && m_toolbox.current().variant() == 0;
        const float radius    = resizable ? resize_handle_radius() : 0.f;
        if (ImGui::DrawMarquee(draw_list, crop_window, offset, radius) && crawls)
            HelloImGui::RequestRefresh();
    }
}

VgTransform HDRViewApp::viewport_transform() const
{
    VgTransform xform;
    xform.to_screen = [this](float2 p) { return app_pos_at_pixel(p); };
    // screen pixels per image pixel, from the transform itself; abs() because a flip mirrors the mapping, but a
    // stroke must not get a negative width
    xform.scale        = std::abs(app_pos_at_pixel(float2{1.f, 0.f}).x - app_pos_at_pixel(float2{0.f, 0.f}).x);
    xform.default_font = font("sans regular");
    xform.font_for     = [this](const std::string &face) -> void *
    {
        // NanoVG face names, as in tev's overlay defaults, mapped to the fonts HDRView loads
        if (face == "sans-bold" || face == "bold")
            return font("sans bold");
        if (face == "mono" || face == "monospace")
            return font("mono regular");
        if (face == "mono-bold")
            return font("mono bold");
        return font("sans regular");
    };
    // by value, since we return the transform and a reference to it would dangle when this is called
    xform.measure_text = [font_for = xform.font_for, fallback = xform.default_font](const std::string &face, float size,
                                                                                    const std::string &text) -> float2
    {
        auto *f = (ImFont *)(font_for ? font_for(face) : nullptr);
        if (!f)
            f = (ImFont *)fallback;
        if (!f)
            return float2{0.f};

        // We measure at the baked size, as for drawing, since measuring at an arbitrary size would bake it.
        // The measurement is linear in the size, so scaling the result gives the same answer.
        const float baked = text_baked_size(size);
        return float2{f->CalcTextSizeA(baked, FLT_MAX, 0.f, text.c_str())} * (std::max(1.f, size) / baked);
    };
    return xform;
}

void HDRViewApp::draw_vector_overlays() const
{
    // the current image and, if set, the reference; a renderer can annotate either, so they have different
    // default colors, as in tev
    const std::pair<ConstImagePtr, ImU32> targets[] = {{current_image(), IM_COL32(255, 255, 255, 200)},
                                                       {reference_image(), IM_COL32(255, 128, 0, 200)}};

    const VgTransform xform = viewport_transform();

    auto unsupported = [](const char *what)
    {
        // throttled, since we redraw an overlay every frame, and an unsupported command would otherwise be
        // reported at the frame rate
        if (static LogThrottle throttle{std::chrono::seconds(10)}; throttle)
            spdlog::warn("Vector overlay uses {}, which HDRView does not draw.", what);
    };

    for (const auto &[img, color] : targets)
    {
        if (!img)
            continue;

        if (img->vector_overlay_visible && !img->vector_overlay.empty())
            draw_vector_overlay(ImGui::GetBackgroundDrawList(), img->vector_overlay, xform, color, unsupported);

        // flattened each frame, since a dragged annotation changes every frame and the command list is small
        if (m_draw_annotations && !img->annotations.empty())
            draw_vector_overlay(ImGui::GetBackgroundDrawList(), to_vg_commands(img->annotations, xform.scale), xform,
                                color, unsupported);
    }
}

void HDRViewApp::draw_tool_decorations() const
{
    if (!current_image())
        return;

    auto draw_list = ImGui::GetBackgroundDrawList();

    if (m_draw_watched_pixels)
    {
        ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase);
        for (int i = 0; i < (int)m_watched_pixels.size(); ++i)
            ImGui::DrawCrosshairs(draw_list, app_pos_at_pixel(m_watched_pixels[i].pixel + 0.5f),
                                  fmt::format(" {}", i + 1));
        ImGui::PopFont();
        // in the same font as the ruler's measurement
        for (int i = 0; i < (int)m_toolbox.measurements.size(); ++i)
        {
            const Measurement &m = m_toolbox.measurements[i];
            draw_measurement(draw_list, m, app_pos_at_pixel(float2(m.start) + 0.5f),
                             app_pos_at_pixel(float2(m.end) + 0.5f), fmt::format(" {}", i + 1));
        }
    }

    // tool_context() is not const, because the context's callbacks can change the application
    const ToolContext ctx = const_cast<HDRViewApp *>(this)->tool_context();

    // for any selected tool, since the user types annotation text in the Annotations panel
    annotate_tool(m_toolbox).draw_text_editing(ctx);

    // We draw the selected tool's icon beside the mouse, as on its palette button, where the annotate tool's icon is
    // the shape it draws. We skip pan and zoom, which is the default, and the inspector, which draws its own crosshair
    // there.
    if (const MouseMode mode = m_toolbox.mode;
        mode != MouseMode_PanZoom && mode != MouseMode_ColorInspector && ctx.hovered)
    {
        const std::string &icon = m_toolbox.current().info().icon;
        const float2       at   = float2{ImGui::GetIO().MousePos} + float2{18.f};
        ImGui::PushFont(m_sans_bold, ImGui::GetStyle().FontSizeBase * 18.f / 14.f);
        ImGui::AddTextAligned(draw_list, at + float2{1.f}, IM_COL32_BLACK, icon, {0.5f, 0.5f});
        ImGui::AddTextAligned(draw_list, at, IM_COL32_WHITE, icon, {0.5f, 0.5f});
        ImGui::PopFont();
    }

    m_toolbox.current().draw(ctx);
}

void HDRViewApp::draw_image() const
{
    // We draw an edit dialog's preview, applied to the current image's stored samples (see edit_preview()), with
    // the preview shader once the first preview has built it. Until then, and when no edit changes the samples
    // (including a retag, which the color matrix below shows), we use the viewer's shader.
    const EditPreview *preview = edit_preview();
    const EditPreview  shown   = preview ? *preview : EditPreview{};
    const ShaderEdit   edit    = shader_edit(shown);
    const bool         editing = edit.op != shader::EDIT_NONE && m_preview_shader;
    Shader            &shader  = editing ? *m_preview_shader : *m_shader;

    auto set_color = [this, &shader](Target_ target, ConstImagePtr img)
    {
        float4x4 M_to_sRGB{la::identity};
        int      luminance_chroma = 0;
        int      straight_alpha   = 0;
        float3   yw               = sRGB_Yw();

        if (img)
        {
            int                 group_idx = img->active_group_index(target);
            const ChannelGroup &group     = img->groups[group_idx];

            // an edit preview that retags the current image shows it through the new tag's matrix
            const EditPreview *retag = target == Target_Primary ? edit_preview() : nullptr;
            M_to_sRGB                = padded(retag && retag->M_to_sRGB ? *retag->M_to_sRGB : img->M_to_sRGB);
            luminance_chroma =
                (int)(group.type == ChannelGroup::YC_Channels || group.type == ChannelGroup::YCA_Channels);
            straight_alpha = (int)(img->transparency == TransparencyType_Straight);
            yw             = img->luminance_weights;
        }

        // each target reports its own alpha convention, since choose_channel() isolates each image's channels
        // with that image's alpha before blending
        const string prefix = (target == Target_Primary) ? "fsp.primary_" : "fsp.secondary_";
        shader.set_uniform(prefix + "M_to_sRGB", M_to_sRGB);
        shader.set_uniform(prefix + "luminance_chroma", luminance_chroma);
        shader.set_uniform(prefix + "yw", yw);
        shader.set_uniform(prefix + "straight_alpha", straight_alpha);
    };

    set_color(Target_Primary, current_image());
    set_color(Target_Secondary, reference_image());

    if (current_image() && !current_image()->data_window.is_empty())
    {
        static mt19937 rng(53);
        float2         randomness(generate_canonical<float, 10>(rng) * 255, generate_canonical<float, 10>(rng) * 255);

        const bool   has_reference   = (bool)reference_image();
        const float2 secondary_pos   = has_reference ? image_position(reference_image()) : float2{0.f};
        const float2 secondary_scale = has_reference ? image_scale(reference_image()) : float2{1.f};

        // fs_params/vs_params are GLSL uniform blocks (see image-shader.sglsl); booleans are `int` there
        // since GLSL uniform blocks cannot contain `bool` members.
        shader.set_uniform("fsp.time", (float)ImGui::GetTime());
        shader.set_uniform("fsp.clip_warnings", int2{m_clip_warnings});
        shader.set_uniform("fsp.clip_range", m_clip_range);
        shader.set_uniform("fsp.randomness", randomness);
        shader.set_uniform("fsp.gain", powf(2.0f, m_exposure_live));
        shader.set_uniform("fsp.offset", m_offset_live);
        shader.set_uniform("fsp.gamma", m_gamma_live);
        shader.set_uniform("fsp.tonemap_mode", (int)m_tonemap);
        shader.set_uniform("fsp.clamp_to_LDR", (int)m_clamp_to_LDR);
        shader.set_uniform("fsp.rolloff", (int)m_rolloff.enabled);
        shader.set_uniform("fsp.rolloff_preserve_hue", m_rolloff.preserve_hue);
        shader.set_uniform("fsp.rolloff_ceiling", m_rolloff.ceiling);
        shader.set_uniform("fsp.rolloff_has_peak", (int)m_rolloff.has_peak);
        shader.set_uniform("fsp.rolloff_peak", m_rolloff.peak);
        shader.set_uniform("fsp.dither_step",
                           m_dither ? display_dither(m_display_cs, m_color_managed, m_float_buffer).image_shader : 0.f);
        shader.set_uniform("fsp.blend_mode", m_blend_mode);
        shader.set_uniform("fsp.channel", (int)m_channel);
        shader.set_uniform("fsp.bg_mode", m_bg_mode);
        shader.set_uniform("fsp.bg_color", m_bg_color);
        shader.set_uniform("fsp.reverse_colormap", (int)m_reverse_colormap);
        shader.set_uniform("fsp.has_reference", (int)has_reference);
        // Only the preview's shader reads the edit's uniforms, but a compiler may keep unread ones (WebGL's does),
        // and the shader then reports them unset on every draw, so we set each one to the edit's or the idle value.
        auto set_if_present = [&shader](const char *name, const auto &value)
        {
            if (shader.has_argument(name))
                shader.set_uniform(name, value);
        };
        set_if_present("fsp.primary_levels", texture_levels(current_image()));
        set_if_present("fsp.edit_op", edit.op);
        set_if_present("fsp.edit_slots", shown.slots);
        set_if_present("fsp.edit_color", (int)shown.color);
        set_if_present("fsp.edit_rect", shown.rect);
        set_if_present("fsp.edit_p0", edit.p0);
        set_if_present("fsp.edit_p1", edit.p1);
        set_if_present("fsp.edit_m0", edit.m0);
        set_if_present("fsp.edit_m1", edit.m1);
        set_if_present("fsp.edit_i0", edit.i0);

        // a reshaping edit's preview places the quad over the result's window, as the view will show it
        if (const auto window = reshaped_window(preview))
        {
            const Box2f  w{*window};
            const float2 lo = vp_pos_at_pixel(w.min, w), hi = vp_pos_at_pixel(w.max, w);
            shader.set_uniform("vsp.primary_pos", lo / viewport_size());
            shader.set_uniform("vsp.primary_scale", (hi - lo) / viewport_size());
        }
        else
        {
            shader.set_uniform("vsp.primary_pos", image_position(current_image()));
            shader.set_uniform("vsp.primary_scale", image_scale(current_image()));
        }
        shader.set_uniform("vsp.secondary_pos", secondary_pos);
        shader.set_uniform("vsp.secondary_scale", secondary_scale);
        set_if_present("vsp._pad", 0); // preserves the block's member names in GLSL ES; see image-shader.sglsl

        shader.set_texture("colormap", Colormap::texture(m_colormaps[m_colormap_index]));

        shader.begin();
        shader.draw_array(Shader::PrimitiveType::Triangle, 0, 6, false);
        shader.end();
    }

    // ImGui::Begin("Texture window");
    // ImGui::Image((ImTextureID)(intptr_t)Colormap::texture(m_colormap)->texture_handle(),
    //              ImGui::GetContentRegionAvail());
    // ImGui::End();
}

void HDRViewApp::draw_background()
{
    using namespace literals;

    // We decide once, here, whether this frame needs color management, so the two halves of the colorpass,
    // which run at different points in the frame, agree. If it does, we render this frame into an offscreen
    // target that end_colorpass_frame() converts to the real framebuffer just before the frame is presented.
    // Otherwise both halves do nothing.
    update_colorpass();
    begin_colorpass_frame();

    // before this frame draws or reads a displayed value; the settings set the flag again if shown
    update_rolloff();
    m_highlight_settings_shown = false;

    static auto prev_frame                   = chrono::steady_clock::now();
    static auto last_file_changes_check_time = chrono::steady_clock::now();
    auto        this_frame                   = chrono::steady_clock::now();

    if (m_play_forward || m_play_backward)
    {
        // playback runs without user input, which would otherwise let the frame rate drop to fpsIdle
        HelloImGui::RequestRefresh();

        // We keep the period in floating-point seconds, since whole milliseconds would quantize the rates to
        // 1000/n, giving 41 ms for both 23.976 and 24 fps. The clamp matches the slider's range and bounds the
        // catch-up loop below, since the settings file can hold any value.
        const auto period = chrono::duration_cast<chrono::steady_clock::duration>(
            chrono::duration<float>{1.f / std::clamp(m_playback_speed, 1.f / 20.f, 60.f)});
        const auto direction = m_play_forward ? Direction_Forward : Direction_Backward;

        // Beyond this, either playback just started (prev_frame is still the first frame drawn) or the app
        // stalled, and stepping through the whole backlog would be wasted work.
        const auto resync_after = std::max(period, chrono::steady_clock::duration{1s});

        bool advanced = false;
        if (this_frame - prev_frame > resync_after)
        {
            prev_frame = this_frame;
            set_current_image_index(next_visible_image_index(m_current, direction));
            advanced = true;
        }
        else
        {
            // We accumulate whole periods instead of resetting to now, so the average rate is correct and a
            // render slower than the playback rate steps several images per frame.
            while (this_frame - prev_frame >= period)
            {
                prev_frame += period;
                set_current_image_index(next_visible_image_index(m_current, direction));
                advanced = true;
            }
        }

        // only the final current image is displayed, so we upload textures once for any number of steps
        if (advanced)
            set_image_textures();
    }

    // process_shortcuts();

    // If watching files for changes, do so every 250ms
    if (m_watch_files_for_changes && this_frame - last_file_changes_check_time >= 250ms)
    {
        m_image_loader.load_new_and_modified_files();
        last_file_changes_check_time = this_frame;
    }

    try
    {
        auto &io = ImGui::GetIO();

        calculate_viewport();

        handle_mouse_interaction();

        float2 fbscale = io.DisplayFramebufferScale;
        // RenderPass expects things in framebuffer coordinates
        m_render_pass->resize(int2{float2{io.DisplaySize} * fbscale});
        m_render_pass->set_viewport(int2(m_viewport_min * fbscale), int2(m_viewport_size * fbscale));

        auto_fit_viewport();

        m_render_pass->begin();
        draw_image();
        m_render_pass->end();

        // a reshaping preview shows the result, on which overlays placed by the current image's pixels would
        // be misplaced, so the border outlines the result instead
        const bool reshaped = reshaped_window(edit_preview()).has_value();
        draw_pixel_info();
        if (!reshaped)
            draw_pixel_grid();
        draw_image_border();
        if (!reshaped)
        {
            draw_vector_overlays();
            draw_tool_decorations();
        }
    }
    catch (const exception &e)
    {
        if (static LogThrottle throttle{std::chrono::seconds(5)}; throttle)
            spdlog::error("Drawing failed:\n\t{}.", e.what());
    }
}

void HDRViewApp::set_image_textures()
{
    // Every binding below goes through the shader, which setup_rendering() creates once the graphics backend
    // is initialized. Images can arrive before that, and the next frame binds them.
    if (!m_shader)
        return;

    try
    {
        // bind the primary and secondary images, or a placehold black texture when we have no current or
        // reference image, to both image shaders, including the preview's once it is built
        for (Shader *shader : {m_shader.get(), m_preview_shader.get()})
        {
            if (!shader)
                continue;
            if (auto img = current_image())
                img->set_as_texture(Target_Primary, *shader);
            else
                Image::set_null_texture(Target_Primary, *shader);

            if (auto ref = reference_image())
                ref->set_as_texture(Target_Secondary, *shader);
            else
                Image::set_null_texture(Target_Secondary, *shader);
        }
    }
    catch (const exception &e)
    {
        if (static LogThrottle throttle{std::chrono::seconds(5)}; throttle)
            spdlog::error("Could not upload texture to graphics backend: {}.", e.what());
    }
}
