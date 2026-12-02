//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "app.h"
#include "clipboard/clipboard.h"
#include "edit/edit_ops.h"
#include "edit/envmap.h"
#include "edit/filters.h"
#include "fonts.h"
#include "image.h"
#include "imageio/exr.h"
#include "imageio/image_loader.h"
#include "imageio/png.h"
#include "imageio/stb.h"
#include "imageio/streams.h"
#include "imageio/tiff.h"
#include "imgui_ext.h"
#include "imgui_internal.h"
#include "timer.h"

#include <hello_imgui/hello_imgui.h>

#include <algorithm>
#include <limits>
#include <numeric>
#include <smallthreadpool.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <thread>

using std::function;
using std::string;

namespace
{
/// The preview frame of an edit confirmed and handed to a worker, whose preview stays up until its result lands.
constexpr int k_preview_held = std::numeric_limits<int>::max();

std::optional<std::vector<ClipboardFile>> copy_to_system_clipboard(const Image &img, bool sdr);
} // namespace

ImagePtr HDRViewApp::target_image() { return m_target_image_override ? m_target_image_override : current_image(); }

std::vector<int> HDRViewApp::target_groups(const ConstImagePtr &img) const
{
    // the override names a group of one image, and every image numbers its own groups, so it says
    // nothing about the others a fan-out reaches
    return ::target_groups(img, img == m_target_image_override ? m_target_group_override : -1);
}

void HDRViewApp::with_target_group(int image_index, int group, const std::function<void()> &body)
{
    // restored however `body` leaves things: pointing at a group must not move the selection, and an
    // action that removes the group would leave the override naming one that is gone
    auto      previous_image = m_target_image_override;
    const int previous_group = m_target_group_override;

    m_target_image_override = image(image_index);
    m_target_group_override = m_target_image_override ? group : -1;
    body();
    m_target_image_override = previous_image;
    m_target_group_override = previous_group;
}

void HDRViewApp::invoke_action_on_group(const string &action_name, int image_index, int group)
{
    with_target_group(image_index, group, [this, &action_name] { action(action_name).callback(); });
}

std::vector<ImagePtr> HDRViewApp::edit_command_images(const EditCommand &cmd)
{
    // a pointed-at group names one image, which need not be the current one; see target_groups()
    if (m_target_image_override)
    {
        if (!cmd.info().fans_out || !m_target_image_override->is_group_selected(m_target_group_override))
            return {m_target_image_override};
        return selected_images();
    }

    auto current = current_image();
    if (!current)
        return {};

    if (!cmd.info().fans_out)
        return {current};

    return selected_images();
}

EditContext HDRViewApp::edit_context(ImagePtr img)
{
    if (!img)
        img = target_image();

    EditContext ctx;
    ctx.target_groups = target_groups(img);
    ctx.image         = std::move(img);
    ctx.subject       = m_edit_subject;
    ctx.roi           = m_roi;
    ctx.background    = m_bg_color;
    ctx.clipboard     = &m_clipboard;

    ctx.add_image             = [this](ImagePtr i, string partname) { add_image_beside_current(i, partname); };
    ctx.set_selection         = [this](const Box2i &box) { set_selection(box); };
    ctx.draw_subject_selector = [this] { draw_edit_subject_selector(); };
    ctx.edited                = [this](EditExtent extent)
    {
        // recomputes each group's visibility and the layer tree's counts, then rebinds the textures
        update_visibility();

        // the view was framing an image of a different size, unless a preview already had it framing the result
        if (extent == EditExtent_Structure)
            fit_display_window();
    };

    const ImagePtr    subject_image = ctx.image;
    const EditSubject subject       = ctx.subject;
    ctx.modify_channels_async       = [this, subject_image, subject](const string &name, const ChannelFilter &filter)
    { modify_channels_async(subject_image, name, subject, filter); };
    ctx.resample_image_async =
        [this, subject_image](const string &name, int2 size, const ChannelResampler &op, EditExtent extent)
    { resample_image_async(subject_image, name, size, op, extent); };
    ctx.view     = [this] { return ViewState{m_zoom, m_translate}; };
    ctx.set_view = [this](const ViewState &v)
    {
        set_zoom(v.zoom);
        m_translate = v.translate;
    };
    ctx.fit_view = [this](const Box2i &window)
    {
        set_zoom(minelem(viewport_size() / float2(window.size())));
        center();
    };

    return ctx;
}

void HDRViewApp::apply_edit_command(EditCommand &cmd)
{
    // one context and one apply() per image, so each lands as its own undo entry. Each starts from the
    // same selection, since cropping clears it and the images after the first would find nothing to crop.
    const Box2i roi           = m_roi;
    const auto  clipboard_was = m_clipboard;
    for (const auto &img : edit_command_images(cmd))
    {
        m_roi = roi;
        cmd.apply(edit_context(img));
    }

    // what Copy or Cut put in the app's clipboard goes on the system's too
    if (m_clipboard && m_clipboard != clipboard_was)
        copy_to_system_clipboard(*m_clipboard, false);
}

namespace
{

/// zlib's fastest level, for the PNG and the TIFF, since nothing keeps a clipboard's file.
/**
    Several times faster than its default, for a file at most an eighth larger.
*/
constexpr int k_clipboard_zlib_level = 1;

/// \p img in each encoding a copy carries, or with \p sdr only its 8-bit ones, which Copy as SDR writes.
/**
    The EXR and the TIFF hold the samples as they are, in the image's own primaries, and the PNG holds them as PQ, in
    BT.2020's, where ClipboardEncodings says so. The 8-bit encodings, the sRGB PNG and the bitmap, are dithered and
    clipped at SDR white.
*/
std::vector<ClipboardFile> encode_for_clipboard(const Image &img, bool sdr)
{
    const auto                 carried = clipboard_encodings();
    std::vector<ClipboardFile> files;
    const auto                 add = [&files](const char *type, const std::function<void(std::ostream &)> &write)
    {
        std::ostringstream os;
        write(os);
        files.push_back({type, os.str()});
    };

    if (carried.exr && !sdr)
        add("image/x-exr", [&](std::ostream &os) { save_exr_image(img, os, "clipboard.exr"); });
    // after the floating-point predictor, which every float TIFF gets: about the EXR's size
    if (carried.tiff && !sdr)
        add("image/tiff",
            [&](std::ostream &os)
            {
                save_tiff_image(img, os, "clipboard.tiff", TransferFunction::Linear, TIFFCompression_ZIP,
                                TIFFSampleType_Float16, k_clipboard_zlib_level);
            });
    if (carried.png_pq && !sdr)
        add("image/png",
            [&](std::ostream &os)
            {
                const auto bt2020 =
                    visible_group_in(img, gamut_chromaticities(ColorGamut_BT2020_2100), img.adaptation_method);
                save_png_image(*bt2020, os, "clipboard.png", false, false, true, TransferFunction::BT2100_PQ,
                               k_clipboard_zlib_level);
            });
    else
        add("image/png",
            [&](std::ostream &os)
            {
                save_png_image(img, os, "clipboard.png", true, false, false, TransferFunction::sRGB,
                               k_clipboard_zlib_level);
            });
    if (carried.bitmap)
        add("image/bmp", [&](std::ostream &os) { save_stb_bmp(img, os, "clipboard.bmp"); });
    return files;
}

/// Put \p img on the system clipboard, encoded as encode_for_clipboard() does, returning the files, or nothing.
/**
    HDRView's own paste recognizes these files when it reads them back, and takes the app's clipboard instead, which
    holds the image at full precision.
*/
std::optional<std::vector<ClipboardFile>> copy_to_system_clipboard(const Image &img, bool sdr)
{
    try
    {
        Timer timer;
        auto  files = encode_for_clipboard(img, sdr);
        if (!set_clipboard_files(files))
            return std::nullopt;
        spdlog::info("Copied {}x{} pixels to the system clipboard in {:.0f} ms.", img.size().x, img.size().y,
                     timer.elapsed());
        return files;
    }
    catch (const std::exception &e)
    {
        spdlog::error("Could not copy to the system clipboard: {}", e.what());
        return std::nullopt;
    }
}

/// Read the system clipboard's image and hand it to \p use within a frame.
/**
    Natively the read completes at once, inside the frame that asked for it. On the web it completes outside any
    frame, once the browser has read the clipboard, and \p use waits for the next one.
*/
void read_clipboard_then(HDRViewApp &app, std::function<void(ClipboardRead)> use)
{
    read_clipboard_image(
        [&app, use = std::move(use)](ClipboardRead read) mutable
        {
            if (ImGui::GetCurrentContext()->WithinFrameScope)
                return use(std::move(read));
            app.post_to_main_thread([use = std::move(use), read = std::move(read)]() mutable { use(std::move(read)); });
            app.wake_event_loop();
        });
}

/// \p stem with the extension that \p file's type has.
string clipboard_file_name(const string &stem, const ClipboardFile &file)
{
    const auto slash = file.type.find('/');
    return slash == string::npos ? stem : stem + "." + file.type.substr(slash + 1);
}

/// The name of the next image opened from the clipboard, numbered from 1 within each run of HDRView.
string next_pasted_image_name()
{
    static int count = 0;
    return fmt::format("Pasted image ({})", ++count);
}

/// Take another application's image that \p read found into the app's clipboard, returning whether it then holds one.
/**
    HDRView's own copy is already there. A read that finds anything else means another application has copied since,
    which leaves that copy stale, so a paste never falls back to it.
*/
bool take_clipboard_file(HDRViewApp &app, const ClipboardRead &read)
{
    // HDRView has already logged why a failed read failed
    if (read.failed || (read.file && is_own_clipboard_file(*read.file)))
        return app.clipboard() != nullptr;

    app.set_clipboard(nullptr);
    if (!read.file)
    {
        spdlog::warn("The clipboard holds no image.");
        return false;
    }
    try
    {
        // decoded here and now, since the paste that asked for it runs next
        SpanIStream in{read.file->bytes};
        auto        images = load_image(in, clipboard_file_name("clipboard", *read.file), load_image_options());
        if (!images.empty())
            app.set_clipboard(images.front());
    }
    catch (const std::exception &e)
    {
        spdlog::error("Could not read the image on the system clipboard: {}", e.what());
    }
    return app.clipboard() != nullptr;
}

/// Open another application's image that \p read found, or else a copy of HDRView's own, beside the current image.
void open_clipboard_file(HDRViewApp &app, const ClipboardRead &read)
{
    const auto &file = read.file;
    if (file && !is_own_clipboard_file(*file))
        app.load_image(clipboard_file_name(next_pasted_image_name(), *file), file->bytes, true);
    else if (!file && !read.failed)
    {
        // another application has copied something else since, which leaves HDRView's own copy stale
        app.set_clipboard(nullptr);
        spdlog::warn("The clipboard holds no image.");
    }
    else if (auto clip = app.clipboard())
    {
        // a copy, since edits to the new image must not reach the clipboard; named without an extension, since no
        // file format holds it
        if (auto copy = clip->duplicate(Box2i{}))
        {
            copy->filename = next_pasted_image_name();
            app.add_image_beside_current(copy, "");
        }
    }
    else if (!read.failed)
        spdlog::warn("The clipboard holds no image.");
}

} // namespace

bool HDRViewApp::can_open_clipboard_image() const { return clipboard_holds_image() || m_clipboard; }

void HDRViewApp::copy_rendition_to_clipboard()
{
    const Chromaticities srgb{};
    auto                 img = image_to_save(SaveMode_Rendition, m_edit_subject.selection_only, 0.f, &srgb);
    if (!img)
        return;
    const auto files = copy_to_system_clipboard(*img, true);
    if (!files)
        return;

    // the PNG read back, so a paste in HDRView gives what other applications get
    try
    {
        SpanIStream in{files->front().bytes};
        auto        images = ::load_image(in, "clipboard.png");
        if (!images.empty())
            m_clipboard = images.front();
    }
    catch (const std::exception &e)
    {
        spdlog::error("Could not read back the image copied to the system clipboard: {}", e.what());
    }
}

void HDRViewApp::open_clipboard_image()
{
    read_clipboard_then(*this, [this](ClipboardRead read) { open_clipboard_file(*this, read); });
}

void HDRViewApp::invoke_edit_command(EditCommand &cmd)
{
    m_toolbox.finish();

    const auto run = [this, c = &cmd]
    {
        if (c->info().has_dialog || (c->info().may_ask && c->asks(edit_context())))
            dialog(c->info().names.front()).open = true;
        else
            apply_edit_command(*c);
    };
    if (!cmd.info().reads_clipboard)
        return run();

    // read the system clipboard first, since another application may have copied an image since HDRView last did
    read_clipboard_then(*this,
                        [this, run](ClipboardRead read)
                        {
                            // with nothing to paste into, a paste opens what it would have pasted
                            if (!target_image())
                                return open_clipboard_file(*this, read);
                            if (take_clipboard_file(*this, read))
                                run();
                        });
}

bool HDRViewApp::edit_command_enabled(const EditCommand &cmd)
{
    // with nothing to paste into, a paste opens the clipboard's image instead; see invoke_edit_command()
    if (cmd.info().reads_clipboard && !target_image())
        return can_open_clipboard_image();
    if (cmd.info().needs_editable && !can_edit(target_image()))
        return false;
    // another application's image, which the command sees only once invoke_edit_command() has read it
    if (cmd.info().reads_clipboard && clipboard_holds_image())
        return true;
    return cmd.enabled(edit_context());
}

void HDRViewApp::post_edit_preview(const EditPreview &preview)
{
    m_edit_preview       = preview;
    m_edit_preview_frame = ImGui::GetFrameCount();
    // The shader that draws it, built in the background since startup where the driver can, and here
    // otherwise, which can take seconds. Until it is done the viewer's draws, and the dialog says so.
    if (!m_preview_shader && !m_preview_shader_failed)
        try
        {
            if (!m_preview_build)
                m_preview_build = make_image_shader(renderpass(), true);
            if (m_preview_build->ready())
            {
                finish_image_shader(*m_preview_build);
                m_preview_shader = std::move(m_preview_build);
                set_image_textures();
            }
        }
        catch (const std::exception &e)
        {
            m_preview_shader_failed = true;
            m_preview_build.reset();
            spdlog::error("Edit previews are unavailable: the shader that draws them failed:\n\t{}.", e.what());
        }
}

const EditPreview *HDRViewApp::edit_preview() const
{
    // held while the edit's worker runs, over the image it was made for and no other the view may have moved to
    if (m_edit_preview_frame == k_preview_held)
        return m_running_filter && m_edit_preview.image.lock() == current_image() ? &m_edit_preview : nullptr;
    // the dialogs ask during the frame, after the viewport has drawn, so last frame's request is this frame's
    return ImGui::GetFrameCount() - m_edit_preview_frame <= 1 ? &m_edit_preview : nullptr;
}

bool HDRViewApp::begin_navigable_dialog(const char *title, bool &open, bool &folded)
{
    // A modal takes the fade's color as it begins, so a clear one leaves the app unfaded around it.
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32_BLACK_TRANS);
    const bool shown = ImGui::BeginModalDialog(title, open, ImGui::DialogPosition::Center,
                                               ImGuiWindowFlags_AlwaysAutoResize, &folded, true);
    ImGui::PopStyleColor();
    if (shown)
        m_navigable_dialog_frame = ImGui::GetFrameCount();
    return shown;
}

void HDRViewApp::draw_edit_command_dialog(EditCommand &cmd, bool &open)
{
    const auto &info = cmd.info();
    auto        ctx  = edit_context();

    // before BeginModalDialog(), which consumes `open`: this is the frame the dialog was asked for
    if (open)
        cmd.on_open(ctx);

    // Closed from its title bar as Cancel closes it. Dear ImGui handles that close button itself, which is told apart
    // as the one way a dialog open going in comes out unshown.
    const char *title    = info.names.front().c_str();
    const bool  was_open = ImGui::IsPopupOpen(title);
    static bool folded   = false;
    const bool  shown    = begin_navigable_dialog(title, open, folded);
    if (was_open && !shown)
    {
        m_edit_preview_frame = -2;
        cmd.on_close(ctx);
    }
    if (shown)
    {
        // The dialog is as wide as its widest row, and what fills the width (wrapped text, a strip) follows it. Dear
        // ImGui measures a reopened popup on a hidden first frame at no width at all, which wraps text a word to a
        // line; one more hidden frame shows it at the size it settles at.
        if (ImGui::IsWindowAppearing())
            ImGui::GetCurrentWindow()->HiddenFramesCannotSkipItems = 2;

        // A command that describes a preview shows it in the viewport as the controls move, through the code that
        // applies it; ctx.previewing tells the command, before it draws, whether this one does.
        static bool preview     = true;
        const bool  previewable = make_edit_preview(cmd, ctx).has_value();
        ctx.previewing          = preview && previewable;

        cmd.draw(ctx);

        if (info.draws_subject_selector)
            draw_edit_subject_selector();

        // The footer: what the edit covers and whether it is previewed, beside the buttons. Selection only is shown
        // only while there is a selection, without which an edit covers the whole image anyway.
        if (info.draws_subject_selector && m_roi.has_volume())
        {
            ImGui::Checkbox("Selection only", &m_edit_subject.selection_only);
            ImGui::Tooltip("Edit only the part of the image under the selection.");
            ImGui::SameLine();
        }

        if (previewable)
        {
            ImGui::Checkbox("Preview", &preview);
            ImGui::Tooltip("Show the edit on the current image before it is applied.");
            ImGui::SameLine();
            if (ctx.previewing)
                if (auto p = make_edit_preview(cmd, ctx))
                {
                    post_edit_preview(*p);
                    if (!m_preview_shader && !m_preview_shader_failed)
                    {
                        ImGui::TextDisabled("Preparing preview...");
                        ImGui::SameLine();
                    }
                }
        }

        // applied on confirm, not as the controls move: an edit per frame of a drag would fill the
        // history and rewrite every pixel it covers
        const auto result = ImGui::DialogButtons(info.confirm.c_str());
        if (result == ImGui::DialogResult::Confirm)
        {
            // The dialog is drawn against the current image, but confirming applies across the selection. An edit
            // made in the frame has landed already, where drawing its preview would apply it twice; one handed to a
            // worker keeps its preview up until the result lands on the current image.
            const bool previewed = edit_preview() != nullptr;
            apply_edit_command(cmd);
            m_edit_preview_frame = previewed && m_running_filter ? k_preview_held : -2;
            cmd.on_close(ctx);
            ImGui::CloseCurrentPopup();
        }
        else if (result == ImGui::DialogResult::Cancel)
        {
            m_edit_preview_frame = -2;
            cmd.on_close(ctx);
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

void HDRViewApp::after_modify(const ImagePtr &img)
{
    ++img->content_version; // invalidates the cached statistics and histograms

    // not finalize(): that would premultiply a straight-alpha image a second time. A structural entry has
    // rebuilt the layer tree itself by the time this runs.
    update_visibility();
}

bool HDRViewApp::step_selected_histories(bool forward)
{
    // one image's own history, stepped one entry; false when it had nothing to step
    auto step = [this, forward](const ImagePtr &img)
    {
        if (forward ? !img->history.has_redo() : !img->history.has_undo())
            return false;

        // an entry of the annotations alone leaves the pixels and what is computed from them as they are, and
        // is stepped over on an image that takes no other edit
        const bool pixels = forward ? img->history.redo_changes_pixels() : img->history.undo_changes_pixels();
        if (pixels && !can_edit(img))
            return false;
        if (pixels)
            img->cancel_stats();

        if (!(forward ? img->history.redo(*img) : img->history.undo(*img)))
            return false;

        if (pixels)
            after_modify(img);
        return true;
    };

    // every selected image steps, but the answer is the current image's
    auto current = current_image();
    bool stepped = false;
    for (const auto &img : selected_images())
    {
        const bool ok = step(img);
        if (img == current)
            stepped = ok;
    }
    return stepped;
}

void HDRViewApp::settle_annotations_for_history()
{
    // what a drag had under way is put back, and what is already done is recorded, before the history moves
    cancel_annotation_drag();
    m_annotation_renaming = -1;
    if (auto img = current_image())
        record_annotation_edit(*img);
}

void HDRViewApp::after_history_step(const std::vector<Annotation> &before)
{
    // The annotation the step brought back or put back as it was is the selected one afterwards, so that an
    // annotation rasterized or deleted is selected again once that is undone.
    if (auto img = current_image())
        if (const int changed = changed_annotation(before, img->annotations); changed >= 0)
            set_active_annotation(changed);

    // A path still being drawn goes on being drawn, an anchor shorter or longer; anything else lets go of the
    // anchor the pen had, which may no longer be there.
    const int  active = active_annotation();
    const bool path   = active >= 0 && current_image()->annotations[size_t(active)].shape == Annotation::Shape::Path;
    m_annotation_path = {path && m_annotation_path.drawing};
}

bool HDRViewApp::undo()
{
    m_toolbox.finish();
    settle_annotations_for_history();
    const auto before  = current_image() ? current_image()->annotations : std::vector<Annotation>{};
    const bool stepped = step_selected_histories(false);
    after_history_step(before);
    return stepped;
}

bool HDRViewApp::redo()
{
    m_toolbox.finish();
    settle_annotations_for_history();
    const auto before  = current_image() ? current_image()->annotations : std::vector<Annotation>{};
    const bool stepped = step_selected_histories(true);
    after_history_step(before);
    return stepped;
}

void HDRViewApp::close_image(int index)
{
    m_toolbox.finish();

    if (!is_valid(index))
        index = current_image_index();

    auto img = image(index);
    if (!img || !img->history.is_modified())
    {
        close_image_immediately(index);
        return;
    }

    m_pending_discard                       = PendingDiscard::CloseImage;
    m_pending_close_index                   = index;
    dialog("Discard unsaved changes?").open = true;
}

void HDRViewApp::close_all_images()
{
    if (!any_image_modified())
    {
        close_all_images_immediately();
        return;
    }

    m_pending_discard                       = PendingDiscard::CloseAll;
    dialog("Discard unsaved changes?").open = true;
}

bool HDRViewApp::scope_matters(const ConstImagePtr &img)
{
    // with one group every scope names the same channels, so there is nothing to decide
    return img && img->groups.size() > 1;
}

bool HDRViewApp::any_image_modified() const
{
    for (const auto &img : m_images)
        if (img && img->history.is_modified())
            return true;
    return false;
}

void HDRViewApp::apply_pending_discard()
{
    const auto what   = m_pending_discard;
    m_pending_discard = PendingDiscard::None;

    switch (what)
    {
    case PendingDiscard::CloseImage: close_image_immediately(m_pending_close_index); break;
    case PendingDiscard::CloseAll: close_all_images_immediately(); break;
    case PendingDiscard::Quit: m_params.appShallExit = true; break;
    case PendingDiscard::None: break;
    }

    m_pending_close_index = -1;
}

void HDRViewApp::draw_confirm_discard_dialog(bool &open)
{
    // one prompt for all three cases; which is being asked about is in m_pending_discard
    const char *message = m_pending_discard == PendingDiscard::CloseImage
                              ? "This image has edits that have not been saved. Closing it will discard them."
                              : "Some open images have edits that have not been saved. Continuing will discard them.";

    auto result = ImGui::ConfirmDialog("Discard unsaved changes?", open, message, "Discard");
    if (result == ImGui::DialogResult::Confirm)
        apply_pending_discard();
    else if (result == ImGui::DialogResult::Cancel)
    {
        m_pending_discard     = PendingDiscard::None;
        m_pending_close_index = -1;
    }
}

void HDRViewApp::draw_edit_subject_selector()
{
    // the same setting the Edit menu shows, so the two cannot disagree about what the next edit covers
    auto       img     = current_image();
    const bool matters = scope_matters(img);

    // always settable, since the setting is remembered across images; the footer has "Selection only"
    ImGui::Spacing();
    if (ImGui::BeginCombo("Apply to", edit_scope_name(m_edit_subject.scope)))
    {
        for (int i = 0; i < EditSubject::Scope_COUNT; ++i)
            if (ImGui::Selectable(edit_scope_name(i), m_edit_subject.scope == i))
                m_edit_subject.scope = EditSubject::Scope(i);
        ImGui::EndCombo();
    }
    ImGui::Tooltip(!matters && img ? "Which channels the edit covers. This image has a single channel group, so all "
                                     "three choices cover the same channels."
                                   : "Which channels the edit covers.");
}

/// A filter running off the main thread, with what is needed to finish or abandon it.
/**
    The worker writes only `results` and `progress`; the main thread reads `done` once a frame and applies
    the results.
*/
struct HDRViewApp::RunningFilter
{
    ImagePtr         image;
    std::string      name;
    std::vector<int> channels;
    Box2i            bounds;

    /// Filters one of `channels`, given its index among them and a share of the progress bar.
    std::function<Array2Df(const Array2Df &, int, AtomicProgress)> filter;

    int2                  new_size{0};                   ///< The size of the results; zero keeps the image's shape.
    EditExtent            extent = EditExtent_Structure; ///< How a reshaping lands, whether the view refits to it
    std::vector<Array2Df> results;
    AtomicProgress        progress{true};
    std::atomic<bool>     done{false};
    std::thread           worker;

    /// Cancel and join the worker, which reads this object and the thread pool.
    ~RunningFilter()
    {
        progress.cancel();
        if (worker.joinable())
            worker.join();
    }
};

void HDRViewApp::modify_channels_async(const ImagePtr &img, const string &name, const EditSubject &subject,
                                       const ChannelFilter &filter)
{
    if (!can_edit(img))
        return;

    if (m_running_filter)
    {
        m_filter_queue.push_back([this, img, name, subject, filter]
                                 { modify_channels_async(img, name, subject, filter); });
        return;
    }

    auto [channels, bounds] = resolve_subject(img, subject, m_roi);
    if (channels.empty() || !bounds.has_volume())
        return;

    auto running      = std::make_shared<RunningFilter>();
    running->image    = img;
    running->name     = name;
    running->channels = channels;
    running->bounds   = bounds;

    // the filter sees the whole channel but produces only this rectangle, so a selection costs the
    // selection and not the image
    const int2  offset = bounds.min - img->data_window.min;
    const Box2i local{offset, offset + bounds.size()};
    running->filter = [filter, local](const Array2Df &channel, int slot, AtomicProgress p)
    { return filter(channel, local, slot, p); };

    start_filter(std::move(running));
}

void HDRViewApp::resample_image_async(const ImagePtr &img, const string &name, int2 size, const ChannelResampler &op,
                                      EditExtent extent)
{
    if (!can_edit(img) || size.x <= 0 || size.y <= 0)
        return;

    if (m_running_filter)
    {
        m_filter_queue.push_back([this, img, name, size, op, extent]
                                 { resample_image_async(img, name, size, op, extent); });
        return;
    }

    auto running      = std::make_shared<RunningFilter>();
    running->image    = img;
    running->name     = name;
    running->bounds   = img->data_window;
    running->new_size = size;
    running->extent   = extent;
    running->channels.resize(img->channels.size());
    for (size_t i = 0; i < img->channels.size(); ++i) running->channels[i] = int(i);
    running->filter = [op](const Array2Df &channel, int, AtomicProgress p) { return op(channel, p); };

    start_filter(std::move(running));
}

void HDRViewApp::start_filter(std::shared_ptr<RunningFilter> running)
{
    // the statistics tasks read the very pixels the filter is about to
    running->image->cancel_stats();

    running->results.resize(running->channels.size());

    RunningFilter *raw = running.get();
    m_running_filter   = std::move(running);

    // filters every channel into raw->results; runs on a worker where there is one, see below
    auto do_the_work = [raw]
    {
        const float share = 1.f / float(raw->channels.size());
        for (size_t i = 0; i < raw->channels.size() && !raw->progress.canceled(); ++i)
        {
            // a share of the same total, not a copy, so Cancel reaches the filter partway through a
            // channel and not only between channels
            raw->results[i] = raw->filter(raw->image->channels[size_t(raw->channels[i])], int(i),
                                          AtomicProgress{raw->progress, share});
        }

        if (!raw->progress.canceled())
            raw->progress.set_done();

        raw->done.store(true);
    };

#if defined(__EMSCRIPTEN__)
    // the web build has no pthreads, so this runs inline: the page stops responding for the duration and
    // there is nothing to cancel
    do_the_work();
    drain_running_filter();
#else
    dialog("Applying filter...").open = true;

    // reading the channels is safe for as long as this runs: a second edit is refused while a filter is
    // in flight, and the image cannot be closed without canceling it. Kept rather than detached, so
    // closing the window can stop it and wait; see ~RunningFilter().
    raw->worker = std::thread(
        [this, do_the_work]
        {
            do_the_work();
            // the frame loop may be idle waiting on window events rather than spinning
            wake_event_loop();
        });
#endif
}

void HDRViewApp::drain_running_filter()
{
    if (!m_running_filter || !m_running_filter->done.load())
        return;

    auto running     = std::move(m_running_filter);
    m_running_filter = nullptr;

    // a preview held for this result ends as it lands, or with the run
    if (m_edit_preview_frame == k_preview_held &&
        (running->image == m_edit_preview.image.lock() || running->progress.canceled()))
        m_edit_preview_frame = -2;

    // a partial result is a wrong one, so an abandoned run changes nothing
    if (running->progress.canceled())
    {
        spdlog::debug("Filter '{}' was canceled.", running->name);
        // cancel means the whole run, not just the image it had reached
        m_filter_queue.clear();
        return;
    }

    const auto &channels = running->channels;
    const Box2i bounds   = running->bounds;
    auto       &results  = running->results;

    auto ctx = edit_context(running->image);

    if (const int2 size = running->new_size; size.x > 0 && size.y > 0)
    {
        // the results are a different size than what they were computed from, so the channels are
        // replaced outright and the windows moved to match
        modify_image(
            ctx, running->name,
            [size, &results](Image &image)
            {
                for (size_t i = 0; i < image.channels.size(); ++i)
                {
                    image.channels[i].resize(size);
                    std::copy(results[i].data(), results[i].data() + results[i].num_elements(),
                              image.channels[i].data());
                    image.channels[i].texture_is_dirty = true;
                }
                image.data_window    = Box2i{image.data_window.min, image.data_window.min + size};
                image.display_window = image.data_window;
            },
            structure_undo, running->extent);
        start_next_filter();
        return;
    }

    modify_image(
        ctx, running->name,
        [&channels, &bounds, &results](Image &image)
        {
            const int2 offset = bounds.min - image.data_window.min;
            const int2 extent = bounds.size();
            for (size_t i = 0; i < channels.size(); ++i)
                image.channels[size_t(channels[i])].upload_tile(Box2i{offset, offset + extent}, results[i].data());
        },
        [&channels, &bounds](const Image &image, const string &n) -> UndoPtr
        { return std::make_unique<ChannelRectsUndo>(image, channels, bounds, n); });

    start_next_filter();
}

void HDRViewApp::start_next_filter()
{
    if (m_filter_queue.empty())
        return;

    auto next = m_filter_queue.front();
    m_filter_queue.erase(m_filter_queue.begin());
    next();
}

void HDRViewApp::draw_filter_progress_dialog(bool &open)
{
    if (!m_running_filter)
    {
        open = false;
        return;
    }

    if (ImGui::BeginModalDialog("Applying filter...", open, ImGui::DialogPosition::Center))
    {
        if (!m_running_filter)
        {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        // as above: the window is sized from its contents, so a bar filling the available width has none
        // to fill and the dialog shrinks to the Cancel button
        ImGui::Dummy(ImVec2(24.f * HelloImGui::EmSize(), 0.f));

        ImGui::TextUnformatted(m_running_filter->name.c_str());
        if (!m_filter_queue.empty())
        {
            // the bar measures one image; a multi-selection runs them one after another
            ImGui::SameLine();
            ImGui::TextDisabled("(%d more image%s)", int(m_filter_queue.size()), m_filter_queue.size() == 1 ? "" : "s");
        }
        ImGui::ProgressBar(m_running_filter->progress.progress(), ImVec2(-FLT_MIN, 0.f));

        // only asks the filter to stop; drain_running_filter() throws the partial result away
        if (ImGui::Button("Cancel") || ImGui::Shortcut(ImGuiKey_Escape))
            m_running_filter->progress.cancel();

        if (m_running_filter->done.load())
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }
}
