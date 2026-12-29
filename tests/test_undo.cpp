//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include <doctest/doctest.h>

#include "edit/undo.h"
#include "image.h"

#include "test_support.h"

using namespace hdrview_test;

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace
{

// A distinct value per sample per channel, so a transposition, reflection or off-by-one in a restore shows
// up as a mismatch instead of coinciding with a neighbor. Not square, since a square image hides an axis swap.
constexpr int2 k_size{5, 3};

float expected(int c, int x, int y) { return float(c * 1000 + y * 10 + x); }

ImagePtr make_test_image(int num_channels = 3) { return test_image(k_size, num_channels, expected); }

// Every sample of every channel, against the value make_test_image() put there.
bool matches_original(const ImagePtr &img)
{
    if (img->size() != k_size)
        return false;
    for (int c = 0; c < int(img->channels.size()); ++c)
        for (int y = 0; y < k_size.y; ++y)
            for (int x = 0; x < k_size.x; ++x)
                if (img->channels[size_t(c)](x, y) != expected(c, x, y))
                    return false;
    return true;
}

/// The channel names, and the layers and groups built from them, as one comparable value.
std::vector<std::string> structure_of(const ImagePtr &img)
{
    std::vector<std::string> out;
    for (const auto &c : img->channels) out.push_back("channel " + c.name);
    for (const auto &g : img->groups)
    {
        std::string group = "group " + g.name + ":";
        for (int i = 0; i < g.num_channels; ++i) group += " " + std::to_string(g.channels[i]);
        out.push_back(group);
    }
    out.push_back("layers " + std::to_string(img->layers.size()));
    return out;
}

} // namespace

TEST_CASE("Each geometric operation moves every sample where it says, and its opposite brings it back")
{
    // Undoing a flip or quarter turn stores no pixels, which is sound only while the round trip is
    // bit-identical: no sample lost, none resampled. A round trip alone passes a no-op, though, or a pair
    // that is the wrong way round consistently, so each is held to its closed form first.
    struct Case
    {
        const char *name;
        void (Image::*forward)();
        void (Image::*backward)();
        int2 (*to)(int2 p, int2 size); ///< where the sample at \p p of a \p size image lands
    };
    const Case cases[] = {
        {"flip horizontally", &Image::flip_horizontal, &Image::flip_horizontal,
         [](int2 p, int2 s) { return int2{s.x - 1 - p.x, p.y}; }},
        {"flip vertically", &Image::flip_vertical, &Image::flip_vertical,
         [](int2 p, int2 s) { return int2{p.x, s.y - 1 - p.y}; }},
        {"transpose", &Image::transpose, &Image::transpose, [](int2 p, int2) { return int2{p.y, p.x}; }},
        // clockwise, the top-left sample ends at the top right, and counter-clockwise at the bottom left
        {"rotate 90 cw", &Image::rotate_90_cw, &Image::rotate_90_ccw,
         [](int2 p, int2 s) { return int2{s.y - 1 - p.y, p.x}; }},
        {"rotate 90 ccw", &Image::rotate_90_ccw, &Image::rotate_90_cw,
         [](int2 p, int2 s) { return int2{p.y, s.x - 1 - p.x}; }},
    };

    // off center both ways and not square, so a window left in place, or moved by the wrong formula, shows:
    // the shape of a raw CFA part, whose display window is the sensor's active area
    const Box2i display{int2{0, 1}, int2{3, 3}};

    for (const auto &c : cases)
    {
        CAPTURE(c.name);
        auto img            = make_test_image();
        img->display_window = display;

        const auto structure = structure_of(img);

        (img.get()->*c.forward)();

        // the size is the box two opposite corners land in: the image's, transposed or not
        const int2 size = la::max(c.to(int2{0}, k_size), c.to(k_size - 1, k_size)) + 1;
        REQUIRE(img->size() == size);
        CHECK(img->data_window == Box2i{int2{0}, size});

        for (int ch = 0; ch < 3; ++ch)
            for (int y = 0; y < k_size.y; ++y)
                for (int x = 0; x < k_size.x; ++x)
                {
                    CAPTURE(ch);
                    CAPTURE(x);
                    CAPTURE(y);
                    const int2 q = c.to(int2{x, y}, k_size);
                    CHECK(img->channels[size_t(ch)](q.x, q.y) == expected(ch, x, y));
                }

        // the display window goes where its samples did
        const int2 lo = c.to(display.min, k_size), hi = c.to(display.max - 1, k_size);
        CHECK(img->display_window == Box2i{la::min(lo, hi), la::max(lo, hi) + 1});

        // moving samples touches neither the channel set nor the layers built from it
        CHECK(structure_of(img) == structure);

        (img.get()->*c.backward)();
        CHECK(matches_original(img));
        CHECK(img->data_window == Box2i{int2{0}, k_size});
        CHECK(img->display_window == display);
        CHECK(structure_of(img) == structure);
    }
}

TEST_CASE("A rectangle entry swaps exactly the samples it covers, clipped to the image, in both directions")
{
    // channels 0 and 2 of three, so restoring the channel in between, or the wrong one, shows
    const std::vector<int> saved{0, 2};
    const struct
    {
        const char *what;
        Box2i       bounds;
    } cases[] = {
        {"inside", Box2i{{1, 1}, {3, 2}}},
        {"hanging off the bottom right", Box2i{{3, 2}, {99, 99}}},
        {"hanging off the top left", Box2i{{-2, -1}, {2, 2}}},
        {"the whole image", Box2i{{0, 0}, k_size}},
    };

    for (const auto &c : cases)
    {
        CAPTURE(c.what);
        auto            img = make_test_image();
        ChannelRectsUndo entry{*img, saved, c.bounds, "Test"};

        // overwrite more than the entry covers, every sample of every channel, so undoing has to leave the
        // excess alone
        for (auto &ch : img->channels)
            for (int i = 0; i < ch.num_elements(); ++i) ch(i) = -1.f;

        auto check = [&](bool restored)
        {
            for (int ch = 0; ch < 3; ++ch)
                for (int y = 0; y < k_size.y; ++y)
                    for (int x = 0; x < k_size.x; ++x)
                    {
                        CAPTURE(ch);
                        CAPTURE(x);
                        CAPTURE(y);
                        const bool covered =
                            c.bounds.contains(int2{x, y}) && std::find(saved.begin(), saved.end(), ch) != saved.end();
                        CHECK(img->channels[size_t(ch)](x, y) == (restored && covered ? expected(ch, x, y) : -1.f));
                    }
        };

        entry.undo(*img);
        check(true);

        // the entry came out of undo() holding what it displaced, so redo is the same swap
        entry.redo(*img);
        check(false);

        entry.undo(*img);
        check(true);
    }
}

TEST_CASE("The history cursor tracks what can be undone and redone")
{
    auto           img = make_test_image(1);
    CommandHistory history;

    CHECK_FALSE(history.has_undo());
    CHECK_FALSE(history.has_redo());

    int  applied        = 0;
    auto counting_entry = [&applied](std::string name)
    {
        auto count = [&applied](Image &) { ++applied; };
        return std::make_unique<LambdaUndo>(std::move(name), count, count);
    };

    history.add(counting_entry("First"));
    history.add(counting_entry("Second"));
    CHECK(history.size() == 2);
    CHECK(history.has_undo());
    CHECK_FALSE(history.has_redo());
    CHECK(history.undo_name() == "Second");

    CHECK(history.undo(*img));
    CHECK(applied == 1);
    CHECK(history.has_redo());
    CHECK(history.undo_name() == "First");
    CHECK(history.redo_name() == "Second");

    CHECK(history.redo(*img));
    CHECK(applied == 2);
    CHECK_FALSE(history.has_redo());

    // walking off the oldest end does nothing, and runs no entry an extra time
    CHECK(history.undo(*img));
    CHECK(history.undo(*img));
    CHECK_FALSE(history.undo(*img));
    CHECK(applied == 4);
}

TEST_CASE("The modified flag follows the distance from the last save in both directions")
{
    auto           img = make_test_image(1);
    CommandHistory history;

    auto noop = [](std::string name)
    { return std::make_unique<LambdaUndo>(std::move(name), [](Image &) {}, [](Image &) {}); };

    CHECK_FALSE(history.is_modified());

    history.add(noop("First"));
    CHECK(history.is_modified());

    history.mark_saved();
    CHECK_FALSE(history.is_modified());

    // editing forward past a save
    history.add(noop("Second"));
    CHECK(history.is_modified());

    // ...and coming back to it
    history.undo(*img);
    CHECK_FALSE(history.is_modified());

    // undoing back past a save is as much a difference from the file as editing past it
    history.undo(*img);
    CHECK(history.is_modified());

    history.redo(*img);
    CHECK_FALSE(history.is_modified());
}

TEST_CASE("A new edit discards what had been undone, save point included")
{
    auto           img = make_test_image(1);
    CommandHistory history;

    auto noop = [](std::string name)
    { return std::make_unique<LambdaUndo>(std::move(name), [](Image &) {}, [](Image &) {}); };

    history.add(noop("First"));
    history.add(noop("Second"));
    history.mark_saved();
    REQUIRE_FALSE(history.is_modified());

    // undoing and then editing drops the entry the save point sat on
    history.undo(*img);
    REQUIRE(history.has_redo());
    history.add(noop("Third"));
    CHECK_FALSE(history.has_redo());
    CHECK(history.size() == 2);
    CHECK(history.undo_name() == "Third");
    CHECK(history.is_modified());

    // so no amount of undoing gets back to a state that matches the file
    history.undo(*img);
    CHECK(history.is_modified());
    history.undo(*img);
    CHECK(history.is_modified());
}

TEST_CASE("Cropping keeps the samples where the box meets the image and makes them the whole image")
{
    // A box inside the image, one hanging over its far corner, one only touching its edge, and one past it. The
    // box is half-open, so the edge it touches has no samples in common with it; a box meeting none is no crop.
    const Box2i boxes[] = {{{1, 1}, {4, 3}}, {{3, 1}, {9, 9}}, {{5, 0}, {8, 3}}, {{20, 20}, {30, 30}}};

    for (const Box2i &box : boxes)
    {
        CAPTURE(box);
        auto img = make_test_image();
        img->finalize();
        img->crop(box);

        Box2i kept = box;
        kept.intersect(Box2i{int2{0}, k_size});
        if (!kept.has_volume())
        {
            CHECK(img->size() == k_size);
            CHECK(matches_original(img));
            continue;
        }

        CHECK(img->size() == kept.size());
        CHECK(img->data_window == kept);
        // what is left is the whole image, not a crop sitting inside the old canvas
        CHECK(img->display_window == kept);

        for (int c = 0; c < int(img->channels.size()); ++c)
        {
            REQUIRE(img->channels[size_t(c)].size() == kept.size());
            for (int y = 0; y < kept.size().y; ++y)
                for (int x = 0; x < kept.size().x; ++x)
                {
                    CAPTURE(x);
                    CAPTURE(y);
                    // the sample that was at kept.min + (x,y) before
                    CHECK(img->channels[size_t(c)](x, y) == expected(c, x + kept.min.x, y + kept.min.y));
                }
        }
    }
}

TEST_CASE("Resizing the canvas puts the old samples where the anchor says, cutting or zero-filling the rest")
{
    // Even changes, so a centered anchor has an exact middle. Grown, shrunk, and grown one way while shrunk
    // the other, since an anchor that confuses its row with its column only shows when the two differ.
    const int2 changes[] = {{4, 2}, {-2, -2}, {2, -2}};

    for (const int2 change : changes)
        for (int anchor = 0; anchor < Image::CanvasAnchor_COUNT; ++anchor)
        {
            CAPTURE(change.x);
            CAPTURE(change.y);
            CAPTURE(anchor);

            // where the old top-left lands: nothing taken off the anchored edge, half off each side of a
            // centered one, all of it off the far side
            int2 offset{0};
            switch (Image::CanvasAnchor(anchor))
            {
            case Image::CanvasAnchor_TopLeft: offset = {0, 0}; break;
            case Image::CanvasAnchor_TopCenter: offset = {change.x / 2, 0}; break;
            case Image::CanvasAnchor_TopRight: offset = {change.x, 0}; break;
            case Image::CanvasAnchor_MiddleLeft: offset = {0, change.y / 2}; break;
            case Image::CanvasAnchor_MiddleCenter: offset = {change.x / 2, change.y / 2}; break;
            case Image::CanvasAnchor_MiddleRight: offset = {change.x, change.y / 2}; break;
            case Image::CanvasAnchor_BottomLeft: offset = {0, change.y}; break;
            case Image::CanvasAnchor_BottomCenter: offset = {change.x / 2, change.y}; break;
            case Image::CanvasAnchor_BottomRight: offset = {change.x, change.y}; break;
            default: FAIL("an anchor this test does not know");
            }

            auto img = make_test_image(2);
            img->resize_canvas(k_size + change, Image::CanvasAnchor(anchor));

            const int2 size = k_size + change;
            REQUIRE(img->size() == size);
            CHECK(img->data_window == Box2i{int2{0}, size});
            CHECK(img->display_window == img->data_window);

            for (int c = 0; c < 2; ++c)
            {
                CHECK(img->channels[size_t(c)].size() == size);
                for (int y = 0; y < size.y; ++y)
                    for (int x = 0; x < size.x; ++x)
                    {
                        CAPTURE(c);
                        CAPTURE(x);
                        CAPTURE(y);
                        const int2 from = int2{x, y} - offset;
                        CHECK(img->channels[size_t(c)](x, y) ==
                              (Box2i{int2{0}, k_size}.contains(from) ? expected(c, from.x, from.y) : 0.f));
                    }
            }
        }
}

TEST_CASE("Reducing keeps each channel's light, and resizes every channel and both windows together")
{
    // under a point-sampled reduction a lone bright sample lands between the output samples and vanishes;
    // filtering spreads it, so the total survives. A different sample in each channel, so a channel resampled
    // from another's samples, or left at its old size, shows.
    auto img               = std::make_shared<Image>(int2{16, 12}, 2);
    img->channels[0](7, 7) = 64.f;
    img->channels[1](2, 9) = 32.f;
    img->finalize();
    // a display window smaller than the data, which a resample replaces with the new whole image
    img->display_window = Box2i{int2{1, 1}, int2{9, 5}};

    // to the size it already has, a resample moves and spreads nothing
    const auto unchanged = samples(img);
    img->resample(int2{16, 12});
    CHECK(samples(img) == unchanged);

    img->resample(int2{4, 3});

    REQUIRE(img->size() == int2{4, 3});
    CHECK(img->data_window == Box2i{int2{0}, int2{4, 3}});
    CHECK(img->display_window == img->data_window);

    const float totals[] = {64.f, 32.f};
    for (int c = 0; c < 2; ++c)
    {
        CAPTURE(c);
        REQUIRE(img->channels[size_t(c)].size() == int2{4, 3});

        double total = 0.0;
        for (int i = 0; i < img->channels[size_t(c)].num_elements(); ++i) total += double(img->channels[size_t(c)](i));

        // each output sample now stands for sixteen input ones
        CHECK(total * 16.0 == doctest::Approx(double(totals[c])).epsilon(0.05));
    }
}

TEST_CASE("Enlarging interpolates between the samples it has")
{
    auto  img = std::make_shared<Image>(int2{2, 1}, 1);
    auto &ch  = img->channels[0];
    ch(0, 0)  = 0.f;
    ch(1, 0)  = 1.f;
    img->finalize();

    img->resample(int2{8, 1});

    REQUIRE(img->size() == int2{8, 1});
    const auto &out = img->channels[0];

    // Rising from one original to the other, but not bounded by them: a filter good enough to enlarge
    // without blurring overshoots slightly either side of a step.
    for (int x = 1; x < 8; ++x)
    {
        CAPTURE(x);
        CHECK(out(x, 0) >= out(x - 1, 0));
    }
    CHECK(out(0, 0) < 0.2f);
    CHECK(out(7, 0) > 0.8f);
}

TEST_CASE("An edit of the color metadata undoes as one entry, however many frames it spans")
{
    // The Colorspace panel's edits reinterpret the pixels without touching them, a frame at a time while a widget is
    // dragged; the edit is one entry from where it began to where it ends, and taking it back restores every field
    auto img            = make_test_image();
    img->chromaticities = gamut_chromaticities(ColorGamut_sRGB_BT709);
    img->compute_color_transform();
    img->metadata["color profile"] = "as loaded";
    const auto original            = ColorMetadata::of(*img);
    REQUIRE(matches_original(img));

    ColorMetadataEdit edit;
    // what one frame of the panel does to the image, while a widget is active or once it lets go
    const auto frame = [&](const std::function<void()> &change, bool editing)
    {
        edit.begin(*img);
        if (change)
            change();
        edit.end(*img, editing);
    };
    const auto move_white = [&](float2 white)
    {
        img->chromaticities->white = white;
        img->white_point           = WhitePoint_Custom;
        img->compute_color_transform();
        img->metadata["color profile"] = "edited";
    };

    frame({}, false);
    CHECK(img->history.size() == 0); //< nothing changed

    // a drag across three frames, released on the last
    frame([&] { move_white(float2{0.32f, 0.33f}); }, true);
    frame([&] { move_white(float2{0.33f, 0.34f}); }, true);
    CHECK(img->history.size() == 0); //< still being dragged
    frame([&] { move_white(float2{0.34f, 0.35f}); }, false);
    REQUIRE(img->history.size() == 1);
    const auto edited = ColorMetadata::of(*img);
    CHECK(edited != original);

    CHECK(img->history.undo(*img));
    CHECK(ColorMetadata::of(*img) == original);
    CHECK(img->history.redo(*img));
    CHECK(ColorMetadata::of(*img) == edited);
    CHECK(matches_original(img)); //< and no pixel moved

    // a drag that ends where it began is no edit
    frame([&] { move_white(float2{0.30f, 0.30f}); }, true);
    frame([&] { edited.apply_to(*img); }, false);
    CHECK(img->history.size() == 1);
}

TEST_CASE("An annotation edit is one undo entry among the others and leaves the image unmodified")
{
    auto img = make_test_image();

    // the first call only stores the current annotations, and a call with no change records nothing
    CHECK_FALSE(record_annotation_edit(*img));
    CHECK_FALSE(record_annotation_edit(*img));
    CHECK(img->history.size() == 0);

    // each edit with its expected undo name
    Annotation box;
    box.points = {float2{1.f, 2.f}, float2{30.f, 40.f}};
    Annotation line = box;
    line.shape      = Annotation::Shape::Line;

    struct Step
    {
        const char                               *name;
        std::function<void(std::vector<Annotation> &)> edit;
    };
    const Step steps[] = {
        {"Add annotation", [&](auto &list) { list.push_back(box); }},
        {"Edit rectangle", [](auto &list) { list[0].points[1] = float2{50.f, 60.f}; }},
        {"Edit rectangle", [](auto &list) { list[0].visible = false; }},
        {"Convert annotation to path", [](auto &list) { list[0] = to_path(list[0]); }},
        {"Convert path to shape", [](auto &list) { list[0].whole = true; }},
        {"Edit shape", [](auto &list) { list[0].angle = 0.5f; }},
        {"Convert annotation to path", [](auto &list) { list[0] = to_path(list[0]); }},
        {"Add annotation", [&](auto &list) { list.push_back(line); }},
        {"Reorder annotations", [](auto &list) { std::swap(list[0], list[1]); }},
        {"Edit annotations", [](auto &list) { list[0].stroke_width = list[1].stroke_width = 9.f; }},
        {"Delete annotation", [](auto &list) { list.erase(list.begin()); }},
    };
    std::vector<std::vector<Annotation>> states{img->annotations};
    for (const Step &step : steps)
    {
        CAPTURE(step.name);
        step.edit(img->annotations);
        CHECK(record_annotation_edit(*img));
        CHECK(img->history.undo_name() == step.name);
        CHECK_FALSE(img->history.is_modified());
        states.push_back(img->annotations);
    }
    CHECK(img->history.size() == int(std::size(steps)));

    // We undo every edit and redo them all. Each step restores the matching state, and
    // record_annotation_edit() records no new edit.
    for (int i = int(std::size(steps)) - 1; i >= 0; --i)
    {
        REQUIRE(img->history.undo(*img));
        CHECK(img->annotations == states[size_t(i)]);
        CHECK_FALSE(record_annotation_edit(*img));
    }
    for (size_t i = 1; i < states.size(); ++i)
    {
        REQUIRE(img->history.redo(*img));
        CHECK(img->annotations == states[i]);
        CHECK_FALSE(record_annotation_edit(*img));
    }
    CHECK(matches_original(img));

    // an edit recorded with an explicit name uses that name
    img->annotations[0].stroke_width = 3.f;
    REQUIRE(record_annotation_edit(*img, "Simplify path"));
    CHECK(img->history.undo_name() == "Simplify path");
    REQUIRE(img->history.undo(*img));

    // changed_annotation() finds the one annotation a step changed or restored: one inserted anywhere in the
    // list, or one altered. It returns -1 when several changed or one was removed.
    const std::vector<Annotation> two{box, line};
    Annotation                    third = line;
    third.stroke_width                 = 11.f;
    CHECK(changed_annotation(two, {third, box, line}) == 0);
    CHECK(changed_annotation(two, {box, third, line}) == 1);
    CHECK(changed_annotation(two, {box, line, third}) == 2);
    CHECK(changed_annotation(two, {box, third}) == 1);
    CHECK(changed_annotation(two, two) == -1);
    CHECK(changed_annotation(two, {third, third}) == -1);
    CHECK(changed_annotation(two, {box}) == -1);
    CHECK(changed_annotation(two, {third, line, box}) == -1);

    // Only an edit of the pixels marks the image modified, wherever it sits in the history. Once it is undone,
    // the image matches its file again, whatever its annotations.
    img->history.add(std::make_unique<LambdaUndo>(
        "Pixels", [](Image &) {}, [](Image &) {}));
    CHECK(img->history.is_modified());
    img->annotations.clear();
    REQUIRE(record_annotation_edit(*img));
    CHECK(img->history.is_modified());
    REQUIRE(img->history.undo(*img));
    CHECK(img->history.is_modified());
    REQUIRE(img->history.undo(*img));
    CHECK_FALSE(img->history.is_modified());
    CHECK(img->history.redo_changes_pixels());
    CHECK_FALSE(img->history.undo_changes_pixels());
}
