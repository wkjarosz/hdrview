/** \file app.h
    \author Wojciech Jarosz
*/

#pragma once

#include "json.h"

/// A wrapper over HelloImGui's themes, with additional themes of our own
struct Theme
{
    // our own themes, from LIGHT_THEME to DARK_THEME in the order that menus list them
    static constexpr int DARK_THEME          = -1; // Dark theme with a blue accent
    static constexpr int ORANGE_THEME        = -2; // Dark theme with Modo's orange as its accent
    static constexpr int MODO_DARK_THEME     = -3; // The grays and orange of Momo Dark, a Blender theme based on Modo
    static constexpr int MODO_LIGHT_THEME    = -4; // The blue-grays and orange of Momo Light, its light variant
    static constexpr int BLENDER_DARK_THEME  = -5; // The colors of Blender's default dark theme
    static constexpr int BLENDER_LIGHT_THEME = -6; // The colors of Blender's light theme
    static constexpr int LIGHT_THEME         = -7; // Light theme
    static constexpr int CUSTOM_THEME        = -8; // Custom theme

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