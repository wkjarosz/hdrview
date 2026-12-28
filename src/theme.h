/** \file app.h
    \author Wojciech Jarosz
*/

#pragma once

#include "json.h"

/// A wrapper over HelloImGui's themes, with additional themes of our own
struct Theme
{
    static constexpr int DARK_THEME   = -1; // Dark theme
    static constexpr int ORANGE_THEME = -2; // Dark theme with Modo's orange as its accent
    static constexpr int MOMO_THEME   = -3; // Orange theme with the grays of the Blender theme Momo Dark
    static constexpr int LIGHT_THEME  = -4; // Light theme, the first that menus list
    static constexpr int CUSTOM_THEME = -5; // Custom theme

    static const char *name(int t);
    const char        *name() const { return Theme::name(theme); }

    void set(int t);
    void load(json j);
    void save(json &j, float dpiWindowSizeFactor = 1.f) const;

    bool operator==(int t) const { return theme == t; }

private:
    int theme = DARK_THEME;
};

// theme.h
inline bool operator==(int t, const Theme &obj) { return obj == t; }