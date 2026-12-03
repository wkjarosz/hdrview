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
    An entry restores only the pixels and the windows. The caller marks derived data (textures, mip chains,
    statistics, the layer tree) for recomputation.
*/
class UndoEntry
{
public:
    virtual ~UndoEntry() = default;

    virtual void undo(Image &img) = 0;
    virtual void redo(Image &img) = 0;

    /// What the Edit menu shows beside "Undo"/"Redo", e.g. "Invert".
    virtual std::string name() const = 0;

    /// The bytes of pixel data this entry stores, whose total CommandHistory limits.
    virtual size_t memory_usage() const { return 0; }

    /// Whether this entry changes the image's pixels or windows, which only an annotation-only entry does not.
    /**
        We can undo and redo an annotation-only entry even on an image whose pixels cannot be edited.
    */
    virtual bool changes_pixels() const { return true; }
};

using UndoPtr = std::unique_ptr<UndoEntry>;

/// An entry whose undo and redo are functions, for an edit whose inverse we can compute, such as a flip.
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
    An edit command saves one rectangle, and a paint stroke saves the tiles it painted. Undo and redo both swap the
    stored pixels with the image's, and upload only those rectangles to the GPU.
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
    /// Swap the stored pixels with the image's, so that the entry then stores the pixels it replaced.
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
    /// Defined in undo.cpp, where Channel is a complete type, as the vector's destructor requires.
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
    int                  m_selected_group, m_reference_group; ///< Indices into the groups built from m_channels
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

    /// The color metadata of \p img.
    static ColorMetadata of(const Image &img);
    /// Set \p img's color metadata to this.
    void apply_to(Image &img) const;

    bool operator==(const ColorMetadata &other) const;
    bool operator!=(const ColorMetadata &other) const { return !(*this == other); }
};

/// An entry that restores the pixels a color conversion rewrote, together with the color metadata.
class ColorMetadataUndo : public UndoEntry
{
public:
    /// Save \p bounds of \p channels, as ChannelRectsUndo does, and \p img's color metadata.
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

/// Records each edit that the Colorspace panel makes to an image's color metadata as one undo entry.
/**
    Call begin() before the panel draws and end() after it. An edit lasts from the first frame that changes the
    metadata until no widget is active, so that one undo reverts a whole drag, or all the typing in one field.
*/
class ColorMetadataEdit
{
public:
    void begin(const Image &img);
    /// End the frame; \p editing is whether a widget is still being dragged or typed in, which continues the edit.
    void end(Image &img, bool editing);

private:
    const Image                 *m_image = nullptr;
    ColorMetadata                m_frame_start;
    std::optional<ColorMetadata> m_edit_start;
};

/// A function that builds the entry reversing an edit, from the image before the edit; see modify_image().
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

/// Index in \p after of the one annotation that differs from \p before, changed or added; else -1.
/**
    After an undo or redo, we select this annotation: one the step restored, or one it returned to its previous
    state.
*/
int changed_annotation(const std::vector<Annotation> &before, const std::vector<Annotation> &after);

/// Record any change to \p img's annotations since the last call as one undo entry; return whether there was one.
/**
    We call this only between edits, so that a drag becomes one entry, not one per frame. The entry takes \p name,
    or a name that describes the change when \p name is empty. The first call on an image only stores its
    current annotations.
*/
bool record_annotation_edit(Image &img, const std::string &name = "");

/// An entry that saves the whole channel list and the windows, for the edits that reshape the image.
UndoPtr structure_undo(const Image &img, const std::string &name);

/// An edit that re-derives its inverse: \p backward must undo \p forward, as a flip or a quarter turn does.
UndoFactory reversible(std::function<void(Image &)> forward, std::function<void(Image &)> backward);

/// An image's undo history: the entries applied so far, a cursor into them, and a bound on total bytes.
class CommandHistory
{
public:
    /// \param already_modified True for an image that differs from its file before any edit
    explicit CommandHistory(bool already_modified = false) : m_saved_state(already_modified ? -1 : 0) {}

    /// Whether the pixels differ from the file's; annotation-only entries do not count, since files lack annotations.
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
    // For the History panel. A state is an index into [0, size()], and an entry is an index into [0, size()).
    // State k is the image after entries 0 through k-1.
    //
    int         current_state() const { return m_current_state; }
    int         saved_state() const { return m_saved_state; }
    std::string entry_name(int i) const { return m_entries[size_t(i)]->name(); }
    size_t      entry_memory_usage(int i) const { return m_entries[size_t(i)]->memory_usage(); }

    /// Record \p entry as the newest change, discarding anything that had been undone.
    void add(UndoPtr entry);

    /// Undo one entry on \p img; return false if there was nothing to undo.
    bool undo(Image &img);
    /// Redo one entry on \p img; return false if there was nothing to redo.
    bool redo(Image &img);

    /// The total bytes the entries store.
    size_t memory_usage() const;

    /// The most memory the entries may use before we drop the oldest; generous, since the user is not told of a drop.
    static constexpr size_t k_max_memory = size_t(1) << 30; // 1 GiB

private:
    /// Drop the oldest entries until the total fits in k_max_memory.
    void trim();

    std::vector<UndoPtr> m_entries;

    int m_current_state = 0; ///< The number of entries applied, in [0, size()]
    int m_saved_state   = 0; ///< The state that matches the file on disk, or -1 if no reachable state does
};
