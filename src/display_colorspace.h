//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "colorspace.h"
#include "fwd.h"

#include <optional>

/**
    The color space in which HDRView encodes its final frame for the display.

    HDRView renders everything in extended sRGB (sRGB encoding over an unbounded signed range, with 1.0 at the
    display's SDR reference white), which Metal's EDR path displays directly. On Windows and Linux the colorpass
    (app-colorpass.cpp) converts it to the encoding this struct describes.

    This struct uses HDRView's own color types; the wp_color_manager_v1 protocol integers GLFW reports appear only
    inside query_display_colorspace().
*/
struct DisplayColorSpace
{
    /// The transfer function of the display's encoding.
    TransferFunction tf{TransferFunction::Gamma, 2.2f};
    /// The primaries the frame is encoded in; HDRView renders in Rec.709 and converts when these differ.
    Chromaticities chroma = gamut_chromaticities(ColorGamut_sRGB_BT709);
    /// The panel's own primaries, where the platform reports them.
    /** Unlike `chroma`, these are the colors the screen can show after the OS converts the frame for it. We read
        them from the screen's color profile on macOS and from its EDID on Windows. */
    std::optional<Chromaticities> panel;
    /// The display's configured SDR reference white, in nits.
    /** scRGB fixes this at 80, but Windows's "SDR content brightness" slider and Wayland compositors'
        reference luminance usually set it higher. */
    float sdr_white_nits = 80.f;
    /// The display's reported luminance limits, in nits.
    /** 0 means "unknown", not "no limit", so we clamp to max_nits only when it is positive. */
    float min_nits = 0.f, max_nits = 0.f;

    /// The reference white of `tf` itself, in nits, for the transfer functions defined relative to one.
    /** Absolute transfer functions (PQ) return 0: they map nits directly to code values. */
    float transfer_white_nits() const;

    /// True when the display's encoding differs from extended sRGB, so the colorpass must run.
    /** False for the plain-SDR combination {gamma 2.2, sRGB, 80 nits}. */
    bool needs_color_management() const;

    bool operator==(const DisplayColorSpace &o) const;
    bool operator!=(const DisplayColorSpace &o) const { return !(*this == o); }

    /// Human-readable summary for logs and the About dialog, e.g. "PQ / BT.2020, 203 nits SDR white".
    std::string name() const;
};

/**
    Query GLFW for the color space of the window's display.

    The query is window-scoped, so the real window must exist: call it no earlier than
    PostInit_AddPlatformBackendCallbacks. On any platform or GLFW build without HDR support, this returns the
    plain-SDR default, under which the colorpass does nothing.

    `window` is a GLFWwindow*, passed as void* so that this header does not include GLFW.
*/
DisplayColorSpace query_display_colorspace(void *window);

/// The primaries of the colors a frame drawn for a display can show, and whether they are the panel's own.
struct DisplayGamut
{
    Chromaticities chroma;
    bool           panel = false; ///< true for the panel's own primaries, false for the frame's encoding's
};

/// The gamut a frame drawn for \p display can show.
/**
    This is the panel's own primaries when the platform reports a plausible triangle for them and the frame can
    exceed its encoding's [0, 1] (\p float_buffer: macOS EDR, or scRGB), so that the OS converts colors outside the
    encoding for the panel. Otherwise colors clip to the encoding's primaries, regardless of the panel.
*/
DisplayGamut display_gamut(const DisplayColorSpace &display, bool float_buffer);

/// The dither step sizes in the image shader and in the colorpass, where 0 means no dithering.
struct DisplayDither
{ float image_shader = 0.f, colorpass = 0.f; };

/// Where we dither a frame drawn for \p display, and the step size of the code values there.
/**
    We dither PQ and HLG after the colorpass encodes them (it runs when \p color_managed), by one step of the 10
    bits such displays accept, since the image shader's extended sRGB is a different encoding. We dither everything
    else in the image shader: by a 10-bit step into a floating-point framebuffer (\p float_buffer: macOS EDR, or
    scRGB), which is more precise than any panel, and by an 8-bit step into a fixed-point one.
*/
DisplayDither display_dither(const DisplayColorSpace &display, bool color_managed, bool float_buffer);

#if defined(__APPLE__)
/**
    The headroom of the window's screen, as a multiple of SDR reference white (`NSScreen`'s
    `maximumExtendedDynamicRangeColorComponentValue`). GLFW's Cocoa luminance getters are stubs, so we query
    this separately from query_display_colorspace().

    The headroom changes with the brightness slider without a notification, so we query it every frame, at the
    cost of a few Objective-C message sends. This returns 1 for a display without headroom, and 0 if the window is
    on no screen.

    `window` is a GLFWwindow*, passed as void* for the same reason as above.
*/
float cocoa_display_headroom(void *window);

/// The primaries of the window's screen, read from its color profile; nullopt if they cannot be read.
/**
    We read the profile only when the screen's color space changes, so this is cheap to call every frame.
    `window` is a GLFWwindow*, passed as void* for the same reason as above.
*/
std::optional<Chromaticities> cocoa_display_primaries(void *window);
#endif

#if defined(_WIN32)
/// What DXGI reports about the display the window is on.
struct Win32Display
{
    float                         max_nits = 0.f; ///< peak luminance, in nits; 0 when unknown
    std::optional<Chromaticities> primaries;      ///< the panel's primaries, from its EDID
};

/**
    Ask DXGI for the peak luminance and primaries of the display the window is on.

    The GLFW fork's Win32 max-luminance getter returns a flag: 80 nits for "not HDR", 0 for "HDR, peak
    unknown". `IDXGIOutput6::GetDesc1` reports the real value, which query_display_colorspace() takes from here.

    Both stay unknown when no DXGI output matches, or when Windows is too old for IDXGIOutput6. Enumerating
    adapters is too slow for every frame, so the caller calls this only a few times a second.

    `window` is a GLFWwindow*, passed as void* for the same reason as above.
*/
Win32Display win32_display(void *window);
#endif
