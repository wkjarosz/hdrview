//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

// These come before every other include, since spdlog and GLFW both include <windows.h>, and the first inclusion
// determines these settings. NOMINMAX stops windows.h from defining min/max macros that conflict with std::min.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <dxgi1_6.h>
#include <windows.h>

#include "display_colorspace.h"

#include <spdlog/spdlog.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

namespace
{

/// Release and null a COM pointer, so that the single exit path releases whatever the loop below acquired.
template <typename T>
void release(T *&p)
{
    if (p)
        p->Release();
    p = nullptr;
}

} // namespace

Win32Display win32_display(void *window)
{
    HWND hwnd = window ? glfwGetWin32Window((GLFWwindow *)window) : nullptr;
    if (!hwnd)
        return {};

    // which monitor the window is mostly on; DXGI identifies its outputs by the same HMONITOR
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor)
        return {};

    // A bare factory suffices to enumerate adapters and outputs, and DXGI does not require CoInitialize. We create
    // one per call because a cached factory becomes stale (IDXGIFactory1::IsCurrent) on any display change.
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory)))
        return {};

    bool              matched = false;
    DXGI_OUTPUT_DESC1 found{};

    for (UINT a = 0; !matched; ++a)
    {
        IDXGIAdapter1 *adapter = nullptr;
        if (factory->EnumAdapters1(a, &adapter) != S_OK)
            break;

        for (UINT o = 0; !matched; ++o)
        {
            IDXGIOutput *output = nullptr;
            if (adapter->EnumOutputs(o, &output) != S_OK)
                break;

            // GetDesc1 and its luminance fields require IDXGIOutput6, from Windows 10 1703; on older versions the
            // QueryInterface fails and the peak stays unknown
            IDXGIOutput6     *output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void **)&output6)) &&
                SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor)
            {
                matched = true;
                found   = desc;
            }

            release(output6);
            release(output);
        }

        release(adapter);
    }

    release(factory);

    if (!matched)
        return {};

    // we log only when the values change, since this runs several times a second
    static DXGI_OUTPUT_DESC1 last{};
    if (found.Monitor != last.Monitor || found.MaxLuminance != last.MaxLuminance ||
        found.MaxFullFrameLuminance != last.MaxFullFrameLuminance || found.MinLuminance != last.MinLuminance)
    {
        last = found;
        spdlog::info("Display reports {:g} nits peak luminance ({:g} nits full-frame, {:g} nits black).",
                     found.MaxLuminance, found.MaxFullFrameLuminance, found.MinLuminance);
    }

    // MaxLuminance is the small-area peak, and MaxFullFrameLuminance the level the panel sustains across the whole
    // screen; on OLED panels they differ severalfold. Wayland compositors and macOS's EDR headroom report the peak.
    // Both values come from the EDID, which displays often overstate.
    Win32Display display;
    display.max_nits = (float)found.MaxLuminance;
    // also from EDID, and left at zero by some displays; display_gamut() ignores primaries that span no triangle
    display.primaries = Chromaticities{{found.RedPrimary[0], found.RedPrimary[1]},
                                       {found.GreenPrimary[0], found.GreenPrimary[1]},
                                       {found.BluePrimary[0], found.BluePrimary[1]},
                                       {found.WhitePoint[0], found.WhitePoint[1]}};
    return display;
}
