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
#include "edit/tools/annotate.h"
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
/// The preview frame of an edit confirmed and passed to a worker, whose preview stays until its result arrives.
constexpr int k_preview_held = std::numeric_limits<int>::max();

std::optional<std::vector<ClipboardFile>> copy_to_system_clipboard(const Image &img, bool sdr);
} // namespace

ImagePtr HDRViewApp::target_image() { return m_target_image_override ? m_target_image_override : current_image(); }

std::vector<int> HDRViewApp::target_groups(const ConstImagePtr &img) const
{
    // the override identifies a group of one image, and each image numbers its own groups, so it does not apply
    // to the other images an edit covers
    return ::target_groups(img, img == m_target_image_override ? m_target_group_override : -1);
}

void HDRViewApp::with_target_group(int image_index, int group, const std::function<void()> &body)
{
    // restored however `body` exits: targeting a group must not change the selection, and an action that
    // removes the group would leave the override pointing to a deleted group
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
    // a targeted group belongs to one image, which may not be the current one; see target_groups()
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

        // the view framed an image of a different size, unless a preview already framed the result
        if (extent == EditExtent_Structure)
            fit_view(ViewWindow_Display, false);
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
    // one context and one apply() per image, so each is its own undo entry. Each starts from the same
    // selection, since cropping clears it and the images after the first would have nothing to crop.
    const Box2i roi           = m_roi;
    const auto  clipboard_was = m_clipboard;
    for (const auto &img : edit_command_images(cmd))
    {
        m_roi = roi;
        cmd.apply(edit_context(img));
    }

    // Copy and Cut also put the app's clipboard image on the system clipboard
    if (m_clipboard && m_clipboard != clipboard_was)
        copy_to_system_clipboard(*m_clipboard, false);
}

namespace
{

/// zlib's fastest level, for the PNG and the TIFF, since a clipboard's file is temporary.
/**
    It is several times faster than the default, for a file at most an eighth larger.
*/
constexpr int k_clipboard_zlib_level = 1;

/// \p img in each encoding a copy includes, or with \p sdr only the 8-bit ones, which Copy as SDR writes.
/**
    The EXR and the TIFF store the samples unchanged, in the image's own primaries, and the PNG stores them as PQ, in
    BT.2020's, where ClipboardEncodings enables it. We dither the 8-bit encodings, the sRGB PNG and the bitmap, and
    clip them at SDR white.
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
    // with the floating-point predictor, which every float TIFF uses, about the EXR's size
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
    HDRView's own paste recognizes these files when it reads them back, and uses the app's clipboard instead, which
    stores the image at full precision.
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

/// Read the system clipboard's image and pass it to \p use within a frame.
/**
    Natively the read completes immediately, in the frame that requested it. On the web it completes outside any
    frame, once the browser has read the clipboard, and we call \p use in the next frame.
*/
void read_clipboard_then(HDRViewApp &app, std::function<void(ClipboardRead)> use)
{
    read_clipboard_image(
        [&app, use = std::move(use)](ClipboardRead read) mutable
        {
            if (ImGui::GetCurrentContext()->WithinFrameScope)
                return use(std::move(read));
            app.post_to_main_thread([use = std::move(use), read = std::move(read)]() mutable { use(std::move(read)); });
            HelloImGui::RequestRefresh();
        });
}

/// \p stem with the extension of \p file's type.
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

/// Store another application's image from \p read in the app's clipboard, returning whether it then has one.
/**
    HDRView's own copy is already there. If the read finds anything else, another application has copied since,
    so HDRView's copy is stale and a paste does not fall back to it.
*/
bool take_clipboard_file(HDRViewApp &app, const ClipboardRead &read)
{
    // we have already logged the reason for a failed read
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
        // decoded immediately, since the paste that requested it runs next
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

/// Open another application's image from \p read, or else a copy of HDRView's own, beside the current image.
void open_clipboard_file(HDRViewApp &app, const ClipboardRead &read)
{
    const auto &file = read.file;
    if (file && !is_own_clipboard_file(*file))
        app.load_image(clipboard_file_name(next_pasted_image_name(), *file), file->bytes, true);
    else if (!file && !read.failed)
    {
        // another application has copied something else since, so HDRView's own copy is stale
        app.set_clipboard(nullptr);
        spdlog::warn("The clipboard holds no image.");
    }
    else if (auto clip = app.clipboard())
    {
        // a copy, since edits to the new image must not change the clipboard; named without an extension, since it
        // has no file format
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

    // we read the PNG back, so a paste in HDRView gives what other applications get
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

void read_clipboard_size(HDRViewApp &app, std::function<void(int2)> use)
{
    read_clipboard_then(app,
                        [&app, use = std::move(use)](ClipboardRead read)
                        {
                            if (take_clipboard_file(app, read))
                                use(app.clipboard()->size());
                        });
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

    // we read the system clipboard first, since another application may have copied an image since HDRView did
    read_clipboard_then(*this,
                        [this, run](ClipboardRead read)
                        {
                            // without an image to paste into, a paste opens the clipboard's image
                            if (!target_image())
                                return open_clipboard_file(*this, read);
                            if (take_clipboard_file(*this, read))
                                run();
                        });
}

bool HDRViewApp::edit_command_enabled(const EditCommand &cmd)
{
    // without an image to paste into, a paste opens the clipboard's image instead; see invoke_edit_command()
    if (cmd.info().reads_clipboard && !target_image())
        return can_open_clipboard_image();
    if (cmd.info().needs_editable && !can_edit(target_image()))
        return false;
    // another application's image, which the command receives only after invoke_edit_command() reads it
    if (cmd.info().reads_clipboard && clipboard_holds_image())
        return true;
    return cmd.enabled(edit_context());
}

void HDRViewApp::post_edit_preview(const EditPreview &preview)
{
    m_edit_preview       = preview;
    m_edit_preview_frame = ImGui::GetFrameCount();
    // We build the preview shader in the background from startup where the driver allows it, and here otherwise,
    // which can take seconds. Until it is ready, the viewer's shader draws the image and the dialog shows a notice.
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
    // kept while the edit's worker runs, only over the image it was made for, even if the view changed images
    if (m_edit_preview_frame == k_preview_held)
        return m_running_filter && m_edit_preview.image.lock() == current_image() ? &m_edit_preview : nullptr;
    // the dialogs request it during the frame, after the viewport has drawn, so last frame's request applies now
    return ImGui::GetFrameCount() - m_edit_preview_frame <= 1 ? &m_edit_preview : nullptr;
}

bool HDRViewApp::begin_navigable_dialog(const char *title, bool &open, bool &folded)
{
    // a modal reads the dim color when it begins, so a transparent one leaves the app undimmed around it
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

    // before BeginModalDialog(), which resets `open`: this is the frame in which the dialog was requested
    if (open)
        cmd.on_open(ctx);

    // The title bar's close button acts like Cancel. Dear ImGui handles that button, and we detect it as the only way
    // a dialog that was open before the call is not shown after it.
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
        // The dialog is as wide as its widest row, and items that fill the width (wrapped text, a strip) follow it.
        // Dear ImGui measures a reopened popup on a hidden first frame at zero width, which wraps text one word per
        // line; one more hidden frame shows it at its final size.
        if (ImGui::IsWindowAppearing())
            ImGui::GetCurrentWindow()->HiddenFramesCannotSkipItems = 2;

        // A command that describes a preview shows it in the viewport as the controls change, through the code that
        // applies it; ctx.previewing indicates to the command, before it draws, whether the preview is shown.
        static bool preview     = true;
        const bool  previewable = make_edit_preview(cmd, ctx).has_value();
        ctx.previewing          = preview && previewable;

        cmd.draw(ctx);

        if (info.draws_subject_selector)
            draw_edit_subject_selector();

        // The footer: the edit's scope and whether it is previewed, beside the buttons. The "Selection only" checkbox
        // appears only while there is a selection, since without one an edit covers the whole image.
        if (info.draws_subject_selector && m_roi.has_volume())
        {
            ImGui::CompactCheckbox("Selection only", &m_edit_subject.selection_only);
            ImGui::Tooltip("Edit only the part of the image under the selection.");
            ImGui::SameLine();
        }

        if (previewable)
        {
            ImGui::CompactCheckbox("Preview", &preview);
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

        // applied on confirm, not as the controls change, since an edit per frame of a drag would fill the
        // history and rewrite every pixel it covers
        const auto result = ImGui::DialogButtons(info.confirm.c_str());
        if (result == ImGui::DialogResult::Confirm)
        {
            // We draw the dialog for the current image, but confirming applies the edit across the selection. An
            // edit made in this frame is already applied, so drawing its preview would apply it twice; an edit passed
            // to a worker keeps its preview until the result arrives on the current image.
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

    // not finalize(), which would premultiply a straight-alpha image a second time; a structural entry has
    // already rebuilt the layer tree when this runs
    update_visibility();
}

bool HDRViewApp::step_selected_histories(bool forward)
{
    // We first finish any tool action or drag in progress and record any pending annotation edit, so that the
    // history holds every edit before we step it.
    m_toolbox.finish();
    AnnotateTool &annotate = annotate_tool(m_toolbox);
    annotate.settle();
    auto current = current_image();
    if (current)
        record_annotation_edit(*current);
    const auto before = current ? current->annotations : std::vector<Annotation>{};

    // steps one image's own history by one entry; false when it has no entry to step
    auto step = [this, forward](const ImagePtr &img)
    {
        if (!can_step_history(img, forward))
            return false;

        // an entry that changes only annotations leaves the pixels and their statistics unchanged
        const bool pixels = forward ? img->history.redo_changes_pixels() : img->history.undo_changes_pixels();
        if (pixels)
            img->cancel_stats();

        if (!(forward ? img->history.redo(*img) : img->history.undo(*img)))
            return false;

        if (pixels)
            after_modify(img);
        return true;
    };

    // every selected image steps, but the result is the current image's
    bool stepped = false;
    for (const auto &img : selected_images())
    {
        const bool ok = step(img);
        if (img == current)
            stepped = ok;
    }

    annotate.history_stepped(current, before);
    return stepped;
}

bool HDRViewApp::undo() { return step_selected_histories(false); }

bool HDRViewApp::redo() { return step_selected_histories(true); }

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
    // with one group, every scope selects the same channels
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
    // one prompt for all three cases; m_pending_discard stores which one applies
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
    // the same setting the Edit menu shows, so the two always agree on the next edit's scope
    auto       img     = current_image();
    const bool matters = scope_matters(img);

    // always settable, since the setting persists across images; the footer has "Selection only"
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

/// A filter running on a worker thread, with the state needed to finish or cancel it.
/**
    The worker writes only `results` and `progress`; the main thread reads `done` once per frame and applies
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
    EditExtent            extent = EditExtent_Structure; ///< Whether the view refits to a reshaping
    std::vector<Array2Df> results;
    AtomicProgress        progress{true};
    std::atomic<bool>     done{false};
    std::thread           worker;

    /// Cancel and join the worker, which uses this object and the thread pool.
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

    // the filter reads the whole channel but produces only this rectangle, so the cost scales with the
    // selection, not the image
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
    // the statistics tasks read the pixels the filter will overwrite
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
            // a share of the same total, not a copy, so Cancel stops the filter partway through a channel, not
            // only between channels
            raw->results[i] = raw->filter(raw->image->channels[size_t(raw->channels[i])], int(i),
                                          AtomicProgress{raw->progress, share});
        }

        if (!raw->progress.canceled())
            raw->progress.set_done();

        raw->done.store(true);
    };

#if defined(__EMSCRIPTEN__)
    // the web build has no pthreads, so this runs inline: the page does not respond meanwhile, and the user
    // cannot cancel
    do_the_work();
    drain_running_filter();
#else
    dialog("Applying filter...").open = true;

    // Reading the channels is safe while this runs, since we refuse a second edit while a filter is running,
    // and closing the image cancels the filter. We keep the thread instead of detaching it, so closing the
    // window can stop it and wait; see ~RunningFilter().
    raw->worker = std::thread(
        [do_the_work]
        {
            do_the_work();
            // the frame loop may be waiting for window events instead of running
            HelloImGui::RequestRefresh();
        });
#endif
}

void HDRViewApp::drain_running_filter()
{
    if (!m_running_filter || !m_running_filter->done.load())
        return;

    auto running     = std::move(m_running_filter);
    m_running_filter = nullptr;

    // a preview kept for this result ends when the result arrives, or when the run ends
    if (m_edit_preview_frame == k_preview_held &&
        (running->image == m_edit_preview.image.lock() || running->progress.canceled()))
        m_edit_preview_frame = -2;

    // a partial result is wrong, so a canceled run changes nothing
    if (running->progress.canceled())
    {
        spdlog::debug("Filter '{}' was canceled.", running->name);
        // cancel stops the whole run, not only the current image
        m_filter_queue.clear();
        return;
    }

    const auto &channels = running->channels;
    const Box2i bounds   = running->bounds;
    auto       &results  = running->results;

    auto ctx = edit_context(running->image);

    if (const int2 size = running->new_size; size.x > 0 && size.y > 0)
    {
        // the results differ in size from their input, so we replace the channels and move the windows to
        // match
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

        // as above: the window is sized from its contents, so a bar that fills the available width has no
        // width to fill, and the dialog shrinks to the Cancel button
        ImGui::Dummy(ImVec2(24.f * HelloImGui::EmSize(), 0.f));

        ImGui::TextUnformatted(m_running_filter->name.c_str());
        if (!m_filter_queue.empty())
        {
            // the bar shows one image's progress; a multi-selection processes the images in sequence
            ImGui::SameLine();
            ImGui::TextDisabled("(%d more image%s)", int(m_filter_queue.size()), m_filter_queue.size() == 1 ? "" : "s");
        }
        ImGui::ProgressBar(m_running_filter->progress.progress(), ImVec2(-FLT_MIN, 0.f));

        // only requests a stop; drain_running_filter() discards the partial result
        if (ImGui::Button("Cancel") || ImGui::Shortcut(ImGuiKey_Escape))
            m_running_filter->progress.cancel();

        if (m_running_filter->done.load())
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }
}
