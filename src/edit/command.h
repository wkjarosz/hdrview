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

/// What an edit changed, which determines what we rebuild afterwards.
using EditExtent = int;
enum EditExtent_ : EditExtent
{
    EditExtent_Pixels = 0,     ///< Only pixels of the existing channels
    EditExtent_Structure,      ///< The channel list or the windows; we rebuild the layer tree and refit the view
    EditExtent_StructureInView ///< As EditExtent_Structure, but we keep the preview's view instead of refitting
};

/// Produces a rectangle of one channel, in channel-local coordinates.
/**
    The arguments are the whole source channel, the rectangle, the channel's index among those covered, and a
    share of the progress.
*/
using ChannelFilter = std::function<Array2Df(const Array2Df &, const Box2i &, int, AtomicProgress)>;
/// Produces a whole channel at the image's new size, from the channel it replaces.
using ChannelResampler = std::function<Array2Df(const Array2Df &, AtomicProgress)>;

/// A point-wise edit, as src/shared/edits.h applies it: an op and its parameters.
/**
    An edit command that maps each pixel independently returns one from point_edit(), so that we apply and preview
    it with the same code. See apply_point_edit() in edit/edit_ops.h.
*/
struct PointEdit
{
    int      op = 0; ///< One of the EDIT_ constants in src/shared/edits.h, or 0 (EDIT_NONE) for no change
    float4   p0{0.f}, p1{0.f};
    float3x3 m0{la::identity}, m1{la::identity};
};

/// An environment map remap, as the image shader previews it: the image read as one mapping and shown as another.
struct EnvmapRemap
{
    int      src = 0, dst = 0;       ///< The EnvMapping of the source and of the result
    int2     size{0};                ///< The result's size
    float3x3 rotation{la::identity}; ///< Maps a direction of the result to one of the source
    int      sampling = 0;           ///< An EnvMapSampling for reading the source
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
    float2 scale{1.f}; ///< The factors bump_normal() applies to the slopes across and down
    int2   borders{0}; ///< The BorderMode across and down
};

/// A gradient over the shown group, as the image shader previews it; see gradient_color() in src/shared/edits.h.
struct GradientEdit
{
    int      type = 0;                 ///< One of the GRADIENT_ constants in src/shared/edits.h
    int      ends = 0;                 ///< GRADIENT_CLAMP, GRADIENT_EXTEND or GRADIENT_EASE
    float2   start{0.f}, end{0.f};     ///< In image coordinates
    float4   from{0.f}, to{0.f};       ///< The colors at the start and at the end, straight and in blend_space
    int      blend_space = 0;          ///< A BlendSpace
    float3x3 LMS_to_RGB{la::identity}; ///< As in BlendTransform
    float    opacity    = 1.f;
    int      alpha_slot = -1; ///< Which of the group's channels is an alpha premultiplying the others, or -1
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
};

/// An irradiance map, as the image shader previews it: see irradiance_envmap() in edit/envmap.h.
struct IrradianceEdit
{
    int  mapping = 0; ///< The EnvMapping of both the image and the result
    int2 size{0};     ///< The result's size
    /// The nine spherical harmonic coefficients, each across the four channels the viewport shows.
    std::array<float4, 9> coefficients{};
    int                   shown = 0; ///< A bit mask of the four slots that show a channel
};

/// The view's zoom and pan, which we save and restore around a preview of a reshaped image.
struct ViewState
{
    float  zoom = 1.f;
    float2 translate{0.f};
};

/// The parts of the application an edit command uses: the image, the subject, and callbacks.
/**
    HDRViewApp::edit_context() fills it in, and the tests fill it in directly. Most edits are free functions of an
    EditContext (see edit/edit_ops.h). The two async edits here use the app's worker thread and progress dialog.
*/
struct EditContext
{
    ImagePtr         image;                          ///< The image being edited; null when there is none.
    EditSubject      subject;                        ///< Which of the image's pixels an edit covers.
    Box2i            roi;                            ///< The selection, in image coordinates; may be empty.
    std::vector<int> target_groups;                  ///< The groups a group edit acts on; see target_groups().
    float4           background{0.f, 0.f, 0.f, 1.f}; ///< The color the viewport draws behind the image.
    ImagePtr        *clipboard = nullptr;            ///< The image last cut or copied, shared by every image.

    /// Insert an image after the one being edited and select it; the string is its partname.
    std::function<void(ImagePtr, std::string)> add_image;

    std::function<void(const Box2i &)> set_selection;         ///< Set the selection, which cropping clears.
    std::function<void()>              draw_subject_selector; ///< Draw the shared "Apply to" controls.

    /// Called after an edit so that the app can rebind its textures and refit the view.
    std::function<void(EditExtent)> edited;

    /// Whether the command's dialog shows a preview in the viewport.
    bool                                   previewing = false;
    std::function<ViewState()>             view;     ///< The view's zoom and pan.
    std::function<void(const ViewState &)> set_view; ///< Set the view's zoom and pan.
    /// Fit and center the view on the given display window, as it would frame an image reshaped to it.
    std::function<void(const Box2i &)> fit_view;

    /// Filter the subject's channels on a worker thread, with a cancelable progress bar, as one undo entry.
    std::function<void(const std::string &name, const ChannelFilter &filter)> modify_channels_async;
    /// As modify_channels_async, but resample every channel to a new size and refit the view according to extent.
    std::function<void(const std::string &name, int2 size, const ChannelResampler &op, EditExtent extent)>
        resample_image_async;
};

/// One undoable edit: what it is called, what it draws, and what it does.
/**
    To add one, we write a subclass and add it in its file's add_*_commands() (edit/commands/). Parameters are
    members, so they persist between openings of the dialog. HDRViewApp::draw_edit_command_dialog() draws the
    "Apply to" controls above draw(), and a footer with Selection only, Preview, Cancel and the confirm button.
*/
class EditCommand
{
public:
    /// The data the action registry, the menu and the command palette use for this command.
    struct Info
    {
        /// The names shown in the menu; the first is also the command's key in the action registry and the tests.
        std::vector<std::string> names;
        std::string              icon;
        ImGuiKeyChord            chord      = ImGuiKey_None;
        bool                     has_dialog = false; ///< Whether the command opens a dialog instead of editing at once.

        std::string confirm = "Apply"; ///< The label of the dialog's confirm button.

        bool draws_subject_selector = true; ///< Whether to show the "Apply to" controls.
        bool fans_out               = true; ///< Whether we run the command once per selected image.
        bool needs_editable         = true; ///< Whether we offer the command only if can_edit() is true.
        /// Whether the command reads EditContext::clipboard, which the app first fills from the system clipboard.
        bool reads_clipboard = false;
        /// Whether a command without has_dialog opens its dialog when asks() returns true.
        bool may_ask = false;
    };

    explicit EditCommand(Info info) : m_info(std::move(info)) {}
    virtual ~EditCommand() = default;

    /// The command's Info, which the constructor sets once.
    const Info &info() const { return m_info; }

    /// Draw the command's parameter controls inside its dialog.
    virtual void draw(EditContext &) {}

    /// Perform the edit, when the user confirms the dialog or at once for a command without one.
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
    /// Adjust the preview for a drag from \p from to \p to, in the previewed image's uv; return whether we did.
    /**
        \p size is the previewed image's size in pixels. We call this only while the dialog shows a preview. If it
        returns false, the drag pans the viewport.
    */
    virtual bool drag_preview(float2 /*from*/, float2 /*to*/, float2 /*size*/) { return false; }
    /// The image's M_to_sRGB after this edit retags it, or none if the edit keeps the tag.
    virtual std::optional<float3x3> M_to_sRGB_after(const EditContext &) const { return std::nullopt; }

    /// Whether the command can run at all, beyond the image accepting edits.
    virtual bool enabled(const EditContext &) const { return true; }
    /// For a command with may_ask, whether to open its dialog this time instead of editing at once.
    virtual bool asks(const EditContext &) const { return false; }

    /// Called when the dialog opens, to read what the command takes from the image.
    virtual void on_open(EditContext &) {}
    /// Called when the dialog closes by confirm or cancel, to clear state tied to the image.
    virtual void on_close(EditContext &) {}

protected:
    /// A subclass constructor may set fields here by name instead of in the Info it passes.
    Info m_info;
};

using EditCommandPtr = std::unique_ptr<EditCommand>;
