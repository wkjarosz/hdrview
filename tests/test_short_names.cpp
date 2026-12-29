//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include <doctest/doctest.h>

#include "common.h"
#include "imgui_ext.h"
#include "test_draw_list.h"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

using std::string;
using std::vector;

TEST_CASE("shorten_names keeps a collection distinguishable, whatever its names share")
{
    const vector<vector<string>> cases = {
        {},
        {"/dir/only.exr"},
        {"/dir/render_0001.exr", "/dir/render_0002.exr", "/dir/render_0003.exr"},
        {"/some/long/dir/render_0001.exr", "/some/long/dir/render_0002.exr"},
        {"a.exr", "xa.exr"},                  // one name is entirely the other's common suffix
        {"/dir/image.exr", "/dir/image.exr"}, // the same file loaded twice: everything is shared
        {"", ""},
        {"", "/dir/image.exr"},
        {"aaaaaaaa", "aaaaaaaaaaaa"}, // sharing everything but their length
        // a long shared prefix and suffix
        {"/shots/sh010_beauty_v003.exr", "/shots/sh020_beauty_v003.exr"},
        {"/a/x_v001_final_render.exr", "/a/x_v002_final_render.exr", "/a/x_v010_final_render.exr"},
        // isalnum() is undefined for a negative char, which every UTF-8 continuation byte is
        {"/dir/\xc3\xa9t\xc3\xa9_0001.exr", "/dir/\xc3\xa9t\xc3\xa9_0002.exr"},
    };

    for (const auto &names : cases)
    {
        auto shortened = shorten_names(names);
        REQUIRE(shortened.size() == names.size());

        // the prefix and suffix every name shares are elided, once long enough to be worth an ellipsis
        size_t common = 0, common_end = 0;
        while (!names.empty() && std::all_of(names.begin(), names.end(), [&](const string &n)
                                             { return n.size() > common && n[common] == names[0][common]; }))
            ++common;
        while (!names.empty() && std::all_of(names.begin(), names.end(),
                                             [&](const string &n)
                                             {
                                                 return n.size() > common_end &&
                                                        n[n.size() - 1 - common_end] ==
                                                            names[0][names[0].size() - 1 - common_end];
                                             }))
            ++common_end;

        for (size_t i = 0; i < names.size(); ++i)
        {
            CAPTURE(names[i]);
            if (common > 8)
                CHECK(shortened[i].compare(0, common, names[i], 0, common) != 0);
            if (common_end > 8)
                CHECK((shortened[i].size() < common_end ||
                       shortened[i].compare(shortened[i].size() - common_end, common_end, names[i],
                                            names[i].size() - common_end, common_end) != 0));

            // A name that is all shared prefix or suffix has nothing unique left, and falls back to its own
            // file name, so only an empty input can shorten to nothing.
            if (names[i].size() > 4 && (names[i].size() == common || names[i].size() == common_end))
                CHECK(shortened[i] == get_filename(names[i]));
            CHECK(shortened[i].empty() == names[i].empty());

            for (size_t j = 0; j < i; ++j)
            {
                CAPTURE(names[j]);
                if (names[i] != names[j])
                    CHECK(shortened[i] != shortened[j]);
            }
        }
    }
}

namespace
{

/// A headless ImGui frame with the default font, enough to lay text out without a window or a renderer.
struct HeadlessFrame
{
    ImGuiContext *context = ImGui::CreateContext();

    HeadlessFrame()
    {
        ImGuiIO &io    = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        // the atlas then builds its glyphs on demand instead of waiting for a renderer to upload them
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
        ImGui::SetNextWindowSize(ImVec2(600.f, 100.f));
        ImGui::Begin("TruncatedText", nullptr, ImGuiWindowFlags_NoDecoration);
    }
    ~HeadlessFrame()
    {
        ImGui::End();
        ImGui::EndFrame();
        ImGui::DestroyContext(context);
    }
};

bool is_continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

size_t codepoints(const string &s)
{
    return size_t(std::count_if(s.begin(), s.end(), [](char c) { return !is_continuation(c); }));
}

bool starts_with(const string &s, const string &prefix) { return s.compare(0, prefix.size(), prefix) == 0; }

bool ends_with(const string &s, const string &x) { return s.size() >= x.size() && s.substr(s.size() - x.size()) == x; }

} // namespace

TEST_CASE("TruncatedText fits a name beside its icon, cutting only the end it was asked to")
{
    HeadlessFrame frame;

    const string         icon      = "[]";
    const vector<string> names     = {"", "a", "render_0001.exr", "/some/long/dir/render_0001.exr:part.layer.(R,G,B)",
                                      "/dir/\xc3\xa9t\xc3\xa9/\xc3\xa9t\xc3\xa9_0001.exr"};
    const float          start     = ImGui::GetCursorPosX();
    const float          max_avail = ImGui::GetContentRegionAvail().x;

    // every width from nothing to more than any name needs, narrowing the line by moving the cursor along it
    for (float offset = max_avail; offset >= 0.f; offset -= 1.f)
    {
        ImGui::SetCursorPosX(start + offset);
        const float avail = ImGui::GetContentRegionAvail().x;
        auto        width = [&](const string &s) { return ImGui::CalcTextSize((icon + s).c_str()).x; };

        for (bool keep_tail : {true, false})
            for (const string suffix : {"", " *"})
                for (const auto &text : names)
                {
                    CAPTURE(avail);
                    CAPTURE(keep_tail);
                    CAPTURE(suffix);
                    CAPTURE(text);
                    const string lead   = keep_tail ? "" : " ";
                    const string result = ImGui::TruncatedText(text, icon, keep_tail, suffix);

                    REQUIRE(ends_with(result, suffix));
                    REQUIRE(starts_with(result, lead));
                    const string body = result.substr(lead.size(), result.size() - lead.size() - suffix.size());

                    // left whole exactly when it fits, or is too short to cut at all
                    const bool fits = width(lead + text + suffix) <= avail;
                    if (body == text)
                    {
                        CHECK((fits || codepoints(text) <= 1));
                        continue;
                    }
                    CHECK(!fits);

                    // only the far end is cut, at a character boundary, and an ellipsis marks where
                    string kept, wider;
                    if (keep_tail)
                    {
                        REQUIRE(starts_with(body, " ..."));
                        kept = body.substr(4);
                        REQUIRE(ends_with(text, kept));
                        CHECK(!is_continuation(text[text.size() - kept.size()]));
                        size_t from = text.size() - kept.size() - 1;
                        while (from > 0 && is_continuation(text[from])) --from;
                        wider = " ..." + text.substr(from) + suffix;
                    }
                    else
                    {
                        REQUIRE(ends_with(body, "..."));
                        kept = body.substr(0, body.size() - 3);
                        REQUIRE(starts_with(text, kept));
                        CHECK(!is_continuation(text[kept.size()]));
                        size_t to = kept.size() + 1;
                        while (to < text.size() && is_continuation(text[to])) ++to;
                        wider = lead + text.substr(0, to) + "..." + suffix;
                    }
                    CHECK(!kept.empty());

                    // as much as fits: one character more would not, unless one is all there is room for
                    CHECK((width(result) <= avail || codepoints(kept) == 1));
                    CHECK(width(wider) > avail);
                }
    }
}

TEST_CASE("DashedPolyline ends on any geometry, and dashes half of what lies within its box")
{
    const float2 lo{0.f, 0.f}, hi{400.f, 300.f};
    auto         total_length = [](const std::vector<std::pair<float2, float2>> &dashes)
    {
        double total = 0.0;
        for (auto &[a, b] : dashes) total += la::length(b - a);
        return total;
    };

    for (float dash : {0.7f, 1.f, 3.f, 6.91086388f, 10.f})
    {
        CAPTURE(dash);
        const float period = 2.f * dash;

        // An equilateral triangle whose perimeter is a whole number of periods, though no side is: half of it
        // is dashed only if the pattern carries on around the corners.
        for (int periods : {3, 4, 5, 6, 9, 10, 15})
        {
            CAPTURE(periods);
            const float  side = periods * period / 3.f;
            const float2 tri[] = {{20.f, 20.f}, {20.f + side, 20.f}, {20.f + side / 2.f, 20.f + side * 0.8660254f}};
            if (tri[1].x > hi.x || tri[2].y > hi.y)
                continue;
            for (float offset : {0.f, 0.3f * period, -2.6f * period})
            {
                const auto dashes = ImGui::DashedPolyline(tri, 3, true, dash, lo, hi, offset);
                CHECK(total_length(dashes) == doctest::Approx(periods * dash).epsilon(1e-4));
            }
        }

        // an offset moves the pattern toward the line's end: 1.25 periods put the first whole dash a quarter period in
        {
            const float2 line[] = {{20.f, 50.f}, {20.f + 4.f * period, 50.f}};
            const auto   dashes = ImGui::DashedPolyline(line, 2, false, dash, lo, hi, 1.25f * period);
            REQUIRE(dashes.size() == 4);
            CHECK(dashes[0].first.x == doctest::Approx(20.f + 0.25f * period));
            CHECK(dashes[3].second.x == doctest::Approx(20.f + 3.75f * period));
        }

        // anywhere, inside the box or out, and with points no screen holds: every dash is at most a dash long and
        // inside the box, and there are no more of them than the box has room for
        const float huge = 1e30f, inf = std::numeric_limits<float>::infinity(),
                    nan = std::numeric_limits<float>::quiet_NaN();
        const float coords[] = {-150.f, 0.f, 37.25f, 299.5f, 400.f, 1000.f, 1e8f, -huge, huge, inf, nan};
        size_t      checked  = 0;
        for (float x0 : coords)
            for (float y1 : coords)
                for (float x2 : {13.f, 250.f, 5000.f})
                {
                    const float2 tri[] = {{x0, 150.f}, {200.f, y1}, {x2, 280.f}};
                    for (bool closed : {false, true})
                    {
                        const auto dashes = ImGui::DashedPolyline(tri, 3, closed, dash, lo, hi);
                        CHECK(dashes.size() <= 3 * size_t(la::length(hi - lo) / period + 2));
                        for (auto &[a, b] : dashes)
                        {
                            CHECK(la::length(b - a) <= dash * (1.f + 1e-4f));
                            CHECK(la::all(la::gequal(la::min(a, b), lo - 1e-3f)));
                            CHECK(la::all(la::lequal(la::max(a, b), hi + 1e-3f)));
                        }
                        ++checked;
                    }
                }
        CHECK(checked == 11 * 11 * 3 * 2);
    }
}

TEST_CASE("A selection's outline surrounds it, and lines up with the border of the same box")
{
    struct Case
    {
        float density; // framebuffer pixels per unit
        Box2f box;
        Box2f covered; // the edges of the pixels whose centers are inside the box
    };
    // one pixel wide or tall on screen, off the pixel grid, and with edges at pixel centers
    // named rather than destructured: doctest's CAPTURE() captures what it is given, and a lambda captures a
    // structured binding only under C++20
    for (const Case &c :
         {Case{1.f, {float2{10.f, 20.f}, float2{110.f, 21.f}}, {float2{10.f, 20.f}, float2{110.f, 21.f}}},
          Case{1.f, {float2{10.f, 20.f}, float2{11.f, 90.f}}, {float2{10.f, 20.f}, float2{11.f, 90.f}}},
          Case{1.f, {float2{10.2f, 19.7f}, float2{110.3f, 89.8f}}, {float2{10.f, 20.f}, float2{110.f, 90.f}}},
          Case{1.f, {float2{10.5f, 19.499f}, float2{110.5f, 89.501f}}, {float2{11.f, 20.f}, float2{110.f, 89.f}}},
          Case{2.f, {float2{10.2f, 19.7f}, float2{110.3f, 89.8f}}, {float2{10.f, 19.5f}, float2{110.5f, 90.f}}},
          Case{2.f, {float2{10.25f, 19.6f}, float2{110.25f, 89.4f}}, {float2{10.5f, 19.5f}, float2{110.f, 89.5f}}}})
    {
        CAPTURE(c.density);
        CAPTURE(c.box.min.x);
        test_draw::TestDrawList marquee, border;
        marquee.list._SetPixelDensity(c.density);
        border.list._SetPixelDensity(c.density);
        ImGui::DrawMarquee(&marquee.list, c.box, 3.f);
        ImGui::DrawLabeledRect(&border.list, c.box, IM_COL32_WHITE, "", float2{0.f}, false);
        const auto   m = test_draw::vertex_bounds(marquee.list), b = test_draw::vertex_bounds(border.list);
        const float2 lo = c.covered.min, hi = c.covered.max;

        CHECK(m.min_x == doctest::Approx(lo.x - 1.f));
        CHECK(m.min_y == doctest::Approx(lo.y - 1.f));
        CHECK(m.max_x == doctest::Approx(hi.x + 1.f));
        CHECK(m.max_y == doctest::Approx(hi.y + 1.f));
        // and none of it is drawn inside the box
        for (const auto &v : marquee.list.VtxBuffer)
            CHECK_FALSE(
                (v.pos.x > lo.x + 1e-3f && v.pos.x < hi.x - 1e-3f && v.pos.y > lo.y + 1e-3f && v.pos.y < hi.y - 1e-3f));

        // the border is twice as thick, and starts at the same edge
        CHECK(b.min_x == doctest::Approx(lo.x - 2.f));
        CHECK(b.min_y == doctest::Approx(lo.y - 2.f));
        CHECK(b.max_x == doctest::Approx(hi.x + 2.f));
        CHECK(b.max_y == doctest::Approx(hi.y + 2.f));
    }
}

TEST_CASE("A box's label meets its outline without a gap or an overlap, at every corner")
{
    HeadlessFrame frame;
    ImDrawList   *list = ImGui::GetBackgroundDrawList();
    const Box2f   box{float2{100.2f, 99.7f}, float2{300.3f, 189.8f}}; // off the pixel grid

    for (const float2 &corner : {float2{0.f, 0.f}, float2{1.f, 0.f}, float2{0.f, 1.f}, float2{1.f, 1.f}})
    {
        CAPTURE(corner.x);
        CAPTURE(corner.y);
        const int first = list->VtxBuffer.Size;
        ImGui::DrawLabeledRect(list, box, IM_COL32_WHITE, "", corner, false);
        const int outline_size = list->VtxBuffer.Size - first, second = list->VtxBuffer.Size;
        ImGui::DrawLabeledRect(list, box, IM_COL32_WHITE, "Label", corner, true);

        // the label's vertices follow the outline's
        const int label = second + outline_size;
        REQUIRE(list->VtxBuffer.Size > label);
        float2 lo{list->VtxBuffer[label].pos}, hi = lo;
        for (int i = label; i < list->VtxBuffer.Size; ++i)
        {
            lo = la::min(lo, float2{list->VtxBuffer[i].pos});
            hi = la::max(hi, float2{list->VtxBuffer[i].pos});
        }

        // the box rounds to (100, 100) and (300, 190), and its outline ends two pixels outside that
        if (corner.x == 0.f)
            CHECK(lo.x == doctest::Approx(98.f));
        else
            CHECK(hi.x == doctest::Approx(302.f));
        if (corner.y == 0.f)
            CHECK(hi.y == doctest::Approx(98.f));
        else
            CHECK(lo.y == doctest::Approx(192.f));
    }

    // when a box moves by one framebuffer pixel of a high-density display, the text moves with it
    list->_SetPixelDensity(2.f);
    const string text       = "Label";
    const auto   text_start = [&](float at)
    {
        ImGui::DrawLabeledRect(list, Box2f{float2{at}, float2{at + 200.f}}, IM_COL32_WHITE, text, float2{0.f}, true);
        return float2{list->VtxBuffer[list->VtxBuffer.Size - 4 * int(text.size())].pos}; // four vertices per letter
    };
    const float2 start = text_start(100.f);
    for (float shift : {0.5f, 1.f})
    {
        const float2 moved = text_start(100.f + shift) - start;
        CHECK(moved.x == doctest::Approx(shift));
        CHECK(moved.y == doctest::Approx(shift));
    }
}

TEST_CASE("A selection's dashes stay in place on screen while its outline moves, and crawl clockwise")
{
    // the ends of the dashes on the top or bottom edge, between x = 20 and x = 100
    const auto dash_ends = [](float2 lo, float2 hi, float offset, bool bottom)
    {
        test_draw::TestDrawList d;
        ImGui::DrawMarquee(&d.list, Box2f{lo, hi}, offset);
        std::vector<float> ends;
        for (const auto &v : d.list.VtxBuffer)
            if (v.col == IM_COL32_WHITE && std::abs(v.pos.y - (bottom ? hi.y : lo.y)) < 2.f && v.pos.x > 20.f &&
                v.pos.x < 100.f)
                ends.push_back(v.pos.x);
        std::sort(ends.begin(), ends.end());
        return ends;
    };
    const auto same = [](const std::vector<float> &a, const std::vector<float> &b)
    {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](float x, float y) { return std::abs(x - y) < 0.01f; });
    };

    for (bool bottom : {false, true})
    {
        CAPTURE(bottom);
        const auto ends = dash_ends({10.f, 30.f}, {110.f, 90.f}, 3.f, bottom);
        REQUIRE(ends.size() > 20);
        // zooming moves the other sides, and can move the corners far off the screen
        const float2 other = bottom ? float2{17.f, 90.f} : float2{30.f, 101.f};
        CHECK(same(dash_ends({3.f, other.x}, {131.f, other.y}, 3.f, bottom), ends));
        const float2 far = bottom ? float2{-4321.f, 90.f} : float2{30.f, 4321.f};
        CHECK(same(dash_ends({-54321.f, far.x}, {98765.f, far.y}, 3.f, bottom), ends));

        // An offset of 2 moves the dashes 2 pixels right on the top edge, and 2 pixels left on the bottom one. Moving
        // the outline 2 pixels down moves them left on both, which cancels the offset on the top edge only.
        CHECK_FALSE(same(dash_ends({10.f, 30.f}, {110.f, 90.f}, 5.f, bottom), ends));
        CHECK(same(dash_ends({10.f, 32.f}, {110.f, 92.f}, 5.f, bottom), ends) == !bottom);
        CHECK(same(dash_ends({10.f, 28.f}, {110.f, 88.f}, 5.f, bottom), ends) == bottom);
    }
}

TEST_CASE("A log message's color is readable on any background on which the text color is")
{
    const ImVec4 white{1.f, 1.f, 1.f, 1.f}, black{0.f, 0.f, 0.f, 1.f}, gray{0.125f, 0.125f, 0.125f, 1.f},
        green{0.f, 1.f, 0.f, 1.f}, blue{0.f, 0.f, 1.f, 1.f};

    // green has a contrast of 15.3 with black and 1.4 with white, and blue of 1.9 with this gray and 8.6 with white
    const auto same = [](const ImVec4 &a, const ImVec4 &b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    CHECK(same(ImGui::ReadableColor(green, black, white), green));
    CHECK(same(ImGui::ReadableColor(blue, white, black), blue));

    // on the other background we darken green, and lighten blue, but both stay recognizable
    const ImVec4 dark = ImGui::ReadableColor(green, white, black), light = ImGui::ReadableColor(blue, gray, white);
    // by WCAG's definition, #00C800 is the brightest pure green with a contrast of 2.25 with white
    CHECK(dark.y < 0xc9 / 255.f);
    CHECK(dark.y > 0x80 / 255.f);
    CHECK(dark.x == 0.f);
    CHECK(light.x > 0.f);
    CHECK(light.x < 0.5f);
    CHECK(light.z == 1.f);
}

TEST_CASE("Compact checkboxes and radio buttons are centered in rows as tall as a button's")
{
    HeadlessFrame frame;
    bool          on     = true;
    int           choice = 0;

    // draws two buttons with the widget between them, and returns its rectangle within the row
    const auto check_row = [](auto &&widget)
    {
        const float top = ImGui::GetCursorPosY();
        ImGui::Button("before");
        const float plain_row = ImGui::GetCursorPosY() - top;
        const auto  row       = ImGui::GetCursorScreenPos();
        widget();
        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        CHECK(lo.x == row.x);
        CHECK(ImGui::GetCursorPosY() - top == 2.f * plain_row);
        CHECK(lo.y - row.y == row.y + ImGui::GetFrameHeight() - hi.y);
        ImGui::SameLine();
        ImGui::Button("after");
        CHECK(ImGui::GetItemRectMin().y == row.y);
        CHECK(ImGui::GetCursorPosY() - top == 2.f * plain_row);
        return hi.y - lo.y;
    };

    for (float padding : {0.f, 3.f, 4.f, 8.f})
    {
        CAPTURE(padding);
        ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, padding);
        const float box = check_row([&] { ImGui::CompactCheckbox("##box", &on); });
        CHECK(check_row([&] { ImGui::CompactRadioButton("##dot", &choice, 1); }) == box);
        CHECK(box >= ImGui::GetFontSize());
        CHECK((box < ImGui::GetFrameHeight()) == (padding > 0.f));
        ImGui::PopStyleVar();
    }
}
