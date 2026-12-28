//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "fwd.h"
#include "json.h"

#include <algorithm>
#include <iterator>
#include <string>

/// The state of the fit and fill commands: the automatic one that is on, if any, and the options bar's settings.
/**
    Fitting shows a whole window in the viewport, and filling covers the whole viewport with it. An automatic command
    is applied every frame until the user pans or zooms.
*/
struct ViewFit
{
    /// Whether each automatic command is on, indexed by whether it fills and by its window; at most one is on.
    bool       automatic[2][ViewWindow_COUNT] = {};
    ViewWindow window = ViewWindow_Display; ///< The window the options bar's buttons fit or fill
    bool       fill   = false;              ///< Whether the options bar's Auto button fills rather than fits

    /// Whether any automatic command is on.
    bool is_automatic() const
    {
        for (const auto &windows : automatic)
            for (bool on : windows)
                if (on)
                    return true;
        return false;
    }

    /// Turn off the automatic command.
    void cancel()
    {
        for (auto &windows : automatic)
            for (bool &on : windows) on = false;
    }

    /// Turn on one automatic command in place of any other, and select it in the options bar.
    void set_automatic(bool fills, ViewWindow w)
    {
        cancel();
        automatic[fills][w] = true;
        fill                = fills;
        window              = w;
    }

    /// The name of a command's action, such as "Fit data window" or "Auto fill selection".
    static std::string action_name(bool is_auto, bool fills, ViewWindow w)
    {
        static constexpr const char *windows[] = {"display window", "data window", "selection"};
        static_assert(std::size(windows) == ViewWindow_COUNT);
        return std::string(is_auto ? (fills ? "Auto fill " : "Auto fit ") : (fills ? "Fill " : "Fit ")) + windows[w];
    }

    /** \name User settings, which include the options bar's, and sessions, which do not */
    ///@{
    void save_settings(json &j) const
    {
        for_each_command([&](bool fills, ViewWindow w) { j[settings_key(fills, w)] = automatic[fills][w]; });
        j["fit window"] = window;
        j["auto fills"] = fill;
    }
    void load_settings(const json &j)
    {
        load(j, settings_key);
        window = std::clamp(j.value<int>("fit window", window), 0, ViewWindow_COUNT - 1);
        fill   = j.value<bool>("auto fills", fill);
    }
    void save_session(json &j) const
    {
        for_each_command([&](bool fills, ViewWindow w) { j[session_key(fills, w)] = automatic[fills][w]; });
    }
    void load_session(const json &j) { load(j, session_key); }
    ///@}

private:
    template <typename F>
    static void for_each_command(F &&f)
    {
        for (bool fills : {false, true})
            for (ViewWindow w = 0; w < ViewWindow_COUNT; ++w) f(fills, w);
    }

    static std::string settings_key(bool fills, ViewWindow w)
    {
        std::string key = action_name(true, fills, w);
        key[0]          = 'a';
        return key;
    }

    static std::string session_key(bool fills, ViewWindow w)
    {
        static constexpr const char *windows[] = {"display", "data", "selection"};
        return std::string(fills ? "auto_fill_" : "auto_fit_") + windows[w];
    }

    /// Read which command is on, and select it in the options bar.
    /**
        Older files list only the automatic fits. If a file lists those, the commands it omits are off.
    */
    void load(const json &j, std::string (*key)(bool, ViewWindow))
    {
        if (!j.contains(key(false, ViewWindow_Display)))
            return;
        for_each_command(
            [&](bool fills, ViewWindow w)
            {
                bool &on = automatic[fills][w];
                on       = j.value<bool>(key(fills, w), false);
                if (on)
                {
                    fill   = fills;
                    window = w;
                }
            });
    }
};
