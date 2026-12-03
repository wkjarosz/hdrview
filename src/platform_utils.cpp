#include "platform_utils.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__)
// nfd_glfw3.h gets the native window through glfw3native.h, which includes each window system's headers and their
// macros, so we include it only in this file
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#else
#define GLFW_EXPOSE_NATIVE_X11
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <nfd.hpp>
#include <nfd_glfw3.h>
#if defined(NFD_PORTAL)
#include <dbus/dbus.h>
#endif
#endif

#ifdef __EMSCRIPTEN__
#include "app.h"
#include "imgui.h"

#include <emscripten/html5.h>
#include <hello_imgui/internal/hello_imgui_ini_settings.h>

EM_JS(bool, isSafari, (), {
    var is_safari = /^((?!chrome|android).)*safari/i.test(navigator.userAgent);
    return is_safari;
});
EM_JS(bool, isAppleDevice, (), {
    const ua = navigator.userAgent;
    return (ua.includes("Macintosh") || ua.includes("iPad") || ua.includes("iPhone") || ua.includes("iPod"));
});

#endif

bool host_is_apple()
{
#if defined(__EMSCRIPTEN__)
    return isAppleDevice();
#elif defined(__APPLE__)
    return true;
#else
    return false;
#endif
}
bool host_is_safari()
{
#if defined(__EMSCRIPTEN__)
    return isSafari();
#else
    return false;
#endif
}

const char *file_manager_name()
{
#if defined(_WIN32)
    return "Windows Explorer";
#elif defined(__APPLE__)
    return "Finder";
#elif defined(__linux__)
    return "File Manager";
#else
    return "Unknown";
#endif
}

const char *reveal_in_file_manager_text()
{
#if defined(_WIN32)
    return "Reveal in Windows Explorer";
#elif defined(__APPLE__)
    return "Reveal in Finder";
#elif defined(__linux__)
    return "Reveal in File Manager";
#else
    return "Reveal in unknown File Manager";
#endif
}

void show_in_file_manager(const char *filename)
{
#if defined(_WIN32)
    // Use explorer.exe to select the file
    std::string command = "explorer /select,\"" + std::string(filename) + "\"";
    if (int e = system(command.c_str()); e != 0)
        spdlog::warn("Failed to launch file manager with command: {}. Exit code {}", command, e);
#elif defined(__APPLE__)
    // Use open command with -R to reveal the file in Finder
    std::string command = "open -R \"" + std::string(filename) + "\"";
    if (int e = system(command.c_str()); e != 0)
        spdlog::warn("Failed to launch file manager with command: {}. Exit code {}", command, e);
#elif defined(__linux__)
    // Try to use xdg-open to open the containing folder
    std::string filepath(filename);
    size_t      last_slash = filepath.find_last_of("/\\");
    std::string folder     = (last_slash != std::string::npos) ? filepath.substr(0, last_slash) : ".";
    std::string command    = "xdg-open \"" + folder + "\"";
    if (int e = system(command.c_str()); e != 0)
        spdlog::warn("Failed to launch file manager with command: {}. Exit code {}", command, e);
#else
    // Unsupported platform
#endif
}

static std::string s_file_dialog_problem, s_folder_dialog_problem;

const std::string &file_dialog_problem() { return s_file_dialog_problem; }

const std::string &folder_dialog_problem() { return s_folder_dialog_problem; }

#if !defined(__EMSCRIPTEN__)
static bool s_file_dialogs_initialized = false;

/// Sets up the native file dialogs, and returns why they cannot open, or an empty string when they can.
static std::string set_up_file_dialogs()
{
    if (NFD::Init() != NFD_OKAY)
        return NFD::GetError();
    s_file_dialogs_initialized = true;
    // under Wayland, NFDe locates HDRView's window through GLFW's display connection
    NFD_SetDisplayPropertiesFromGLFW();
#if defined(NFD_PORTAL)
    // xdg-desktop-portal provides the dialogs, and exports its FileChooser interface only when a backend implements
    // one (xdg-desktop-portal-wlr does not). We therefore query that interface's version; from version 3 on (portal
    // 1.7.1), it also selects folders. We use a private connection, separate from the one the dialogs share. A
    // system NFDe built on GTK requires no portal.
    DBusError error;
    dbus_error_init(&error);
    std::string problem;
    if (DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, &error))
    {
        DBusMessage *call =
            dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                         "org.freedesktop.DBus.Properties", "Get");
        const char *iface  = "org.freedesktop.portal.FileChooser";
        const char *member = "version";
        dbus_message_append_args(call, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &member, DBUS_TYPE_INVALID);
        // long enough for the portal and its backend to be started on demand
        if (DBusMessage *reply = dbus_connection_send_with_reply_and_block(bus, call, 5000, &error))
        {
            // the property comes back as a variant holding a uint32
            dbus_uint32_t   version = 0;
            DBusMessageIter iter, value;
            if (dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT)
            {
                dbus_message_iter_recurse(&iter, &value);
                if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_UINT32)
                    dbus_message_iter_get_basic(&value, &version);
            }
            if (version < 3)
                s_folder_dialog_problem =
                    fmt::format("the xdg-desktop-portal file chooser is version {}, and picking a folder needs version "
                                "3, from xdg-desktop-portal 1.7.1",
                                version);
            dbus_message_unref(reply);
        }
        else
            problem = fmt::format("xdg-desktop-portal offers no file chooser ({}); install xdg-desktop-portal with a "
                                  "backend that provides one, such as xdg-desktop-portal-gnome, -kde or -gtk",
                                  error.message);
        dbus_message_unref(call);
        dbus_connection_close(bus);
        dbus_connection_unref(bus);
    }
    else
        problem = fmt::format("there is no D-Bus session bus to reach xdg-desktop-portal through ({})", error.message);
    dbus_error_free(&error);
    return problem;
#else
    return "";
#endif
}

const std::string &init_file_dialogs()
{
    s_file_dialog_problem = set_up_file_dialogs();
    return s_file_dialog_problem;
}

void quit_file_dialogs()
{
    if (s_file_dialogs_initialized)
        NFD::Quit();
    s_file_dialogs_initialized = false;
}

/// The handle that makes a native file dialog a child of the GLFW window \p glfw_window.
static nfdwindowhandle_t file_dialog_parent(void *glfw_window)
{
    // if this fails, the empty handle opens the dialog without a parent
    nfdwindowhandle_t parent{};
    NFD_GetNativeWindowFromGLFWWindow(static_cast<GLFWwindow *>(glfw_window), &parent);
    return parent;
}

/// Whether a native file dialog returned a choice, logging the error if it failed rather than being canceled.
static bool chosen(nfdresult_t result, const char *title)
{
    if (result == NFD_ERROR)
        spdlog::error("The '{}' dialog failed: {}.", title, NFD::GetError());
    return result == NFD_OKAY;
}

/// NFDe's view of \p filters, which must outlive it.
static std::vector<nfdu8filteritem_t> nfd_filters(const std::vector<FileFilter> &filters)
{
    std::vector<nfdu8filteritem_t> items;
    for (const auto &f : filters) items.push_back({f.name.c_str(), f.extensions.c_str()});
    return items;
}

std::vector<std::string> open_file_paths(const char *title, const std::vector<FileFilter> &filters, bool multiple,
                                         void *glfw_window)
{
    const auto               items     = nfd_filters(filters);
    const auto               n_filters = nfdfiltersize_t(items.size());
    const nfdwindowhandle_t  parent    = file_dialog_parent(glfw_window);
    std::vector<std::string> paths;
    if (multiple)
    {
        const nfdpathset_t *set = nullptr;
        if (!chosen(NFD::OpenDialogMultiple(set, items.data(), n_filters, nullptr, parent, title), title))
            return paths;
        NFD::UniquePathSet owned{set};
        nfdpathsetsize_t   count = 0;
        NFD::PathSet::Count(owned, count);
        for (nfdpathsetsize_t i = 0; i < count; ++i)
            if (NFD::UniquePathSetPathU8 path; NFD::PathSet::GetPath(owned, i, path) == NFD_OKAY)
                paths.emplace_back(path.get());
    }
    else
    {
        nfdu8char_t *path = nullptr;
        if (!chosen(NFD::OpenDialog(path, items.data(), n_filters, nullptr, parent, title), title))
            return paths;
        NFD::UniquePathU8 owned{path};
        paths.emplace_back(owned.get());
    }
    return paths;
}

std::string save_file_path(const char *title, const std::string &default_name, const std::vector<FileFilter> &filters,
                           void *glfw_window)
{
    const auto   items = nfd_filters(filters);
    nfdu8char_t *path  = nullptr;
    if (!chosen(NFD::SaveDialog(path, items.data(), nfdfiltersize_t(items.size()), nullptr, default_name.c_str(),
                                file_dialog_parent(glfw_window), title),
                title))
        return "";
    NFD::UniquePathU8 owned{path};
    return owned.get();
}

std::string folder_path(const char *title, void *glfw_window)
{
    nfdu8char_t *path = nullptr;
    if (!chosen(NFD::PickFolder(path, nullptr, file_dialog_parent(glfw_window), title), title))
        return "";
    NFD::UniquePathU8 owned{path};
    return owned.get();
}
#endif

#if defined(__EMSCRIPTEN__)
//------------------------------------------------------------------------------
//  Javascript interface functions
//
/// Two-finger pan and pinch-to-zoom, read directly from the browser's touch events.
/**
    GLFW has no gesture API, and the Emscripten port hello_imgui uses tracks a single touch point,
    synthesizing mouse events from it and discarding the others. We register beside the port's own listeners,
    which leaves that synthesis intact, so one finger still pans through the ordinary mouse path.

    We reduce the gesture to the change in the first two fingers' separation and midpoint, per event rather
    than per frame, since several touchmove events can arrive between two frames.
*/
static EM_BOOL on_touch(int event_type, const EmscriptenTouchEvent *event, void *)
{
    // the first two fingers define the gesture; we ignore a third
    static float  previous_distance = 0.f;
    static float2 previous_midpoint{0.f};

    const bool ending = event_type == EMSCRIPTEN_EVENT_TOUCHEND || event_type == EMSCRIPTEN_EVENT_TOUCHCANCEL;

    // touches[] lists the fingers that just lifted along with those still down, so we skip the ended ones to
    // find the fingers still touching, the first two included
    int down[2]      = {0, 0};
    int touches_down = 0;
    for (int i = 0; i < event->numTouches; ++i)
    {
        if (ending && event->touches[i].isChanged)
            continue;
        if (touches_down < 2)
            down[touches_down] = i;
        ++touches_down;
    }

    const bool pinching = touches_down >= 2;

    float  scale = 1.f;
    float2 from{0.f}, to{0.f};
    if (pinching)
    {
        const float2 a{(float)event->touches[down[0]].targetX, (float)event->touches[down[0]].targetY};
        const float2 b{(float)event->touches[down[1]].targetX, (float)event->touches[down[1]].targetY};
        const float  distance = length(b - a);
        const float2 midpoint = 0.5f * (a + b);

        // the first event of a pinch only sets the baseline for later events
        if (previous_distance > 0.f && distance > 0.f)
        {
            scale = distance / previous_distance;
            from  = previous_midpoint;
            to    = midpoint;
        }
        previous_distance = distance;
        previous_midpoint = midpoint;
    }
    else
        previous_distance = 0.f;

    hdrview()->touch_gesture(touches_down, scale, from, to);

    // we consume the event only while pinching, so a single finger still reaches the port's mouse synthesis
    return pinching ? EM_TRUE : EM_FALSE;
}

void install_touch_handlers()
{
    // the canvas hello_imgui draws into (id="canvas" in shell.emscripten.html); EMSCRIPTEN_EVENT_TARGET_WINDOW
    // would also receive touches that begin on the surrounding page
    const char *canvas = "#canvas";
    emscripten_set_touchstart_callback(canvas, nullptr, EM_FALSE, on_touch);
    emscripten_set_touchmove_callback(canvas, nullptr, EM_FALSE, on_touch);
    emscripten_set_touchend_callback(canvas, nullptr, EM_FALSE, on_touch);
    emscripten_set_touchcancel_callback(canvas, nullptr, EM_FALSE, on_touch);
}

// a non-empty return makes the browser prompt for confirmation, in its own wording rather than this text
static const char *on_before_unload(int, const void *, void *)
{
    return hdrview()->num_images() > 0 ? "Images are open and are not saved anywhere." : nullptr;
}

void install_navigation_guard() { emscripten_set_beforeunload_callback(nullptr, on_before_unload); }

// localStorage throws where storage is disabled (some private modes), which leaves the page without saved files
EM_JS_DEPS(hdrview_web_storage, "$stringToNewUTF8");
EM_JS(char *, hdrview_web_storage_get, (const char *name), {
    try
    {
        const folder = location.pathname.substring(0, location.pathname.lastIndexOf("/") + 1);
        const value  = window.localStorage.getItem(folder + UTF8ToString(name));
        return value == null ? 0 : stringToNewUTF8(value);
    }
    catch (e)
    {
        return 0;
    }
});
EM_JS(void, hdrview_web_storage_set, (const char *name, const char *value), {
    try
    {
        const folder = location.pathname.substring(0, location.pathname.lastIndexOf("/") + 1);
        window.localStorage.setItem(folder + UTF8ToString(name), UTF8ToString(value));
    }
    catch (e)
    {
        console.warn("HDRView could not save " + UTF8ToString(name) + ": " + e);
    }
});

static std::string           s_settings_path;
static std::function<void()> s_save_app_settings;

/// Save the settings file as Hello ImGui's TearDown() and the app do on exit, then copy it into the browser's storage.
static EM_BOOL save_settings_when_hidden(int, const EmscriptenVisibilityChangeEvent *event, void *)
{
    // we save only after the app has run a frame, by which time it has loaded the settings a save overwrites
    if (!event->hidden || !ImGui::GetCurrentContext() || ImGui::GetFrameCount() == 0)
        return EM_FALSE;
    const HelloImGui::RunnerParams &params = *HelloImGui::GetRunnerParams();
    HelloImGui::HelloImGuiIniSettings::SaveImGuiSettings(s_settings_path, params.dockingParams.layoutName);
    HelloImGui::HelloImGuiIniSettings::SaveDockableWindowsVisibility(s_settings_path, params.dockingParams);
    HelloImGui::HelloImGuiIniSettings::SaveHelloImGuiMiscSettings(s_settings_path, params);
    s_save_app_settings();

    std::ifstream     file(s_settings_path, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    hdrview_web_storage_set(s_settings_path.c_str(), contents.c_str());
    return EM_FALSE;
}

void keep_settings_in_browser(const std::string &path, std::function<void()> save_app_settings)
{
    // create the folder too, since Hello ImGui writes into it without creating it
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (char *saved = hdrview_web_storage_get(path.c_str()))
    {
        std::ofstream(path, std::ios::binary) << saved;
        free(saved);
    }

    s_settings_path     = path;
    s_save_app_settings = std::move(save_app_settings);
    emscripten_set_visibilitychange_callback(nullptr, EM_FALSE, save_settings_when_hidden);
}

extern "C"
{
    EMSCRIPTEN_KEEPALIVE int hdrview_loadfile(const char *filename, const char *buffer, size_t buffer_size,
                                              bool should_select)
    {
        spdlog::info("User dropped a {:.0h} file with filename '{}'", human_readible{buffer_size}, filename);

        if (!buffer || buffer_size == 0)
        {
            spdlog::warn("Empty file, skipping...");
            return 1;
        }
        else
        {
            hdrview()->load_image(filename, string_view{buffer, buffer_size}, should_select);
            return 0;
        }
    }

} // extern "C"

#endif