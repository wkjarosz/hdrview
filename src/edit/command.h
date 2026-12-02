//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "box.h"
#include "edit/progress.h"
#include "edit/subject.h"
#include "fwd.h"

#include <array>
#include <functional>
#include <imgui.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/// How far an edit reached, which says what has to be rebuilt afterwards.
using EditExtent = int;
enum EditExtent_ : EditExtent
{
    EditExtent_Pixels = 0,     ///< Pixels within the channels the image already had
    EditExtent_Structure,      ///< The channel list or the windows: the layer tree is rebuilt and the view refit
    EditExtent_StructureInView ///< As EditExtent_Structure, but the view keeps a preview's framing
};

/// Produces a rectangle of one channel, in channel-local coordinates.
/**
    Given the whole channel to read from, its index among those covered, and a share of the progress bar.
*/
using ChannelFilter = std::function<Array2Df(const Array2Df &, const Box2i &, int, AtomicProgress)>;
/// Produces a whole channel at the image's new size, from the channel it replaces.
using ChannelResampler = std::function<Array2Df(const Array2Df &, AtomicProgress)>;

/// A point-wise edit, as src/shared/edits.h applies it: an op and the parameters it reads.
/**
    What an edit command that maps each pixel on its own describes itself as, so that applying it and previewing
    it run the same code. See apply_point_edit() in edit/edit_ops.h.
*/
struct PointEdit
{
    int      op = 0; ///< One of the EDIT_ constants in src/shared/edits.h; 0, EDIT_NONE, leaves the samples alone
    float4   p0{0.f}, p1{0.f};
    float3x3 m0{la::identity}, m1{la::identity};
};

/// An environment map remap, as the image shader previews it: the image read as one mapping and shown as another.
struct EnvmapRemap
{
    int      src = 0, dst = 0;       ///< EnvMapping values: what the image is, and what it becomes
    int2     size{0};                ///< The size it becomes
    float3x3 rotation{la::identity}; ///< Turns a direction of the result into the source's
    int      sampling = 0;           ///< An EnvMapSampling: how the source is read
    int      quality  = 1;           ///< Samples per axis, or EWA's maximum anisotropy
    float    sigma    = 0.5f;        ///< The supersampling Gaussian's standard deviation, in output pixels
};

/// A shift of the subject's channels, as the image shader previews it: see shifted() in edit/filters.h.
struct ShiftEdit
{
    float2 offset{0.f}; ///< In samples; positive moves the image right and down
    int    sampler = 0; ///< A Sampler, for a fractional offset
    int2   borders{0};  ///< The BorderMode across and down
};

/// A bump map's conversion to normals, as the image shader previews it: see bump_normal() in src/shared/edits.h.
struct BumpEdit
{
    float2 scale{1.f}; ///< What bump_normal() scales the slopes across and down by
    int2   borders{0}; ///< The BorderMode across and down
};

/// A gradient over the shown group, as the image shader previews it; see gradient_sample() in src/shared/edits.h.
struct GradientEdit
{
    int    type    = 0;          ///< One of the GRADIENT_ constants in src/shared/edits.h
    bool   clamped = true;       ///< Whether the colors stop changing past the start and the end
    bool   smooth  = false;      ///< Whether to ease between the colors with smootherstep rather than linearly
    float2 start{0.f}, end{0.f}; ///< In image coordinates
    float4 from{0.f}, to{0.f};   ///< The colors at the start and at the end, straight
    float  opacity    = 1.f;
    int    alpha_slot = -1; ///< Which of the group's channels is an alpha premultiplying the others, or -1
};

/// One stamp of a brush over the shown group, as the image shader previews it; see brush_sample().
struct BrushEdit
{
    int    mode = 0;    ///< One of the BRUSH_ constants in src/shared/edits.h
    float2 center{0.f}; ///< In image coordinates
    float  size = 0.f, hardness = 0.f, roundness = 1.f, angle = 0.f; ///< As in brush_opacity()
    float4 color{0.f};                                                ///< The color BRUSH_PAINT applies, straight
    float  opacity    = 1.f;
    int    alpha_slot = -1; ///< Which of the group's channels is an alpha premultiplying the others, or -1
    int2   clone_offset{0}; ///< The offset BRUSH_CLONE reads from, relative to the pixel it writes
};

/// A line over the shown group, as the image shader previews it; see line_coverage().
struct LineEdit
{
    float2 start{0.f}, end{0.f}; ///< In image coordinates
    float  width = 1.f;          ///< In pixels
    float  stroke = 0.f;         ///< The width of the stroke around the line, in pixels, or 0 for none
    float  roundness = 0.f;      ///< From 0 for square ends to 1 for round ones
    float4 color{0.f};           ///< Straight
    float4 stroke_color{0.f};    ///< Straight
    int    alpha_slot = -1;      ///< Which of the group's channels is an alpha premultiplying the others, or -1

    /// The coverage of the pixel centered at \p p by the stroke and by the fill, in that order.
    float2 coverage(float2 p) const;
};

/// An irradiance map, as the image shader previews it: see irradiance_envmap() in edit/envmap.h.
struct IrradianceEdit
{
    int  mapping = 0; ///< The EnvMapping of both the image and the result
    int2 size{0};     ///< The size the result has
    /// The nine spherical harmonic coefficients, each across the four channels the viewport shows.
    std::array<float4, 9> coefficients{};
    int                   shown = 0; ///< Which of those four slots show a channel at all, a bit each
};

/// The view's zoom and pan, which an edit dialog previewing a reshaped image takes over and gives back.
struct ViewState
{
    float  zoom = 1.f;
    float2 translate{0.f};
};

/// What an edit command sees of the application: the image, the subject, and the ways to change it.
/**
    Filled in by HDRViewApp::edit_context(), and by the tests directly. Most ways of changing an image are
    free functions over this (see edit/edit_ops.h); the two here need the worker thread and progress dialog.
*/
struct EditContext
{
    ImagePtr         image;                          ///< The image being edited; null when there is none.
    EditSubject      subject;                        ///< Which of the image's pixels an edit covers.
    Box2i            roi;                            ///< The selection, in image coordinates; may be empty.
    std::vector<int> target_groups;                  ///< The groups a group edit acts on; see target_groups().
    float4           background{0.f, 0.f, 0.f, 1.f}; ///< The color the viewport draws behind the image.
    ImagePtr        *clipboard = nullptr;            ///< The image last cut or copied, shared by every image.

    /// Put an image into the list beside the one being edited and select it; the string is its partname.
    std::function<void(ImagePtr, std::string)> add_image;

    std::function<void(const Box2i &)> set_selection;         ///< Set the selection, which cropping clears.
    std::function<void()>              draw_subject_selector; ///< Draw the shared "Apply to" controls.

    /// Called once an edit has landed, so the application can rebind its textures and refit the view.
    std::function<void(EditExtent)> edited;

    /// Whether the dialog drawing the command previews it in the viewport.
    bool                                   previewing = false;
    std::function<ViewState()>             view;     ///< The view's zoom and pan.
    std::function<void(const ViewState &)> set_view; ///< Set the view's zoom and pan.
    /// Fit and center the view on the given display window, as it would frame an image reshaped to it.
    std::function<void(const Box2i &)> fit_view;

    /// Filter the subject's channels on a worker, behind a cancellable progress bar; one undoable step.
    std::function<void(const std::string &name, const ChannelFilter &filter)> modify_channels_async;
    /// The same, resampling every channel into a new size that replaces the image, refitting the view as extent says.
    std::function<void(const std::string &name, int2 size, const ChannelResampler &op, EditExtent extent)>
        resample_image_async;
};

/// One undoable edit: what it is called, what it draws, and what it does.
/**
    Add one by writing a subclass and adding it in its file's add_*_commands() (edit/commands/). Parameters live as
    members, so they persist between openings; HDRViewApp::draw_edit_command_dialog() draws the dialog shell around
    draw(): the "Apply to" controls, then a footer of Selection only, Preview and Cancel/Confirm.
*/
class EditCommand
{
public:
    /// Everything the action registry, the menu and the command palette need to address this command.
    struct Info
    {
        /// Shown in the menu; the first is also the key the action registry and the tests address it by.
        std::vector<std::string> names;
        std::string              icon;
        ImGuiKeyChord            chord      = ImGuiKey_None;
        bool                     has_dialog = false; ///< Whether invoking this opens a dialog rather than editing.

        std::string confirm = "Apply"; ///< What the confirming button says. Ignored without a dialog.

        bool draws_subject_selector = true; ///< Whether "Apply to" means anything here, and so is shown.
        bool fans_out               = true; ///< Whether a multi-selection runs this once per image.
        bool needs_editable         = true; ///< Whether the image has to accept edits for this to be offered.
        /// Whether this reads EditContext::clipboard, which the application first fills from the system clipboard.
        bool reads_clipboard = false;
        /// Whether this, though it edits at once, has a dialog to ask through first when asks() says to.
        bool may_ask = false;
    };

    explicit EditCommand(Info info) : m_info(std::move(info)) {}
    virtual ~EditCommand() = default;

    /// Built once, in the constructor: the menu, the palette and the action registry read it every frame.
    const Info &info() const { return m_info; }

    /// Draw the command's own parameter controls; the chrome is drawn around this.
    virtual void draw(EditContext &) {}

    /// Perform the edit. Called on confirm, or immediately for a command with no dialog.
    virtual void apply(const EditContext &) = 0;

    /// The point-wise edit this command makes with its current settings, or none for an edit of another kind.
    virtual std::optional<PointEdit> point_edit(const EditContext &) const { return std::nullopt; }
    /// The envmap remap this command makes with its current settings, for the viewport to preview, or none.
    virtual std::optional<EnvmapRemap> remap_preview(const EditContext &) const { return std::nullopt; }
    /// The shift this command makes with its current settings, for the viewport to preview, or none.
    virtual std::optional<ShiftEdit> shift_preview(const EditContext &) const { return std::nullopt; }
    /// The bump map's conversion to normals this command makes, for the viewport to preview, or none.
    virtual std::optional<BumpEdit> bump_preview(const EditContext &) const { return std::nullopt; }
    /// The irradiance map this command makes, for the viewport to preview, or none.
    virtual std::optional<IrradianceEdit> irradiance_preview(const EditContext &) const { return std::nullopt; }
    /// Steer the preview by a drag over it from \p from to \p to, in the previewed image's uv; whether it did.
    /**
        \p size is the previewed image's size in pixels. Only while the command's dialog previews it. A drag it does
        not take pans the viewport as usual.
    */
    virtual bool drag_preview(float2 /*from*/, float2 /*to*/, float2 /*size*/) { return false; }
    /// The matrix the image shows its samples through once this edit has retagged them, or none if it leaves the tag.
    virtual std::optional<float3x3> M_to_sRGB_after(const EditContext &) const { return std::nullopt; }

    /// Whether the command can run at all, beyond the image accepting edits.
    virtual bool enabled(const EditContext &) const { return true; }
    /// Whether invoking a command that may_ask opens its dialog this time, rather than editing at once.
    virtual bool asks(const EditContext &) const { return false; }

    /// Called as the dialog opens, for anything that has to be read from the image each time.
    virtual void on_open(EditContext &) {}
    /// Called as it closes, either way, for anything that must not be carried to the next image.
    virtual void on_close(EditContext &) {}

protected:
    /// A subclass constructor may adjust the fields it would rather set by name than pass positionally.
    Info m_info;
};

using EditCommandPtr = std::unique_ptr<EditCommand>;
