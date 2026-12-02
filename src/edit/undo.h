//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "annotations.h"
#include "array2d.h"
#include "box.h"
#include "colorspace.h"
#include "fwd.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct Channel;

/// One reversible change to an Image.
/**
    An entry restores principal data only: the pixels and the windows they sit in. Derived data
    (textures, mip chains, statistics, the layer tree) is flagged for recomputation by whoever applies it.
*/
class UndoEntry
{
public:
    virtual ~UndoEntry() = default;

    virtual void undo(Image &img) = 0;
    virtual void redo(Image &img) = 0;

    /// What the Edit menu shows beside "Undo"/"Redo", e.g. "Invert".
    virtual std::string name() const = 0;

    /// Bytes of pixel data this entry holds, which CommandHistory uses to bound itself.
    virtual size_t memory_usage() const { return 0; }

    /// Whether this entry changes the image's pixels or windows; only an annotation-only entry does not.
    /**
        An annotation-only entry leaves the pixels as the file has them, so it can be undone or redone on an image
        whose pixels cannot be edited.
    */
    virtual bool changes_pixels() const { return true; }
};

using UndoPtr = std::unique_ptr<UndoEntry>;

/// Undo and redo given as lambdas, storing no pixels at all.
/**
    For the edits that re-derive their inverse: a flip, or a quarter turn the other way.
*/
class LambdaUndo : public UndoEntry
{
public:
    LambdaUndo(std::string name, std::function<void(Image &)> undo_fn, std::function<void(Image &)> redo_fn) :
        m_name(std::move(name)), m_undo(std::move(undo_fn)), m_redo(std::move(redo_fn))
    {
    }

    void        undo(Image &img) override { m_undo(img); }
    void        redo(Image &img) override { m_redo(img); }
    std::string name() const override { return m_name; }

private:
    std::string                  m_name;
    std::function<void(Image &)> m_undo, m_redo;
};

/// Rectangles of some channels, saved before an edit overwrote them.
/**
    An edit command saves one rectangle, and a paint stroke saves the tiles it touched. Undo and redo both swap
    the stored pixels with the image's, so only those rectangles are uploaded to the GPU.
*/
class ChannelRectsUndo : public UndoEntry
{
public:
    struct Rect
    {
        Box2i                 box;    ///< In channel-local coordinates
        std::vector<Array2Df> pixels; ///< One per channel, sized to box
    };

    /**
        Snapshot \p bounds of the given channels of \p img.

        \param img      Image to read from; must be in its pre-edit state
        \param channels Indices into Image::channels
        \param bounds   Rectangle in image (not channel-local) coordinates; clipped to the data window
        \param name     Shown beside "Undo"/"Redo"
    */
    ChannelRectsUndo(const Image &img, std::vector<int> channels, const Box2i &bounds, std::string name);

    /**
        \param channels Indices into Image::channels
        \param rects    Pixels to restore, saved before the image was overwritten
        \param name     Shown beside "Undo"/"Redo"
    */
    ChannelRectsUndo(std::vector<int> channels, std::vector<Rect> rects, std::string name) :
        m_name(std::move(name)), m_channels(std::move(channels)), m_rects(std::move(rects))
    {
    }

    void        undo(Image &img) override { swap(img); }
    void        redo(Image &img) override { swap(img); }
    std::string name() const override { return m_name; }
    size_t      memory_usage() const override;

private:
    /// Exchange the stored pixels with the image's, leaving this entry holding what it just replaced.
    void swap(Image &img);

    std::string       m_name;
    std::vector<int>  m_channels;
    std::vector<Rect> m_rects;
};

/// An image's whole channel list and windows, for cropping, resizing, and anything that adds or removes one.
class StructureUndo : public UndoEntry
{
public:
    /// Snapshot the channels, windows and shown groups of \p img, which must be in its pre-edit state.
    StructureUndo(const Image &img, std::string name);
    /// Out of line because Channel is incomplete here and the vector has to destroy them.
    ~StructureUndo() override;

    void        undo(Image &img) override { swap(img); }
    void        redo(Image &img) override { swap(img); }
    std::string name() const override { return m_name; }
    size_t      memory_usage() const override;

private:
    void swap(Image &img);

    std::string          m_name;
    std::vector<Channel> m_channels;
    Box2i                m_data_window, m_display_window;
    int                  m_selected_group, m_reference_group; ///< Indices into the groups m_channels build
};

/// An image's color metadata: what its pixel values mean, apart from the values themselves.
struct ColorMetadata
{
    std::optional<Chromaticities> chromaticities;
    std::optional<float2>         adopted_neutral;
    float3x3                      RGB_to_XYZ, XYZ_to_RGB, to_sRGB;
    float3                        luminance_weights;
    AdaptationMethod              adaptation_method;
    ColorGamut_                   color_space;
    WhitePoint_                   white_point;
    std::string                   color_profile; ///< metadata["color profile"], the panel's "Profile name"

    /// \p img's color metadata as it stands.
    static ColorMetadata of(const Image &img);
    /// Gives \p img this color metadata.
    void apply_to(Image &img) const;

    bool operator==(const ColorMetadata &other) const;
    bool operator!=(const ColorMetadata &other) const { return !(*this == other); }
};

/// The pixels a color conversion rewrote and the color metadata describing them, taken back together.
class ColorMetadataUndo : public UndoEntry
{
public:
    /// As ChannelRectsUndo, and \p img's color metadata alongside.
    ColorMetadataUndo(const Image &img, std::vector<int> channels, const Box2i &bounds, std::string name);

    void        undo(Image &img) override { swap(img); }
    void        redo(Image &img) override { swap(img); }
    std::string name() const override { return m_pixels.name(); }
    size_t      memory_usage() const override { return m_pixels.memory_usage(); }

private:
    void swap(Image &img);

    ChannelRectsUndo m_pixels;
    ColorMetadata   m_metadata;
};

/// Records edits of an image's color metadata alone, as the Colorspace panel makes them, as one undo entry each.
/**
    Call begin() before the panel draws and end() after. An edit spans the frames from the first that changes the
    metadata to the one where no widget is active anymore, so a whole drag, or all the typing in one field, undoes
    at once.
*/
class ColorMetadataEdit
{
public:
    void begin(const Image &img);
    /// \p editing says a widget is still being dragged or typed in, so the edit has not ended.
    void end(Image &img, bool editing);

private:
    const Image                 *m_image = nullptr;
    ColorMetadata                m_frame_start;
    std::optional<ColorMetadata> m_edit_start;
};

/// Builds the entry that reverses an edit, from the image as it was before it; see modify_image().
using UndoFactory = std::function<UndoPtr(const Image &, const std::string &)>;

/// An edit of an image's annotations: the list before and after the edit, and the pixels if it painted any.
/**
    We store the whole list each way because it is small, and so we do not have to match annotations between the
    two. Rasterizing an annotation is the only such edit that also changes pixels.
*/
class AnnotationsUndo : public UndoEntry
{
public:
    AnnotationsUndo(std::string name, std::vector<Annotation> before, std::vector<Annotation> after,
                    UndoPtr pixels = nullptr) :
        m_name(std::move(name)), m_before(std::move(before)), m_after(std::move(after)), m_pixels(std::move(pixels))
    {
    }

    void        undo(Image &img) override;
    void        redo(Image &img) override;
    std::string name() const override { return m_name; }
    size_t      memory_usage() const override;
    bool        changes_pixels() const override { return m_pixels != nullptr; }

private:
    std::string             m_name;
    std::vector<Annotation> m_before, m_after;
    UndoPtr                 m_pixels;
};

/// The undo name for the edit that changed the annotations from \p before to \p after.
std::string describe_annotation_edit(const std::vector<Annotation> &before, const std::vector<Annotation> &after);

/// Index in \p after of the one annotation that differs from \p before, changed or added; else -1.
/**
    After an undo or redo, we select this annotation: one the step restored, or one it returned to its previous
    state.
*/
int changed_annotation(const std::vector<Annotation> &before, const std::vector<Annotation> &after);

/// Record any change to \p img's annotations since the last call as one undo entry; return whether there was one.
/**
    We call this only between edits, so that a drag becomes one entry, not one per frame. The entry takes \p name,
    or describe_annotation_edit() of the change when \p name is empty. The first call on an image only stores its
    current annotations.
*/
bool record_annotation_edit(Image &img, const std::string &name = "");

/// Saves the whole channel list and the windows, for the edits that reshape the image.
UndoPtr structure_undo(const Image &img, const std::string &name);

/// An edit that re-derives its inverse: \p backward must undo \p forward, as a flip or a quarter turn does.
UndoFactory reversible(std::function<void(Image &)> forward, std::function<void(Image &)> backward);

/// An image's undo history: the entries applied so far, a cursor into them, and a bound on total bytes.
class CommandHistory
{
public:
    /// \param already_modified True for an image that differs from its file before any edit
    explicit CommandHistory(bool already_modified = false) : m_saved_state(already_modified ? -1 : 0) {}

    /// Whether the pixels differ from the file's; annotation-only entries do not count, as files lack annotations.
    bool is_modified() const;
    void mark_saved() { m_saved_state = m_current_state; }

    int  size() const { return int(m_entries.size()); }
    bool has_undo() const { return m_current_state > 0; }
    bool has_redo() const { return m_current_state < size(); }

    /// Name of the entry "Undo" would apply, or "" if there is none.
    std::string undo_name() const { return has_undo() ? m_entries[size_t(m_current_state - 1)]->name() : ""; }
    /// Whether the entry that "Undo" or "Redo" would apply changes pixels; false if there is none.
    bool undo_changes_pixels() const { return has_undo() && m_entries[size_t(m_current_state - 1)]->changes_pixels(); }
    bool redo_changes_pixels() const { return has_redo() && m_entries[size_t(m_current_state)]->changes_pixels(); }
    /// Name of the entry "Redo" would apply, or "" if there is none.
    std::string redo_name() const { return has_redo() ? m_entries[size_t(m_current_state)]->name() : ""; }

    //
    // What the History panel reads. The cursor sits between entries: a state is an index into [0, size()],
    // an entry an index into [0, size()), and state k is the image after entries 0 through k-1.
    //
    int         current_state() const { return m_current_state; }
    int         saved_state() const { return m_saved_state; }
    std::string entry_name(int i) const { return m_entries[size_t(i)]->name(); }
    size_t      entry_memory_usage(int i) const { return m_entries[size_t(i)]->memory_usage(); }

    /// Record \p entry as the newest change, discarding anything that had been undone.
    void add(UndoPtr entry);

    /// Step back one entry, applying it to \p img. False if there was nothing to undo.
    bool undo(Image &img);
    /// Step forward one entry, applying it to \p img. False if there was nothing to redo.
    bool redo(Image &img);

    /// Total bytes held by the entries.
    size_t memory_usage() const;

    /// Largest total the entries may occupy before the oldest are dropped; generous, since dropping one is silent.
    static constexpr size_t k_max_memory = size_t(1) << 30; // 1 GiB

private:
    /// Drop the oldest entries until the total fits in k_max_memory.
    void trim();

    std::vector<UndoPtr> m_entries;

    // it is best to think of this state as pointing in between the entries in the m_entries vector
    // it can range from [0,size()]
    // m_current_state == 0 indicates that there is nothing to undo
    // m_current_state == size() indicates that there is nothing to redo
    int m_current_state = 0;
    // where the image last agreed with what is on disk; -1 once that point can no longer be reached
    int m_saved_state = 0;
};
