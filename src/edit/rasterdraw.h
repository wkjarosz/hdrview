//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include <functional>

/// function to plot the pixel at position (x,y)
using PlotPixelFunc = std::function<void(int x, int y)>;

/// function to plot the pixel at position (x,y) with signed distance to the line
using PlotAAPixelFunc = std::function<void(int x, int y, float alpha)>;

/// Draw a line between pixels (x1,y1) and (x2,y2), calling plot on each pixel along the way
void draw_line(int x1, int y1, int x2, int y2, const PlotPixelFunc &plot);

/// Draw an antialiased line between pixels (x1,y1) and (x2,y2), calling plot on each pixel along the way
void draw_line(int x1, int y1, int x2, int y2, const PlotAAPixelFunc &plot);
/// Draw an antialiased line of width w between pixels (x1,y1) and (x2,y2), calling plot on each pixel along the way
void draw_line(int x1, int y1, int x2, int y2, float w, const PlotAAPixelFunc &plot);

/// The curves Yuksel's C^2 interpolating splines blend between: circles, ellipses, or whichever fits.
enum class YukselType
{
    Circular = 0,
    Elliptical,
    Hybrid
};

/// Draw a curve connecting the three points p0, p1, p2 (draws an ellipse)
void draw_Yuksel_ellipse(int p0x, int p0y, int p1x, int p1y, int p2x, int p2y, const PlotPixelFunc &plot);

/// Draw a curve interpolating points p1 and p2 using p0 and p3 to define the curve (draws a Yuksel C^2 curve)
/**
    The curve's middle part runs from p1 to p2; \p include_start and \p include_end add the parts from p0 to p1 and
    from p2 to p3, and \p include_mid leaves the middle out when false.
*/
void draw_Yuksel_curve(int p0x, int p0y, int p1x, int p1y, int p2x, int p2y, int p3x, int p3y,
                       const PlotPixelFunc &plot, YukselType type, bool include_start = false, bool include_end = false,
                       bool include_mid = true);
