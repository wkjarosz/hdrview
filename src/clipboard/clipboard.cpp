//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "clipboard/clipboard.h"
#include "clipboard/platform.h"

#include <imgui.h>

#include <string_view>
#include <utility>
#include <vector>

using namespace std;
namespace platform = clipboard_platform;

namespace
{

/// One of the encodings set_clipboard_files() last wrote, to recognize it when it is read back.
/**
    We store only its bytes: two encodings of one image never share them, so the format a read reports does not
    matter, and we also recognize an application offering the same encoding under another name.
*/
struct OwnFile
{
    size_t size = 0;
    size_t hash = 0;
};
vector<OwnFile> s_own;

size_t hash_bytes(const string &bytes) { return std::hash<string_view>{}(string_view{bytes}); }

bool                  s_use_private = false;
vector<ClipboardFile> s_private;

bool s_holds_image = false; ///< See clipboard_holds_image(), for a clipboard we can query

/// The file among \p files that a read selects: the widest range first, then any other.
optional<ClipboardFile> preferred_file(const vector<ClipboardFile> &files)
{
    for (const char *type : {"image/tiff", "image/png", "image/x-exr", "image/exr"})
        for (const auto &f : files)
            if (f.type == type && !f.bytes.empty())
                return f;
    for (const auto &f : files)
        if (!f.bytes.empty())
            return f;
    return nullopt;
}

} // namespace

vector<ClipboardFile> &use_private_clipboard()
{
    s_use_private = true;
    return s_private;
}

bool set_clipboard_files(const vector<ClipboardFile> &files)
{
    if (s_use_private)
        s_private = files;
    else if (!platform::write(files))
        return false;

    s_own.clear();
    for (const auto &f : files) s_own.push_back({f.bytes.size(), hash_bytes(f.bytes)});
    s_holds_image = true;
    return true;
}

void read_clipboard_image(function<void(ClipboardRead)> done)
{
    if (s_use_private)
        return done({preferred_file(s_private)});

    platform::read(
        [done = std::move(done)](ClipboardRead read)
        {
            if (platform::can_ask() && !read.failed)
                s_holds_image = read.file.has_value();
            done(std::move(read));
        });
}

bool is_own_clipboard_file(const ClipboardFile &file)
{
    if (!s_use_private)
        if (const auto own = platform::own_copy(file))
            return *own;
    for (const auto &own : s_own)
        if (file.bytes.size() == own.size && hash_bytes(file.bytes) == own.hash)
            return true;
    return false;
}

ClipboardEncodings clipboard_encodings()
{
    // the private clipboard represents one that carries every file that keeps the values, which a bitmap does not
    if (!s_use_private)
        return platform::encodings();
    ClipboardEncodings every;
    every.exr = every.tiff = every.png_pq = true;
    return every;
}

bool clipboard_holds_image()
{
    if (s_use_private)
        return preferred_file(s_private).has_value();
    // a clipboard we cannot query without reading may hold one
    return !platform::can_ask() || s_holds_image;
}

bool watch_clipboard()
{
    static bool s_started = false;
    if (!std::exchange(s_started, true))
        platform::start();

    // away from the start, so that we query on the first frame with the focus
    static bool s_away = true;
    if (ImGui::GetIO().AppFocusLost)
        s_away = true;
    if (!s_away || s_use_private || !platform::can_ask())
        return false;

    // Dear ImGui's GLFW backend has no focus query on Wayland or the web, so there we rely on the focus events
    const auto &io = ImGui::GetPlatformIO();
    if (io.Platform_GetWindowFocus && !io.Platform_GetWindowFocus(ImGui::GetMainViewport()))
        return false;
    s_away        = false;
    s_holds_image = platform::holds_image();
    return !s_holds_image;
}
