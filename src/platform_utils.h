#pragma once

#include <functional>
#include <string>

bool        host_is_apple();
bool        host_is_safari();
const char *file_manager_name();
const char *reveal_in_file_manager_text();
void        show_in_file_manager(const char *filename);

/** \name Pinches on a trackpad, which GLFW does not report
    We read them on macOS and in the browser. A touch screen's pinches come from ImGuiTouch instead.
*/
///@{
#if defined(__APPLE__) || defined(__EMSCRIPTEN__)
constexpr bool k_reads_trackpad_pinch = true;
/// Listen for pinches, and pass each one to add_trackpad_pinch(); call once, after the window exists.
void install_trackpad_pinch();
#else
constexpr bool k_reads_trackpad_pinch = false;
#endif
/// Record that the fingers spread by the factor \p scale; main thread only.
void add_trackpad_pinch(float scale);
/// The factor by which the fingers have spread since the last call, or 1.
float take_trackpad_pinch();
///@}

/// What init_file_dialogs() returned, and always an empty string in the web build, which has no native dialogs.
const std::string &file_dialog_problem();

/// Why the native folder dialogs cannot open when the file dialogs can, or an empty string when they can too.
const std::string &folder_dialog_problem();

#if !defined(__EMSCRIPTEN__)
#include <vector>

/// Sets up the native file dialogs after GLFW, and returns why they cannot open, or an empty string when they can.
/**
    With NFDe's portal backend, which HDRView builds on Linux, the dialogs require an xdg-desktop-portal with a file
    chooser. We check for one here, since on a desktop without one the user would otherwise see only a failed dialog
    when opening or saving.
*/
const std::string &init_file_dialogs();

/// Undoes init_file_dialogs(), if it got as far as setting the dialogs up.
void quit_file_dialogs();

/// A choice of file type in a native dialog: its name, and its comma-separated extensions without dots ("png,jpg").
struct FileFilter
{ std::string name, extensions; };

/// The files a native open dialog over \p glfw_window returns, none if it was canceled or failed.
/**
    The dialog offers \p filters, with the first selected initially, and allows selecting several when \p multiple.
*/
std::vector<std::string> open_file_paths(const char *title, const std::vector<FileFilter> &filters, bool multiple,
                                         void *glfw_window);

/// The file a native save dialog over \p glfw_window returns, or an empty string if it was canceled or failed.
std::string save_file_path(const char *title, const std::string &default_name, const std::vector<FileFilter> &filters,
                           void *glfw_window);

/// The folder a native folder dialog over \p glfw_window returns, or an empty string if it was canceled or failed.
std::string folder_path(const char *title, void *glfw_window);
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>

/// Persist the settings file at \p path in the browser's storage, saving it with \p save_app_settings on page hide.
/**
    A web page's files exist only in memory until it closes, and the page never exits, which is when a native build
    saves. This function therefore restores the file from the browser's storage before Hello ImGui reads it.
    Whenever the page is hidden, the last event a browser reliably reports, it saves what Hello ImGui saves on exit,
    calls \p save_app_settings, and copies the file back to storage. We use localStorage, which is synchronous, so
    the save completes before the page closes. Each folder of a site has its own copy, so a site's development and
    release builds do not share one.
*/
void keep_settings_in_browser(const std::string &path, std::function<void()> save_app_settings);

/// Ask the browser to confirm before it navigates away while images are loaded.
/**
    The web build stores everything in memory, so leaving the page discards it. The GLFW port consumes most keys
    that would leave the page, but the browser-reserved ones (Ctrl/Cmd+W everywhere, Cmd+R in Safari) never reach
    the page, so only the browser can prompt.
*/
void install_navigation_guard();

extern "C"
{
    EMSCRIPTEN_KEEPALIVE int hdrview_loadfile(const char *filename, const char *buffer, size_t buffer_size,
                                              bool should_select);
} // extern "C"

#endif
