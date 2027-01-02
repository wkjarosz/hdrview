/** \file test_gui_view.cpp
    \author Wojciech Jarosz

    View-menu actions (zoom, the toggles, the exposure and gamma steps, the tonemap reset) and the toolbar's
    exposure slider, the status bar's log button, hiding all windows, and the background's menu.
*/

#include "app.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"
#include "test_gui_registry.h"
#include "theme.h"

#include <hello_imgui/hello_imgui.h>
#include <hello_imgui/hello_imgui_theme.h>
#include <imgui_touch/imgui_touch.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"
#include "imgui_test_engine/imgui_te_internal.h"

#include "test_gui_support.h"

using namespace hdrview_test;

namespace
{

ImVec2 display_size() { return ImGui::GetMainViewport()->Size; }

void resize_display(ImGuiTestContext *ctx, ImVec2 size)
{
    on_main_thread(ctx, [=] { HelloImGui::ChangeWindowSize({int(size.x), int(size.y)}); });
    wait_until(ctx, [&] { return display_size().x == size.x && display_size().y == size.y; });
    ctx->Yield(4);
}

/// The command palette on a touch screen, where the mouse plays the finger.
struct TouchPalette
{
    ImGuiTestContext    *ctx;
    ImGuiTouchScrollMode mode_before = ImGuiTouch::GetConfig().ScrollMode;
    bool                &open        = *hdrview()->action("Command palette...").p_selected;

    explicit TouchPalette(ImGuiTestContext *c) : ctx(c)
    { ImGuiTouch::GetConfig().ScrollMode = ImGuiTouchScrollMode_Always; }
    ~TouchPalette() { ImGuiTouch::GetConfig().ScrollMode = mode_before; }

    ImGuiWindow *window() const { return ctx->WindowInfo("//Command palette...", ImGuiTestOpFlags_NoError).Window; }
    bool         is_open() const { return window() && window()->Active; }

    /// Opens the palette, types the filter, and returns the list, which is the only child window.
    const ImGuiWindow *open_list(const char *filter)
    {
        open = true;
        ctx->Yield(4);
        ctx->KeyChars(filter);
        ctx->Yield(4);
        return is_open() && !window()->DC.ChildWindows.empty() ? window()->DC.ChildWindows[0] : nullptr;
    }

    void close()
    {
        open = false;
        ctx->PopupCloseAll();
        ctx->Yield(2);
    }

    /// Ends a press below the list, where it runs nothing.
    void release_outside(const ImGuiWindow *list)
    {
        ctx->MouseTeleportToPos(float2(list->Rect().Max) + ImGui::GetFontSize() * float2(2.f, 8.f));
        ctx->Yield(2);
        ctx->MouseUp();
    }
};

} // namespace

void RegisterTests_View(ImGuiTestEngine *engine)
{
    // "Zoom in"/"Zoom out" step between adjacent powers of two, from fractional zooms as well as exact
    // ones: fitting to the window and the scroll wheel both leave the zoom between two stops
    ImGuiTest *t = IM_REGISTER_TEST(engine, "view", "zoom_steps_between_powers_of_two");
    t->TestFunc  = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), );
        ctx->SetRef("##MainMenuBar");

        ctx->MenuClick("View/100%");
        IM_CHECK_EQ(hdrview()->zoom_level(), 0.f);
        const float one_to_one = hdrview()->zoom();

        // the menu items reach the steps the loop below holds to their stops
        ctx->MenuClick("View/Zoom in");
        IM_CHECK_EQ(hdrview()->zoom(), 2.f * one_to_one);
        ctx->MenuClick("View/Zoom out");
        IM_CHECK_EQ(hdrview()->zoom(), one_to_one);

        // every start, exact or not, lands on the stop next to it, and one step back returns to the
        // interval it came from
        for (float from : {0.25f, 0.5f, 1.f, 2.f, 4.f, 0.75f, 1.5f, 2.3f, 3.f, 6.9f})
        {
            IM_CHECK_SILENT(from >= HDRViewApp::MIN_ZOOM && from <= HDRViewApp::MAX_ZOOM);
            const float above = std::exp2(std::floor(std::log2(from)) + 1.f);
            const float below = std::exp2(std::ceil(std::log2(from)) - 1.f);

            hdrview()->set_zoom(from);
            hdrview()->zoom_in();
            IM_CHECK_EQ(hdrview()->zoom(), above);
            hdrview()->zoom_out();
            IM_CHECK_EQ(hdrview()->zoom(), 0.5f * above);

            hdrview()->set_zoom(from);
            hdrview()->zoom_out();
            IM_CHECK_EQ(hdrview()->zoom(), below);
            hdrview()->zoom_in();
            IM_CHECK_EQ(hdrview()->zoom(), 2.f * below);
        }

        ctx->MenuClick("View/100%");
    };

    /*
        Every toggle the View menu offers flips its own setting and no other, and a second click puts it back; each
        stepper moves its own setting by its step, and its counterpart takes the step back; and Reset tonemapping puts
        the tonemapping back however it was left. The whole state is compared each time, so an item wired to the wrong
        setting fails as surely as one wired to none.
    */
    t           = IM_REGISTER_TEST(engine, "view", "each view menu item changes its own setting and no other");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), );
        auto *app = hdrview();

        std::vector<std::string> toggles{"Auto fit display window",
                                         "Auto fit data window",
                                         "Auto fit selection",
                                         "Auto fill display window",
                                         "Auto fill data window",
                                         "Auto fill selection",
                                         "Mirror view horizontally",
                                         "Mirror view vertically",
                                         "Draw pixel grid",
                                         "Draw pixel values",
                                         "Draw data window",
                                         "Draw display window",
                                         "Dither"};
        // offered, and enabled, only on a display that supports HDR
        if (app->action("Clamp to LDR").enabled())
            toggles.push_back("Clamp to LDR");

        // The automatic fits and fills exclude one another, so we turn each one on while the others are off, and
        // restore them all at the end. Those of the selection are enabled only while there is one.
        constexpr int num_fits = 6;
        bool          fits[num_fits];
        for (int i = 0; i < num_fits; ++i)
        {
            fits[i]                             = *app->action(toggles[i]).p_selected;
            *app->action(toggles[i]).p_selected = false;
        }
        app->set_selection(Box2i{app->current_image()->data_window.min, app->current_image()->data_window.min + 8});
        app->tonemap()  = Tonemap_Gamma;
        app->exposure() = app->exposure_live() = 0.f;
        app->gamma() = app->gamma_live() = 1.f;
        OnExit restore{[ctx, app, &toggles, &fits]
                       {
                           reset_view_controls(ctx);
                           hdrview()->tonemap() = Tonemap_Gamma;
                           for (int i = 0; i < num_fits; ++i) *app->action(toggles[i]).p_selected = fits[i];
                       }};

        struct State
        {
            std::vector<bool> on;
            float             exposure, offset, gamma;
            int               tonemap;
        };
        auto state = [&]
        {
            State s{{}, app->exposure(), app->offset(), app->gamma(), int(app->tonemap())};
            for (const auto &name : toggles) s.on.push_back(*app->action(name).p_selected);
            return s;
        };
        auto check = [&](const State &want)
        {
            const State s = state();
            IM_CHECK(s.on == want.on);
            IM_CHECK_LT(std::abs(s.exposure - want.exposure), 1e-6f);
            IM_CHECK_LT(std::abs(s.offset - want.offset), 1e-6f);
            IM_CHECK_LT(std::abs(s.gamma - want.gamma), 1e-6f);
            IM_CHECK_EQ(s.tonemap, want.tonemap);
        };
        ctx->SetRef("##MainMenuBar");

        for (size_t i = 0; i < toggles.size(); ++i)
        {
            ctx->LogInfo("%s", toggles[i].c_str());
            IM_CHECK(app->action(toggles[i]).enabled());
            const State before  = state();
            State       flipped = before;
            flipped.on[i]       = !flipped.on[i];

            const char       *submenu = i >= num_fits ? "" : i < num_fits / 2 ? "Fit/" : "Fill/";
            const std::string item    = "View/" + std::string(submenu) + toggles[i];
            ctx->MenuClick(item.c_str());
            check(flipped);
            ctx->MenuClick(item.c_str());
            check(before);
        }

        // the steppers, each undone by its counterpart; the gamma steps in the Gamma tonemap, where it is a gamma
        struct Step
        {
            const char *up, *down;
            float State::*field;
            float         by;
        };
        for (const Step &step : {Step{"View/Increase exposure", "View/Decrease exposure", &State::exposure, 0.25f},
                                 Step{"View/Increase gamma\\/Next colormap", "View/Decrease gamma\\/Previous colormap",
                                      &State::gamma, 0.02f}})
        {
            ctx->LogInfo("%s", step.up);
            const State before = state();
            State       up     = before;
            up.*step.field += step.by;
            ctx->MenuClick(step.up);
            check(up);
            ctx->MenuClick(step.down);
            check(before);
        }

        // and the reset, from everything it resets moved, leaving the toggles alone
        const State before = state();
        app->exposure()    = 1.5f;
        app->offset()      = 0.3f;
        app->gamma()       = 2.2f;
        app->tonemap()     = Tonemap_FalseColor;
        ctx->MenuClick("View/Reset tonemapping");
        check(State{before.on, 0.f, 0.f, 1.f, int(Tonemap_Gamma)});
    };

    t           = IM_REGISTER_TEST(engine, "view", "the exposure slider sets the exposure");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), );
        OnExit restore{[ctx] { reset_view_controls(ctx); }};

        // the exposure slider lives in the top edge toolbar, its own floating window whose internal name is
        // baked into Hello ImGui (docking_details.cpp: "##" + EdgeToolbarTypeName(Top) + "_2123243").
        // Addressing it directly lets Test Engine bring it to front before interacting with the item.
        const float target_exposure = 2.5f;
        ctx->SetRef("##Top_2123243");
        ctx->ItemInputValue("##ExposureSlider", target_exposure);
        IM_CHECK_EQ(hdrview()->exposure(), target_exposure);
    };

    // Every theme loads from its saved name and has some color to use as its accent.
    t           = IM_REGISTER_TEST(engine, "view", "every theme loads by its name and has an accent color");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        std::string errors;
        on_main_thread(ctx,
                       [&errors]
                       {
                           const ImGuiStyle style      = ImGui::GetStyle();
                           const auto       check_name = [&errors](const std::string &name, const json &j, int theme)
                           {
                               Theme loaded;
                               loaded.load(j);
                               if (!(loaded == theme))
                                   errors += name + " loads as " + loaded.name() + "\n";
                           };
                           for (int theme = Theme::LIGHT_THEME; theme < ImGuiTheme::ImGuiTheme_Count; ++theme)
                           {
                               Theme saved;
                               saved.set(theme);
                               json j;
                               saved.save(j);
                               check_name(saved.name(), j, theme);
                               const ImVec4 c = ImGui::AccentColor();
                               if (std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) < 0.05f)
                                   errors += std::string(saved.name()) + " has a gray accent\n";
                           }
                           // the blue theme also loads by its shorter name
                           check_name("HDRView dark", json{{"theme", "HDRView dark"}}, Theme::DARK_THEME);
                           // a settings file may name a theme that only another version has
                           check_name("An unknown theme", json{{"theme", "No such theme"}}, Theme::DARK_THEME);
                           ImGui::GetStyle() = style;
                       });
        IM_CHECK_STR_EQ(errors.c_str(), "");
    };

    // The status bar's log button shows and hides the Log window, and an unseen warning beside it opens the window
    t           = IM_REGISTER_TEST(engine, "view", "the status bar shows and hides the log");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto        *params  = HelloImGui::GetRunnerParams();
        auto        *log     = params->dockingParams.dockableWindowOfName("Log");
        bool        &bar     = params->imGuiWindowParams.showStatusBar;
        const bool   had_bar = bar, had_log = log->isVisible;
        const OnExit restore{[&]
                             {
                                 bar            = had_bar;
                                 log->isVisible = had_log;
                             }};
        bar            = true;
        log->isVisible = false;
        ctx->Yield(3);

        const char *button = "//StatusBar/" ICON_MY_LOG_WINDOW "##log_badge";
        ctx->ItemClick(button);
        ctx->Yield(2);
        IM_CHECK(log->isVisible);
        ctx->ItemClick(button);
        ctx->Yield(2);
        IM_CHECK(!log->isVisible);

        // the tests do not attach the window's sink to the logger
        ImGui::GlobalSpdLogWindow().sink()->log(
            spdlog::details::log_msg("", spdlog::level::warn, "A warning from the status bar test"));
        ctx->Yield(3);
        ctx->ItemClick("//StatusBar/###log_message");
        ctx->Yield(3);
        IM_CHECK(log->isVisible);
        IM_CHECK(!ctx->ItemExists("//StatusBar/###log_message"));
    };

    // Tab hides and shows the windows. The Highlights window reopens only if hiding closed it, since otherwise the
    // toolbar's button shows its settings.
    t           = IM_REGISTER_TEST(engine, "view", "hiding and showing all windows leaves a closed Highlights closed");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto             &windows    = HelloImGui::GetRunnerParams()->dockingParams.dockableWindows;
        auto             *highlights = HelloImGui::GetRunnerParams()->dockingParams.dockableWindowOfName("Highlights");
        std::vector<bool> before;
        for (const auto &w : windows) before.push_back(w.isVisible);
        const OnExit restore{[&]
                             {
                                 for (size_t i = 0; i < windows.size(); ++i) windows[i].isVisible = before[i];
                             }};
        const auto   others_are = [&](bool visible)
        {
            return std::all_of(windows.begin(), windows.end(), [&](const HelloImGui::DockableWindow &w)
                               { return !w.canBeClosed || &w == highlights || w.isVisible == visible; });
        };

        for (ImGuiKeyChord key : {ImGuiKeyChord(ImGuiKey_Tab), ImGuiMod_Shift | ImGuiKey_Tab})
            for (bool open : {false, true})
            {
                for (auto &w : windows) w.isVisible = true;
                highlights->isVisible = open;
                ctx->Yield(3);
                ctx->KeyPress(key);
                ctx->Yield(3);
                IM_CHECK(others_are(false));
                IM_CHECK(!highlights->isVisible);
                ctx->KeyPress(key);
                ctx->Yield(3);
                IM_CHECK(others_are(true));
                IM_CHECK_EQ(highlights->isVisible, open);
            }
    };

    // A right click beside the image opens the background's menu, except on an annotation, which has its own
    t           = IM_REGISTER_TEST(engine, "view", "a right click on the background changes its color");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), );
        auto                *app   = hdrview();
        const auto           img   = app->current_image();
        const float2         size  = app->viewport_size();
        const float2         empty = app->app_pos_at_vp_pos(size - 30.f);
        const BackgroundMode mode  = app->background_mode();
        const float          red   = app->background_color().x;

        const auto right_click = [&](float2 at)
        {
            ctx->MouseMoveToPos(ImVec2(at));
            ctx->MouseClick(ImGuiMouseButton_Right);
            ctx->Yield(2);
        };
        const auto is_open = [&](const char *item)
        { return ctx->ItemExists((std::string("//$FOCUSED/") + item).c_str()); };

        right_click(app->app_pos_at_pixel(float2(img->display_window.min) + 1.f));
        IM_CHECK(!is_open("Light checker"));

        right_click(empty);
        ctx->ItemClick("//$FOCUSED/Light checker");
        ctx->Yield(2);
        IM_CHECK_EQ(app->background_mode(), int(BackgroundMode_Light_Checker));

        right_click(empty);
        ctx->ItemInputValue("//$FOCUSED/##Custom background color/##X", 0.75f);
        ctx->Yield(2);
        IM_CHECK_EQ(app->background_mode(), int(BackgroundMode_Custom_Color));
        IM_CHECK_EQ(app->background_color().x, 0.75f);
        ctx->ItemInputValue("//$FOCUSED/##Custom background color/##X", red);
        const char *const names[] = {"Black", "White", "Dark checker", "Light checker", "Custom color"};
        ctx->ItemClick((std::string("//$FOCUSED/") + names[mode]).c_str());
        ctx->Yield(2);
        IM_CHECK_EQ(app->background_mode(), mode);

        auto        &tool = app->toolbox().mode;
        const OnExit restore{[&tool, before = tool] { tool = before; }};
        tool = MouseMode_Annotate;
        Annotation line;
        line.shape  = Annotation::Shape::Line;
        line.points = {app->pixel_at_app_pos(empty - 20.f), app->pixel_at_app_pos(empty + 20.f)};
        img->annotations.push_back(line);
        ctx->Yield(2);
        right_click(empty);
        IM_CHECK(!is_open("Light checker"));
        IM_CHECK(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
    };

    // Filtering the options of a two-step command finds the option typed. The second theme is the default, so the
    // tests that follow start from it.
    t           = IM_REGISTER_TEST(engine, "view", "the command palette filters a command's options");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        for (int theme : {Theme::MODO_LIGHT_THEME, Theme::DARK_THEME})
        {
            const auto accent_and_background = []
            {
                return std::array{ImGui::GetStyle().Colors[ImGuiCol_ButtonActive],
                                  ImGui::GetStyle().Colors[ImGuiCol_WindowBg]};
            };
            std::array<ImVec4, 2> expected;
            on_main_thread(ctx,
                           [&]
                           {
                               const ImGuiStyle style = ImGui::GetStyle();
                               Theme            t;
                               t.set(theme);
                               expected          = accent_and_background();
                               ImGui::GetStyle() = style;
                           });

            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("Windows/Command palette...");
            ctx->SetRef("");
            for (const char *text : {"Set theme", Theme::name(theme)})
            {
                ctx->KeyChars(text);
                ctx->Yield(2);
                ctx->KeyPress(ImGuiKey_Enter);
                ctx->Yield(3);
            }
            wait_until(ctx, [] { return !*hdrview()->action("Command palette...").p_selected; });

            const auto found = accent_and_background();
            for (size_t i = 0; i < found.size(); ++i) IM_CHECK(float4(found[i]) == float4(expected[i]));
        }
    };

    // Backspace returns from a command's prompt to the filter text and highlighted item it was started from, and
    // Escape dismisses the palette from any step
    t           = IM_REGISTER_TEST(engine, "view", "the command palette goes back a step");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        const auto press = [ctx](ImGuiKey key)
        {
            ctx->KeyPress(key);
            ctx->Yield(3);
        };
        const auto type = [ctx](const char *text)
        {
            ctx->KeyChars(text);
            ctx->Yield(3);
        };
        const auto is_open = [] { return *hdrview()->action("Command palette...").p_selected; };
        const auto open    = [ctx]
        {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("Windows/Command palette...");
            ctx->SetRef("");
            ctx->Yield(3);
        };
        const auto filter    = [ctx] { return std::string(ctx->UiContext->InputTextState.TextA.Data); };
        const auto prompting = [ctx]
        { return ctx->ItemExists("//Command palette.../**/" ICON_MY_KEY_BACKSPACE " to go back"); };

        // from a filtered list
        open();
        type("Set theme");
        IM_CHECK(!prompting());
        press(ImGuiKey_Enter);
        IM_CHECK(prompting());
        type("ab");
        press(ImGuiKey_Backspace);
        press(ImGuiKey_Backspace);
        IM_CHECK(prompting()); // these two deleted the text
        press(ImGuiKey_Backspace);
        IM_CHECK(!prompting());
        IM_CHECK_STR_EQ(filter().c_str(), "Set theme");

        // the default theme, so that running the command changes nothing but its place at the top of the list
        press(ImGuiKey_Enter);
        type(Theme::name(Theme::DARK_THEME));
        press(ImGuiKey_Enter);
        IM_CHECK(!is_open());

        // From an item reached with the arrow keys: running another command twice leaves its state alone and puts it
        // above "Set theme", the only one of the two that prompts.
        for (int i = 0; i < 2; ++i)
        {
            open();
            type("Show Log window");
            press(ImGuiKey_Enter);
            IM_CHECK(!is_open());
        }
        open();
        press(ImGuiKey_DownArrow);
        press(ImGuiKey_Enter);
        IM_CHECK(prompting());
        press(ImGuiKey_DownArrow);
        press(ImGuiKey_Backspace);
        IM_CHECK(!prompting());
        press(ImGuiKey_Enter);
        IM_CHECK(prompting());
        press(ImGuiKey_Escape);
        IM_CHECK(!is_open());

#if HDRVIEW_ENABLE_IPC
        // a number field starts with its value selected, so the first press clears it
        open();
        type("Set image update port");
        press(ImGuiKey_Enter);
        press(ImGuiKey_Backspace);
        IM_CHECK(prompting());
        press(ImGuiKey_Backspace);
        IM_CHECK(!prompting());
        IM_CHECK_STR_EQ(filter().c_str(), "Set image update port");
        press(ImGuiKey_Escape);
        IM_CHECK(!is_open());
#endif
    };

    // the command palette fits in a window as narrow as a phone held upright, and so do its items
    t           = IM_REGISTER_TEST(engine, "view", "command_palette_fits_narrow_window");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        const ImVec2 before = display_size();

        resize_display(ctx, {375, 667});
        bool &open = *hdrview()->action("Command palette...").p_selected;
        open       = true;
        ctx->Yield(4);
        const ImGuiWindow *w    = ctx->WindowInfo("//Command palette...").Window;
        const ImRect       rect = w ? w->Rect() : ImRect{};
        const ImVec2       size = display_size();
        // the list is the palette's only child window
        const ImGuiWindow *list     = w && !w->DC.ChildWindows.empty() ? w->DC.ChildWindows[0] : nullptr;
        const float        overflow = list ? list->ScrollMax.x : -1.f;
        float              right    = 0.f;
        if (list)
            for (const ImDrawVert &v : list->DrawList->VtxBuffer) right = std::max(right, v.pos.x);
        const float list_right = list ? list->Rect().Max.x : 0.f;

        open = false;
        ctx->PopupCloseAll();
        ctx->Yield(2);
        resize_display(ctx, before);

        IM_CHECK(w != nullptr);
        IM_CHECK_EQ(int(size.x), 375);
        IM_CHECK_GE(rect.Min.x, 0.f);
        IM_CHECK_LE(rect.Max.x, size.x);
        IM_CHECK_EQ(overflow, 0.f);
        IM_CHECK_LE(right, list_right);
    };

    // the command palette highlights the item under the mouse, and only that one, in the same frame as the mouse moves
    t           = IM_REGISTER_TEST(engine, "view", "command_palette_hover");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        bool &open = *hdrview()->action("Command palette...").p_selected;
        open       = true;
        ctx->Yield(6);
        const ImGuiWindow *w = ctx->WindowInfo("//Command palette...").Window;
        IM_CHECK_RETV(w != nullptr && w->DC.ChildWindows.Size == 1, );
        const ImGuiWindow *list = w->DC.ChildWindows[0];

        const float row   = ImGui::GetTextLineHeightWithSpacing();
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_HeaderHovered);
        ctx->MouseTeleportToPos(list->InnerRect.GetCenter());
        ctx->Yield(2);
        // we move in both directions, because the items are drawn from top to bottom, and test both ends of an item
        int wrong = 0;
        for (float y : {1.1f, 4.9f, 2.1f, 7.9f, 7.1f, 3.5f, 0.5f})
        {
            const ImVec2 mouse         = {list->InnerRect.GetCenter().x, list->DC.CursorStartPos.y + (y - 0.1f) * row};
            ctx->Inputs->MousePosValue = mouse;
            ctx->Yield();
            float top = FLT_MAX, bottom = -FLT_MAX;
            for (const ImDrawVert &v : list->DrawList->VtxBuffer)
                if (v.col == color)
                {
                    top    = std::min(top, v.pos.y);
                    bottom = std::max(bottom, v.pos.y);
                }
            wrong += !(top <= mouse.y && mouse.y <= bottom && bottom - top < 1.5f * row);
        }
        open = false;
        ctx->PopupCloseAll();
        ctx->Yield(2);

        IM_CHECK_EQ(wrong, 0);
    };

    // in every frame while the user drags the command palette, its bottom edge stays in place, only its list has a
    // scrollbar, and it stops at the top of the viewport
    t           = IM_REGISTER_TEST(engine, "view", "command_palette_drag");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        bool &open = *hdrview()->action("Command palette...").p_selected;
        open       = true;
        ctx->Yield(4);
        const ImGuiWindow *w = ctx->WindowInfo("//Command palette...").Window;
        IM_CHECK_RETV(w != nullptr, );

        const float  bottom = w->Rect().Max.y, top = w->Pos.y;
        const float2 grip  = float2(w->Pos) + 2.f; // in the padding, which has no item
        float        error = 0.f, lowest = top, highest = top;
        bool         scrollbar = false;
        ctx->MouseTeleportToPos(grip);
        ctx->Yield(2);
        ctx->MouseDown();
        ctx->Yield(2);
        for (float y : {20.f, 60.f, 100.f, 70.f, 10.f, -top - 50.f, 10.f})
        {
            // MouseTeleportToPos() also runs a frame, which would hide a delay of one frame
            ctx->Inputs->MousePosValue = grip + float2(0.f, y);
            for (int i = 0; i < 3; ++i)
            {
                ctx->Yield();
                error   = std::max(error, std::abs(w->Rect().Max.y - bottom));
                lowest  = std::max(lowest, w->Pos.y);
                highest = std::min(highest, w->Pos.y);
                scrollbar |= w->ScrollbarY;
            }
        }
        ctx->MouseUp();
        open = false;
        ctx->PopupCloseAll();
        ctx->Yield(2);

        IM_CHECK_EQ(lowest, top + 100.f);
        IM_CHECK_LE(error, 1.f);
        IM_CHECK(!scrollbar);
        IM_CHECK_EQ(highest, ImGui::GetMainViewport()->Pos.y);
    };

    // an open dialog stays centered when the app's window changes size, as when a phone is rotated
    t           = IM_REGISTER_TEST(engine, "view", "dialogs_stay_centered");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        const ImVec2 before = display_size();
        for (const auto &[action_name, title] :
             {std::pair{"Command palette...", "//Command palette..."}, {"Reset settings...", "//Reset settings"}})
        {
            resize_display(ctx, {375, 667});
            auto &action = hdrview()->action(action_name);
            action.callback();
            if (action.p_selected)
                *action.p_selected = true;
            ctx->Yield(4);

            resize_display(ctx, {667, 375});
            const ImGuiWindow *w    = ctx->WindowInfo(title, ImGuiTestOpFlags_NoError).Window;
            const bool         open = w && w->Active;
            const ImRect       rect = w ? w->Rect() : ImRect{};
            const ImVec2       size = display_size();

            if (action.p_selected)
                *action.p_selected = false;
            ctx->PopupCloseAll();
            resize_display(ctx, before);

            IM_CHECK(open);
            IM_CHECK_LE(std::abs(rect.GetCenter().x - 0.5f * size.x), 1.f);
            IM_CHECK_LE(rect.Max.y, size.y);
        }
    };

    // With a phone's keyboard open, when the touch layer scrolls to keep the text in view: the command palette ends
    // above the keyboard, a swipe scrolls its list without running the command under the finger when it lifts, and an
    // item that a finger holds stays under it.
    t           = IM_REGISTER_TEST(engine, "view", "command_palette_swipe");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), ); // a command that needs an image is only listed with one

        TouchPalette palette{ctx};
        const float  em           = ImGui::GetFontSize();
        const float  keyboard_top = display_size().y - 15.f * em;
        ImGuiTouch::SetKeyboardInsets({0.f, 15.f * em});

        float bottom = FLT_MAX, scroll = 0.f, moved = 0.f;
        bool  kept = false, held = false;
        if (const auto *list = palette.open_list(""))
        {
            bottom = palette.window()->Rect().Max.y;

            const float2 center = list->Rect().GetCenter();
            ctx->MouseTeleportToPos(center);
            ctx->MouseDown();
            for (int i = 1; i <= 5; ++i)
            {
                ctx->MouseTeleportToPos(center - float2(0.f, i * em));
                ctx->Yield(2);
            }
            ctx->MouseUp();
            ctx->Yield(4);
            scroll = list->Scroll.y;
            kept   = palette.is_open();

            ctx->MouseTeleportToPos(center);
            ctx->MouseDown();
            const float y = list->Scroll.y; // the press ends the momentum of the swipe
            // the touch layer passes a press on to the item once it lasts longer than a tap
            held  = wait_until(ctx, [&] { return ImGui::GetIO().MouseDownDuration[0] > 0.5f; });
            moved = list->Scroll.y - y;
            palette.release_outside(list);
            ctx->Yield(4);
        }
        palette.close();
        ImGuiTouch::SetKeyboardInsets({});

        IM_CHECK_LE(bottom, keyboard_top);
        IM_CHECK_GE(scroll, 4.9f * em); // as far as the finger moved, or farther with inertia
        IM_CHECK(kept);
        IM_CHECK(held);
        IM_CHECK_EQ(moved, 0.f);
    };

    // a tap on an item of the command palette runs its command, and a press that ends elsewhere leaves the filter's
    // text and focus, so that typing continues it
    t           = IM_REGISTER_TEST(engine, "view", "command_palette_tap");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), );

        TouchPalette palette{ctx};
        const float2 first_item = ImGui::GetFontSize() * float2(5.f, 1.2f); // from the corner of the list

        const float zoom = hdrview()->zoom_level();
        bool        ran  = false;
        if (const auto *list = palette.open_list("Zoom in"))
        {
            ctx->MouseTeleportToPos(float2(list->Rect().Min) + first_item);
            ctx->MouseClick();
            ctx->Yield(6);
            ran = !palette.is_open() && hdrview()->zoom_level() != zoom;
        }
        palette.close();

        const float zoom_before = hdrview()->zoom_level();
        bool        typed = false, wants_text = false;
        if (const auto *list = palette.open_list("Zoom "))
        {
            ctx->MouseTeleportToPos(float2(list->Rect().Min) + first_item);
            ctx->MouseDown();
            ctx->Yield(2);
            wants_text = ImGui::GetIO().WantTextInput;
            palette.release_outside(list);
            ctx->Yield(10);
            ctx->KeyChars("in");
            ctx->Yield(2);
            ctx->KeyPress(ImGuiKey_Enter);
            ctx->Yield(6);
            typed = !palette.is_open() && hdrview()->zoom_level() > zoom_before;
        }
        palette.close();

        IM_CHECK(ran);
        IM_CHECK(wants_text);
        IM_CHECK(typed);
    };

    // without an image, the welcome screen is centered beside the tool palette, with its commands below the icon in a
    // tall viewport and to the right of it in a wide one
    t           = IM_REGISTER_TEST(engine, "view", "welcome_screen_layout");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        reset_images(ctx);
        auto        &palette        = hdrview()->toolbox().palette;
        const auto   palette_before = palette;
        const ImVec2 size_before    = display_size();
        palette.shown               = true;
        palette.columns             = 1;

        for (const bool wide : {false, true})
        {
            resize_display(ctx, wide ? ImVec2(1200.f, 420.f) : ImVec2(900.f, 800.f));
            for (const bool vertical : {true, false})
                for (const int corner : {0, 3})
                {
                    palette.vertical = vertical;
                    palette.corner   = corner;
                    ctx->Yield(4);

                    const ImGuiWindow *w = ctx->WindowInfo("//##Welcome").Window;
                    IM_CHECK_RETV(w != nullptr && w->Active && !w->DC.ChildWindows.empty(), );
                    const ImRect title = w->DC.ChildWindows[0]->Rect(), welcome = w->Rect();
                    const ImRect row = ctx->ItemInfo("//##Welcome/**/Open image...").RectFull;
                    IM_CHECK(wide ? title.Max.x < row.Min.x : title.Max.y < row.Min.y);

                    // the space on each side of the welcome screen, across the palette
                    const int    axis = vertical ? 0 : 1;
                    const ImRect bar  = ctx->WindowInfo("//##ToolPalette").Window->Rect();
                    const float2 lo = hdrview()->app_pos_at_vp_pos(float2{0.f}), hi = lo + hdrview()->viewport_size();
                    const float  before = welcome.Min[axis] - (corner == 0 ? bar.Max[axis] : lo[axis]);
                    const float  after  = (corner == 0 ? hi[axis] : bar.Min[axis]) - welcome.Max[axis];
                    IM_CHECK_GT(before, 0.f);
                    IM_CHECK_LE(std::abs(before - after), 2.f);
                }
        }
        palette = palette_before;
        resize_display(ctx, size_before);
    };

    // a click on a command of the welcome screen runs it, and an open image hides the welcome screen
    t           = IM_REGISTER_TEST(engine, "view", "welcome_screen_commands");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        IM_CHECK_RETV(load_fixture(ctx), ); // which also adds it to the recent files
        const auto shown = [ctx]
        {
            const ImGuiWindow *w = ctx->WindowInfo("//##Welcome", ImGuiTestOpFlags_NoError).Window;
            return w && w->Active;
        };
        IM_CHECK(!shown());
        reset_images(ctx);
        ctx->Yield(2);
        IM_CHECK(shown());

        const auto &popups = ImGui::GetCurrentContext()->OpenPopupStack;
        // the background color applies only beside an image, so its menu does not open here
        for (const float2 &at : {float2{0.5f, 0.5f}, float2{0.5f, 0.98f}})
        {
            ctx->MouseMoveToPos(hdrview()->app_pos_at_vp_pos(at * hdrview()->viewport_size()));
            ctx->MouseClick(ImGuiMouseButton_Right);
            ctx->Yield(2);
            IM_CHECK_EQ(popups.Size, 0);
        }

        for (const char *name : {"Show help", "Command palette..."})
        {
            IM_CHECK_EQ(popups.Size, 0);
            ctx->ItemClick((std::string("//##Welcome/**/") + name).c_str());
            ctx->Yield(2);
            IM_CHECK_EQ(popups.Size, 1);
            *hdrview()->action(name).p_selected = false;
            ctx->PopupCloseAll();
            ctx->Yield(2);
        }

        ctx->ItemClick("//##Welcome/**/Open recent");
        ctx->Yield(2);
        IM_CHECK_EQ(popups.Size, 1);
        ctx->KeyPress(ImGuiKey_Enter); // opens the most recent file, which the command palette lists first
        IM_CHECK(wait_until(ctx, [] { return hdrview()->num_images() == 1; }));
        ctx->Yield(2);
        IM_CHECK(!shown());
    };
}
