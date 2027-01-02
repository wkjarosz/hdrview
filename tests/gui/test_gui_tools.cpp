/** \file test_gui_tools.cpp
    \author Wojciech Jarosz

    These tests select the tools one at a time from the Tools menu and the floating tool palette, and check what
    each does over a drag. They also check that the palette stays a compact box inside the image viewport, snaps
    to the nearest corner when dropped, and can be widened to two buttons, collapsed and hidden.
*/

#include "../test_support.h"
#include "app.h"
#include "edit/edit_ops.h"
#include "fonts.h"
#include "new_image.h"
#include "test_gui_registry.h"
#include "test_gui_support.h"
#include "theme.h"

#include "imgui_internal.h"
#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"
#include "imgui_test_engine/imgui_te_internal.h"

#include <hello_imgui/hello_imgui.h>
#include <hello_imgui/hello_imgui_theme.h>

#include <cmath>
#include <cstring>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using std::string;
using namespace hdrview_test;

static bool is_selected(const char *name) { return *hdrview()->action(name).p_selected; }

static void assert_only(const char *active_name)
{
    for (int i = 0; i < MouseMode_COUNT; ++i)
        IM_CHECK_EQ(is_selected(mouse_mode_action_name(i)), strcmp(mouse_mode_action_name(i), active_name) == 0);
}

#define PALETTE "//##ToolPalette"

static const char *palette_window_ref = PALETTE;

/// Test-engine ref of a palette tool button, whose label ImGui::IconButton() builds as "<icon>##<action>".
static string palette_tool_ref(const char *action_name)
{
    string escaped = action_name;
    for (size_t i = escaped.find('/'); i != string::npos; i = escaped.find('/', i + 2)) escaped.insert(i, 1, '\\');
    return PALETTE "/" + hdrview()->action(action_name).icon + "##" + escaped;
}

/// True when the palette shows its buttons.
static bool palette_shown(ImGuiTestContext *ctx)
{
    return ctx->ItemExists(palette_tool_ref("Rectangular select").c_str());
}

/// Shows the palette, which the user's settings may have hidden.
static void show_palette(ImGuiTestContext *ctx)
{
    ctx->SetRef("##MainMenuBar");
    if (!*hdrview()->action("Show tool palette").p_selected)
        ctx->MenuClick("Windows/Show tool palette");
    hdrview()->toolbox().palette.columns = 1;

    ctx->SetRef("");
    ctx->Yield(4);
    IM_CHECK(palette_shown(ctx));
}

/// The thickness of the palette's title bar, which runs down the left edge of a horizontal palette.
static float palette_bar() { return ImGui::GetFrameHeight(); }

/// A point on the palette's title bar clear of the size button at its start.
static float2 palette_grab_point(ImGuiTestContext *ctx)
{
    ImGuiWindow *w = ctx->WindowInfo(palette_window_ref).Window;
    IM_CHECK_SILENT_RETV(w != nullptr, float2{0.f});

    const float button_end = ImGui::GetStyle().FramePadding.x + ImGui::GetFontSize();
    return float2{w->Pos} + (hdrview()->toolbox().palette.vertical
                                 ? float2{0.5f * (button_end + w->Size.x), 0.5f * palette_bar()}
                                 : float2{0.5f * palette_bar(), 0.5f * (button_end + w->Size.y)});
}

/// Drag the palette by its title bar to \p target, after which the palette snaps to a corner.
/**
    We avoid ImGuiTestContext::WindowMove(), which force-expands the window and skips the drag when the window is
    already at the target.
*/
static void drag_palette_to(ImGuiTestContext *ctx, float2 target)
{
    ctx->MouseMoveToPos(palette_grab_point(ctx));
    ctx->MouseDown(ImGuiMouseButton_Left);
    ctx->MouseMoveToPos(target);
    ctx->MouseUp(ImGuiMouseButton_Left);
    ctx->Yield(3);
}

void RegisterTests_Tools(ImGuiTestEngine *engine)
{
    // one mouse mode at a time, whether chosen from the palette or the Tools menu, which show the same actions
    ImGuiTest *t = IM_REGISTER_TEST(engine, "tools", "the palette and the menu select one mouse mode at a time");
    t->TestFunc  = [](ImGuiTestContext *ctx)
    {
        show_palette(ctx);

        for (int i = 0; i < MouseMode_COUNT; ++i)
        {
            ctx->ItemClick(palette_tool_ref(mouse_mode_action_name(i)).c_str());
            assert_only(mouse_mode_action_name(i));
            IM_CHECK_EQ(hdrview()->toolbox().mode, i);
        }

        for (int i = 0; i < MouseMode_COUNT; ++i)
        {
            // MenuClick() reads a literal '/' in a name ("Pixel/color inspector") as a submenu separator, so we
            // escape it, as Dear ImGui's demo does for "Tools/Metrics\\/Debugger"
            string path = string("Tools/") + mouse_mode_action_name(i);
            for (size_t s = path.find('/', 6); s != string::npos; s = path.find('/', s + 2)) path.insert(s, 1, '\\');
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick(path.c_str());
            assert_only(mouse_mode_action_name(i));
            IM_CHECK_EQ(hdrview()->toolbox().mode, i);
        }

        // and back to the default the other tests expect
        ctx->SetRef("");
        ctx->ItemClick(palette_tool_ref("Pan and zoom").c_str());
        assert_only("Pan and zoom");
    };

    t = IM_REGISTER_TEST(engine, "tools", "palette_is_compact_and_snaps_to_corners");

    // While recording, we store the size of the palette's window and the height of its contents on every frame. We also
    // count the frames on which the mouse was not over the palette.
    static bool           recording = false;
    static vector<float3> frames;
    static int            uncovered = 0;
    recording  = false;
    t->GuiFunc = [](ImGuiTestContext *)
    {
        if (ImGuiWindow *w = ImGui::FindWindowByName("##ToolPalette"); w && recording)
        {
            frames.push_back({w->Size.x, w->Size.y, w->DC.CursorMaxPos.y - w->Pos.y});
            uncovered += ImGui::GetCurrentContext()->HoveredWindow != w;
        }
    };
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        show_palette(ctx);

        const float2 vp_min  = hdrview()->app_pos_at_vp_pos(float2{0.f});
        const float2 vp_size = hdrview()->viewport_size();

        auto        &palette = hdrview()->toolbox().palette;
        const OnExit restore{[&palette] { palette.vertical = true; }};
        for (const bool vertical : {true, false})
        {
            palette.vertical = vertical;
            ctx->Yield(4);
            // the tools are listed along one axis, which starts with the title bar, and fill the palette across the
            // other
            const int    along = vertical ? 1 : 0, across = 1 - along;
            ImGuiWindow *w = ctx->WindowInfo(palette_window_ref).Window;
            IM_CHECK(w != nullptr);

            auto tool = [ctx](int i)
            { return ctx->ItemInfo(palette_tool_ref(mouse_mode_action_name(i)).c_str()).RectFull; };
            auto well = [ctx](const char *name)
            { return ctx->ItemInfo((string(PALETTE "/") + name + "/##swatch").c_str()).RectFull; };
            // The buttons are centered in the window's padding. ImGui truncates the layout cursor to whole pixels, so
            // fractional padding or spacing would make the margin after the buttons smaller than the one before them.
            auto check_centered = [&](const ImRect &first, const ImRect &last_across, const ImRect &last_along)
            {
                const float2 lo{w->Pos}, hi = lo + float2{w->Size};
                IM_CHECK_EQ(float2{first.Min}[along] - (lo[along] + palette_bar()),
                            hi[along] - float2{last_along.Max}[along]);
                IM_CHECK_EQ(float2{first.Min}[across] - lo[across], hi[across] - float2{last_across.Max}[across]);
            };

            // one small button swaps the two colors, and another resets them, as the D key does
            auto check_color_buttons = [ctx]
            {
                auto      &colors          = hdrview()->toolbox().colors;
                const auto before          = colors;
                colors.foreground_exposure = 2.f;
                const float4 fg = colors.exposed(false), bg = colors.exposed(true);
                ctx->ItemClick(PALETTE "/##swap");
                IM_CHECK(colors.exposed(false) == bg);
                IM_CHECK(colors.exposed(true) == fg);
                for (const bool use_key : {false, true})
                {
                    colors.foreground = colors.background = float4{0.2f, 0.4f, 0.6f, 0.5f};
                    colors.foreground_exposure = colors.background_exposure = 2.f;
                    if (use_key)
                        ctx->KeyPress(ImGuiKey_D);
                    else
                        ctx->ItemClick(PALETTE "/##default");
                    ctx->Yield();
                    IM_CHECK(colors.exposed(false) == float4(0.f, 0.f, 0.f, 1.f));
                    IM_CHECK(colors.exposed(true) == float4(1.f));
                }
                colors = before;
            };

            // in one column, the wells continue the column of tools: the same size, and the same distance apart
            const float2 narrow{w->Size};
            const float  narrow_well = well("background").GetWidth();
            {
                const ImRect a = tool(0), b = tool(1), fore = well("foreground"), back = well("background");
                check_centered(a, a, back);
                IM_CHECK(float2{fore.GetSize()} == float2{a.GetSize()});
                IM_CHECK(float2{back.GetSize()} == float2{a.GetSize()});
                IM_CHECK(float2{back.Min} - float2{fore.Min} == float2{b.Min} - float2{a.Min});
                IM_CHECK_GT(float2{b.Min}[along], float2{a.Max}[along]);

                // the small buttons are side by side, between the last tool and the wells
                const ImRect last = tool(MouseMode_COUNT - 1), swap = ctx->ItemInfo(PALETTE "/##swap").RectFull,
                             reset = ctx->ItemInfo(PALETTE "/##default").RectFull;
                IM_CHECK_EQ(float2{swap.Min}[along], float2{reset.Min}[along]);
                IM_CHECK_LE(float2{reset.Max}[across], float2{swap.Min}[across]);
                IM_CHECK_EQ(float2{swap.Min}[along] - float2{last.Max}[along],
                            float2{fore.Min}[along] - float2{swap.Max}[along]);
                check_color_buttons();
            }

            // the title bar's button widens the palette to two buttons, with larger wells
            ctx->ItemClick(PALETTE "/#SIZE");
            ctx->Yield(4);
            IM_CHECK(palette_shown(ctx));
            {
                // the tools fill the palette across before they go along it
                const ImRect first = tool(0), second = tool(1), third = tool(2);
                IM_CHECK_EQ(float2{first.Min}[along], float2{second.Min}[along]);
                IM_CHECK_GT(float2{second.Min}[across], float2{first.Max}[across]);
                IM_CHECK_EQ(float2{first.Min}[across], float2{third.Min}[across]);
                IM_CHECK_GT(float2{third.Min}[along], float2{first.Max}[along]);
                IM_CHECK_GT(well("background").GetWidth(), narrow_well);
                check_centered(first, second, well("background"));
            }

            check_color_buttons();
            const float2 wide{w->Size};

            // the next click leaves only the title bar, and every frame until then shows the wide palette unchanged
            frames.clear();
            recording = true;
            ctx->ItemClick(PALETTE "/#SIZE");
            ctx->Yield(4);
            recording = false;
            IM_CHECK(!palette_shown(ctx));
            IM_CHECK_EQ(float2{w->Size}[across], narrow[across]);
            IM_CHECK_EQ(float2{w->Size}[along], palette_bar());
            for (const float3 &frame : frames) IM_CHECK(frame == frames.front() || frame[along] == palette_bar());

            // one more returns to one column, and the palette stays under the mouse throughout
            ctx->MouseMove(PALETTE "/#SIZE");
            uncovered = 0;
            recording = true;
            ctx->MouseClick();
            ctx->Yield(4);
            recording = false;
            IM_CHECK_EQ(uncovered, 0);
            IM_CHECK(palette_shown(ctx));
            IM_CHECK(float2{w->Size} == narrow);

            // the palette fits its buttons; it is not an edge toolbar spanning the image view
            IM_CHECK_LT(narrow[along], 0.75f * vp_size[along]);
            // it is one button wide plus padding, and the title bar must not widen it
            IM_CHECK_LT(narrow[across], 2.f * ImGui::IconButtonSize().x);

            // dropped anywhere, it snaps to the nearest corner of the central node, flush with its edges except that
            // the side borders are over the separators
            const float border = ImGui::GetStyle().WindowBorderSize;
            for (int corner = 0; corner < 4; ++corner)
            {
                float2 frac{(corner & 1) ? 0.8f : 0.2f, (corner & 2) ? 0.8f : 0.2f};
                drag_palette_to(ctx, vp_min + frac * vp_size);

                // The user can reach every layout by dragging an edge that faces away from the corner. The layouts of
                // the other orientation are the transposes of these. We grab the edge from just outside the palette.
                // The position checks below also verify that the palette is still in its corner.
                const auto drag_edge = [&](int axis, float size)
                {
                    const ImRect box    = w->Rect();
                    const bool   at_min = corner & (axis + 1);
                    float2       from{box.GetCenter()};
                    from[axis] = at_min ? box.Min[axis] - 2.f : box.Max[axis] + 2.f;
                    float2 to  = from;
                    to[axis]   = at_min ? box.Max[axis] - size : box.Min[axis] + size;
                    drag(ctx, from, to - from);
                    ctx->Yield(3);
                    return float2{w->Size};
                };
                const float2 wide_flipped{wide.y, wide.x}, narrow_flipped{narrow.y, narrow.x};
                frames.clear();
                recording = true;
                IM_CHECK(drag_edge(across, wide[across]) == wide);
                IM_CHECK(drag_edge(across, wide[along]) == wide_flipped);
                IM_CHECK(drag_edge(across, narrow[along]) == narrow_flipped);
                IM_CHECK_EQ(drag_edge(across, palette_bar())[across], palette_bar());
                IM_CHECK(drag_edge(across, narrow[across]) == narrow);
                recording = false;
                // the window fits its contents on every frame, including the first one of each layout
                for (const float3 &frame : frames) IM_CHECK_LE(frame.z, frame.y);

                const float2 lo = float2{w->Pos} - vp_min, hi = lo + float2{w->Size};
                IM_CHECK_EQ(palette.corner, corner);
                IM_CHECK_EQ((corner & 1) ? hi.x : lo.x, (corner & 1) ? vp_size.x + border : -border);
                IM_CHECK_EQ((corner & 2) ? hi.y : lo.y, (corner & 2) ? vp_size.y : 0.f);
            }

            // where the viewport is too small for the palette, the palette is cut off at the viewport's edges, with its
            // title bar in view, and a click on the title bar does not move it to another corner
            {
                float       &scale = ImGui::GetStyle().FontScaleMain;
                const OnExit restore_scale{[&scale, before = scale] { scale = before; }};
                scale *= 3.f;
                ctx->Yield(6);
                for (int corner = 0; corner < 4; ++corner)
                {
                    palette.corner = corner;
                    ctx->Yield(4);
                    const float2 small_min  = hdrview()->app_pos_at_vp_pos(float2{0.f});
                    const float2 small_size = hdrview()->viewport_size();
                    IM_CHECK_GT(float2{w->ContentSize}[along], small_size[along]);
                    const float over = along == 0 ? border : 0.f;
                    IM_CHECK_EQ(float2{w->Pos}[along], small_min[along] - over);
                    IM_CHECK_EQ(float2{w->Size}[along], small_size[along] + 2.f * over);

                    ctx->MouseMoveToPos(palette_grab_point(ctx));
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->Yield(2); // Dear ImGui starts to move a window on the frame after the press
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    ctx->Yield(2);
                    IM_CHECK_EQ(palette.corner, corner);
                }
            }
            ctx->Yield(6);

            drag_palette_to(ctx, vp_min); // back to the top-left the other tests expect
        }
    };

    t           = IM_REGISTER_TEST(engine, "tools", "palette_hides_from_the_windows_menu");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        show_palette(ctx);

        // the palette has no close button; the Windows menu hides and shows it
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Windows/Show tool palette");
        ctx->SetRef("");
        ctx->Yield(4);
        IM_CHECK(!*hdrview()->action("Show tool palette").p_selected);
        IM_CHECK(ctx->WindowInfo(palette_window_ref, ImGuiTestOpFlags_NoError).Window == nullptr);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Windows/Show tool palette");
        ctx->SetRef("");
        ctx->Yield(4);
        IM_CHECK(palette_shown(ctx));
    };

    t = IM_REGISTER_TEST(engine, "tools", "the palette moves with the panels and leaves their separators free");

    // On every frame that shows the palette, we store its position and that of the central node.
    static vector<std::pair<float2, float2>> positions;
    t->GuiFunc = [](ImGuiTestContext *)
    {
        const ImGuiWindow *w    = ImGui::FindWindowByName("##ToolPalette");
        const auto         dock = HelloImGui::GetRunnerParams()->dockingParams.dockSpaceIdFromName("MainDockSpace");
        if (w && w->WasActive && dock)
            positions.push_back({w->Pos, ImGui::DockBuilderGetCentralNode(*dock)->Pos});
    };
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        show_palette(ctx);
        auto        &windows = HelloImGui::GetRunnerParams()->dockingParams.dockableWindows;
        vector<bool> visible;
        for (const auto &window : windows) visible.push_back(window.isVisible);
        const OnExit restore{[&windows, &visible]
                             {
                                 for (size_t i = 0; i < windows.size(); ++i) windows[i].isVisible = visible[i];
                             }};
        hdrview()->action("Show entire GUI").callback();
        ctx->Yield(6);
        const float2 shown_at = ctx->WindowInfo(palette_window_ref).Window->Pos;
        IM_CHECK_GT(shown_at.x, 50.f); // there are panels to its left

        // At the edge of the viewport, the palette leaves the mouse to the separator, which still resizes the panels.
        auto palette_hovered = [ctx](float2 pos)
        {
            ctx->MouseMoveToPos(pos);
            ctx->Yield(2);
            const ImGuiWindow *w = ImGui::GetCurrentContext()->HoveredWindow;
            return w && strcmp(w->Name, "##ToolPalette") == 0;
        };
        const float2 edge = hdrview()->app_pos_at_vp_pos({2.f, 0.f}) + float2{0.f, 3.f * palette_bar()};
        IM_CHECK(palette_hovered(edge + float2{8.f, 0.f}));
        IM_CHECK(!palette_hovered(edge));
        // the buttons react up to their left edge
        const ImRect button = ctx->ItemInfo(palette_tool_ref(mouse_mode_action_name(1)).c_str()).RectFull;
        IM_CHECK(palette_hovered({button.Min.x, button.GetCenter().y}));
        // The palette takes a right click that comes on the same frame as the mouse, as at the end of a long press.
        {
            ImGuiWindow *w = ctx->WindowInfo(palette_window_ref).Window;
            ctx->MouseMoveToPos(edge - float2{60.f, 0.f});
            ctx->Yield(2);
            ctx->Inputs->MousePosValue     = palette_grab_point(ctx);
            ctx->Inputs->MouseButtonsValue = 1 << ImGuiMouseButton_Right;
            ctx->Yield();
            ctx->Inputs->MouseButtonsValue = 0;
            ctx->Yield(2);
            const auto &popups = ImGui::GetCurrentContext()->OpenPopupStack;
            IM_CHECK_EQ(popups.Size, 1);
            IM_CHECK_EQ(popups[0].PopupId, w->GetID("window_context"));
            ctx->PopupCloseAll();
            ctx->Yield(2);
        }
        for (float delta : {30.f, -30.f})
        {
            const float before = hdrview()->app_pos_at_vp_pos(float2{0.f}).x;
            ctx->MouseMoveToPos({before + 2.f, edge.y});
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos({before + 2.f + delta, edge.y});
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(4);
            IM_CHECK_EQ(hdrview()->app_pos_at_vp_pos(float2{0.f}).x, before + delta);
        }

        // dragged out of the viewport, the palette stops at the viewport's edges and slides along them
        {
            const float2       border{ImGui::GetStyle().WindowBorderSize, 0.f};
            const float2       lo   = hdrview()->app_pos_at_vp_pos(float2{0.f}) - border;
            const float2       hi   = lo + hdrview()->viewport_size() + 2.f * border;
            const float2       from = palette_grab_point(ctx);
            const ImGuiWindow *w    = ctx->WindowInfo(palette_window_ref).Window;
            ctx->MouseMoveToPos(from);
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(from + float2{-30.f, 20.f});
            ctx->Yield(2);
            IM_CHECK((float2{w->Pos} == lo + float2{0.f, 20.f}));
            // an outline behind the palette shows the corner it would snap to
            float top = w->Pos.y;
            for (const ImDrawVert &vertex : w->DrawList->VtxBuffer) top = std::min(top, vertex.pos.y);
            IM_CHECK_LT(top, lo.y + 2.f);
            ctx->MouseMoveToPos(hi + float2{10.f, 5.f});
            ctx->Yield(2);
            IM_CHECK(float2{w->Pos} + float2{w->Size} == hi);
            IM_CHECK_EQ(hdrview()->toolbox().palette.corner, 3);
            ctx->MouseMoveToPos(from);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(3);
        }

        // hiding the GUI and showing it again never draws the palette anywhere else
        positions.clear();
        ctx->KeyPress(ImGuiMod_Shift | ImGuiKey_Tab);
        ctx->Yield(6);
        IM_CHECK(!ctx->WindowInfo(palette_window_ref, ImGuiTestOpFlags_NoError).Window);
        ctx->KeyPress(ImGuiMod_Shift | ImGuiKey_Tab);
        ctx->Yield(6);
        IM_CHECK(float2{ctx->WindowInfo(palette_window_ref).Window->Pos} == shown_at);
        for (const auto &p : positions) IM_CHECK(p.first == shown_at);

        // when only the panels are hidden and shown, the palette stays at the edge of the central node
        positions.clear();
        ctx->KeyPress(ImGuiKey_Tab);
        ctx->Yield(6);
        // with no separator there, the whole palette takes the mouse
        IM_CHECK(palette_hovered(hdrview()->app_pos_at_vp_pos({2.f, 0.f}) + float2{0.f, 3.f * palette_bar()}));
        ctx->KeyPress(ImGuiKey_Tab);
        ctx->Yield(6);
        const float2 border{ImGui::GetStyle().WindowBorderSize, 0.f};
        for (const auto &p : positions) IM_CHECK(p.first == p.second - border);
    };

    // Each editing tool makes one undo entry per drag, named after the tool, and undo restores every sample. The
    // tool's settings replace the view's controls in the options bar.
    t           = IM_REGISTER_TEST(engine, "tools", "each editing tool makes one undoable edit and shows its options");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        show_palette(ctx);
        const OnExit restore{[app]
                             {
                                 app->toolbox().select(MouseMode_PanZoom);
                                 app->toolbox().colors = PaintColors{};
                                 app->roi()          = Box2i{};
                             }};

        // fixed brush settings, so that the user's saved settings do not change what a stroke does
        const json brush = {{"size", 6},    {"hardness", 1.f},  {"flow", 1.f},    {"opacity", 1.f},
                            {"angle", 0.f}, {"roundness", 1.f}, {"spacing", 0.f}, {"smoothing", true}};
        // a color no pixel of the fixture holds, so painting it anywhere changes the image
        PaintColors colors;
        colors.foreground          = float4{0.25f, 0.5f, 1.f, 1.f};
        colors.foreground_exposure = 3.f;
        colors.background          = float4{1.f, 0.5f, 0.25f, 1.f};
        colors.background_exposure = 4.f;

        struct Case
        {
            MouseMode   mode;
            const char *option; ///< An item only this tool's options bar has
        };
        for (const Case &c : {Case{MouseMode_Brush, "##BrushSize"}, Case{MouseMode_Eraser, "##BrushSize"},
                              Case{MouseMode_CloneStamp, "##BrushSize"}, Case{MouseMode_Line, "##LineWidth"},
                              Case{MouseMode_Gradient, "##GradientType/##Linear"}})
        {
            IM_CHECK(load_fixture(ctx));
            auto img = app->current_image();
            // the line is applied when the mouse is released; the gradient stays pending until Apply
            json settings          = brush;
            settings["auto apply"] = c.mode == MouseMode_Line;
            app->toolbox()[c.mode].load(settings);
            app->toolbox().colors = colors;

            const char *name = mouse_mode_action_name(c.mode);
            ctx->LogInfo("%s", name);
            ctx->SetRef("");
            ctx->ItemClick(palette_tool_ref(name).c_str());
            ctx->Yield(2);
            IM_CHECK(ctx->ItemExists((string("//##Top_2123243/") + c.option).c_str()));
            IM_CHECK(!ctx->ItemExists("//##Top_2123243/##ExposureSlider"));

            const float2 size{img->size()};
            const float2 from = app->app_pos_at_pixel(0.3f * size), to = app->app_pos_at_pixel(0.7f * size);

            // the clone stamp copies from the source that Alt+click sets, near a corner here
            if (c.mode == MouseMode_CloneStamp)
            {
                ctx->KeyDown(ImGuiMod_Alt);
                ctx->MouseMoveToPos(ImVec2(app->app_pos_at_pixel(0.1f * size)));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->KeyUp(ImGuiMod_Alt);
                IM_CHECK(!img->history.has_undo());
            }

            // whether the pixel a fraction \p t of the way across the image holds \p want
            auto holds = [&](float2 t, const float4 &want)
            {
                const auto &group = img->groups[size_t(img->selected_group)];
                const int2  pixel = int2{t * size} - img->data_window.min;
                for (int k = 0; k < 3; ++k)
                    if (std::abs(img->channels[size_t(group.channels[k])](pixel) - want[k]) > 1e-4f * (1.f + want[k]))
                        return false;
                return true;
            };
            const auto before = samples(img);
            drag(ctx, from, to - from);
            // A pending gradient's ends stay movable. After we drag its end back to the middle, the background
            // color it ends on covers everything past the middle.
            if (c.mode == MouseMode_Gradient)
            {
                IM_CHECK(!img->history.has_undo());
                IM_CHECK(samples(img) == before);
                drag(ctx, app->app_pos_at_pixel(float2(int2{0.7f * size}) + 0.5f),
                     app->app_pos_at_pixel(0.5f * size) - to);
                ctx->ItemClick("//##Top_2123243/Apply");
                IM_CHECK(holds(float2{0.6f}, colors.exposed(true)));

                // turning Auto-apply on applies the pending gradient, as Apply does
                on_main_thread(ctx, [app] { app->undo(); });
                drag(ctx, from, to - from);
                IM_CHECK(!img->history.has_undo());
                ctx->ItemClick("//##Top_2123243/Auto-apply");
                IM_CHECK(holds(float2{0.7f}, colors.exposed(true)));

                // Halfway from black to white is 0.5 in linear light, the value that sRGB encodes as 0.5, or the one
                // Ottosson gives for 50% lightness. Only linear light and sRGB can extend the blend past its end.
                app->toolbox().colors   = PaintColors{};
                const auto check_middle = [&](BlendSpace space, float middle, bool extends)
                {
                    settings["blend space"] = space;
                    settings["ends"]        = shader::GRADIENT_EXTEND;
                    app->toolbox()[c.mode].load(settings);
                    const auto shown = app->current_image();
                    const int2 start{0.3f * float2{shown->size()}}, half{0.15f * float2{shown->size()}};
                    const auto at = [app](int2 p) { return app->app_pos_at_pixel(float2(p) + 0.5f); };
                    drag(ctx, at(start), at(start + 2 * half) - at(start));
                    ctx->ItemClick("//##Top_2123243/Apply");
                    const auto &group = shown->groups[size_t(shown->selected_group)];
                    const auto &first = shown->channels[size_t(group.channels[0])];
                    IM_CHECK_LT(std::abs(first(start + half) - middle), 1e-3f);
                    IM_CHECK_EQ(first(start + 3 * half) > 1.01f, extends);
                    on_main_thread(ctx, [app] { app->undo(); });
                };
                on_main_thread(ctx, [app] { app->undo(); });
                check_middle(BlendSpace_Linear, 0.5f, true);
                check_middle(BlendSpace_sRGB, 0.21404f, true);
                check_middle(BlendSpace_Perceptual, 0.18419f, false);

                // a gray image has no color for a perceptual blend, so we blend in linear light
                NewImage gray;
                gray.size     = img->size();
                gray.channels = NewImageChannels_Gray;
                on_main_thread(ctx, [&] { app->add_image_beside_current(make_new_image(gray), ""); });
                ctx->Yield(3);
                check_middle(BlendSpace_Perceptual, 0.5f, true);
                on_main_thread(ctx, [app] { app->close_image_immediately(); });
                ctx->Yield(3);
                IM_CHECK(app->current_image() == img);

                // each button selects its own setting
                struct Option
                {
                    const char *button, *key;
                    int         value;
                };
                for (const Option &o :
                     {Option{"##GradientType/##Radial", "type", shader::GRADIENT_RADIAL},
                      Option{"##GradientType/##Angle", "type", shader::GRADIENT_ANGLE},
                      Option{"##GradientType/##Linear", "type", shader::GRADIENT_LINEAR},
                      Option{"##GradientBlendSpace/sRGB", "blend space", BlendSpace_sRGB},
                      Option{"##GradientBlendSpace/Linear", "blend space", BlendSpace_Linear},
                      Option{"##GradientEnds/##Ease", "ends", shader::GRADIENT_EASE},
                      Option{"##GradientEnds/##Clamp", "ends", shader::GRADIENT_CLAMP},
                      Option{"##GradientEnds/##Extend", "ends", shader::GRADIENT_EXTEND},
                      Option{"##GradientBlendSpace/Log", "blend space", BlendSpace_Log},
                      Option{"##GradientBlendSpace/Perceptual", "blend space", BlendSpace_Perceptual}})
                {
                    ctx->ItemClick((string("//##Top_2123243/") + o.button).c_str());
                    json saved;
                    app->toolbox()[c.mode].save(saved);
                    IM_CHECK_EQ(saved[o.key].get<int>(), o.value);
                }

                app->toolbox().colors = colors;
                settings              = brush;
                app->toolbox()[c.mode].load(settings);
                drag(ctx, from, to - from);
                ctx->ItemClick("//##Top_2123243/Apply");
            }
            IM_CHECK_EQ(img->history.size(), 1);
            IM_CHECK_STR_EQ(img->history.undo_name().c_str(), name);
            IM_CHECK(samples(img) != before);

            const float4 fg = colors.exposed(false), bg = colors.exposed(true);

            // The brush paints the foreground color, and a gradient runs from it to the background color. The
            // eraser clears to zero, or paints the background color in a group without alpha.
            if (c.mode == MouseMode_Brush || c.mode == MouseMode_Gradient)
                IM_CHECK(holds(float2{0.3f}, fg));
            if (c.mode == MouseMode_Gradient)
                IM_CHECK(holds(float2{0.7f}, bg));
            if (c.mode == MouseMode_Eraser)
                IM_CHECK(holds(float2{0.3f}, premultiplying_alpha_slot(*img) < 0 ? bg : float4{0.f}));

            on_main_thread(ctx, [app] { app->undo(); });
            IM_CHECK(samples(img) == before);

            // Escape during a drag cancels it without an edit
            ctx->MouseMoveToPos(ImVec2(from));
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(ImVec2(to));
            ctx->KeyPress(ImGuiKey_Escape);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
            IM_CHECK(!img->history.has_undo());
            IM_CHECK(samples(img) == before);

            // with Alt the brush paints the background color; a Shift+click then draws a straight line from where
            // that stroke ended, in the foreground color
            if (c.mode == MouseMode_Brush)
            {
                drag(ctx, from, to - from, ImGuiMod_Alt);
                IM_CHECK(holds(float2{0.3f}, bg));
                ctx->KeyDown(ImGuiMod_Shift);
                ctx->MouseMoveToPos(ImVec2(app->app_pos_at_pixel(float2{0.3f, 0.7f} * size)));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->KeyUp(ImGuiMod_Shift);
                ctx->Yield(2);
                IM_CHECK_EQ(img->history.size(), 2);
                IM_CHECK(holds(float2{0.5f, 0.7f}, fg));
                on_main_thread(ctx,
                               [app]
                               {
                                   app->undo();
                                   app->undo();
                               });
                IM_CHECK(samples(img) == before);
            }

            // a drag interrupted by selecting another tool is discarded, not applied when this tool is selected again
            if (c.mode == MouseMode_Line || c.mode == MouseMode_Gradient)
            {
                ctx->MouseMoveToPos(ImVec2(from));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImVec2(to));
                app->toolbox().select(MouseMode_PanZoom);
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                app->toolbox().select(c.mode);
                ctx->MouseMoveToPos(ImVec2(from));
                ctx->Yield(2);
                IM_CHECK(!img->history.has_undo());
            }

            // and with a selection outside the image, a drag makes no edit
            app->roi() = Box2i{img->data_window.max + 10, img->data_window.max + 20};
            drag(ctx, from, to - from);
            IM_CHECK(!img->history.has_undo());
            IM_CHECK(samples(img) == before);
        }

        // the two tools that only read: the eyedropper sets the foreground color, exposure included, to the pixel
        // under the mouse, and the ruler measures between the ends of a drag
        IM_CHECK(load_fixture(ctx));
        auto         img = app->current_image();
        const float2 size{img->size()};
        const int2   pixel{0.6f * size};
        ctx->ItemClick(palette_tool_ref(mouse_mode_action_name(MouseMode_Eyedropper)).c_str());
        app->toolbox()[MouseMode_Eyedropper].load(json{{"size", 0}});
        ctx->MouseMoveToPos(ImVec2(app->app_pos_at_pixel(float2(pixel) + 0.5f)));
        ctx->MouseClick(ImGuiMouseButton_Left);
        const float4 picked = app->toolbox().colors.exposed();
        for (int k = 0; k < 3; ++k)
            IM_CHECK_LT(
                std::abs(picked[k] - img->channels[size_t(img->groups[size_t(img->selected_group)].channels[k])](
                                         pixel - img->data_window.min)),
                1e-5f);

        ctx->ItemClick(palette_tool_ref(mouse_mode_action_name(MouseMode_Ruler)).c_str());
        const int2 a{0.3f * size}, b{0.7f * size};
        drag(ctx, app->app_pos_at_pixel(float2(a) + 0.5f),
             app->app_pos_at_pixel(float2(b) + 0.5f) - app->app_pos_at_pixel(float2(a) + 0.5f));
        IM_CHECK(!img->history.has_undo());
        // the measurement joins the pixel inspector's list, between the pixels the drag began and ended on
        IM_CHECK_EQ(app->toolbox().measurements.size(), size_t(1));
        IM_CHECK(app->toolbox().measurements[0].start == a);
        IM_CHECK(app->toolbox().measurements[0].end == b);
        // and a drag begun on one of its ends moves that end, unless Escape restores it
        const int2 c{float2{0.7f, 0.3f} * size};
        auto       pos = [app](int2 p) { return app->app_pos_at_pixel(float2(p) + 0.5f); };
        ctx->MouseMoveToPos(ImVec2(pos(a)));
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(ImVec2(pos(c)));
        ctx->Yield(2);
        IM_CHECK(app->toolbox().measurements[0].start == c);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->MouseUp(ImGuiMouseButton_Left);
        IM_CHECK(app->toolbox().measurements[0].start == a);
        drag(ctx, pos(a), pos(c) - pos(a));
        IM_CHECK_EQ(app->toolbox().measurements.size(), size_t(1));
        IM_CHECK(app->toolbox().measurements[0].start == c);
        IM_CHECK(app->toolbox().measurements[0].end == b);
        app->toolbox().measurements.clear();

        // Rasterizing a text annotation, even one not made with the annotate tool, paints it into the pixels in
        // the application's font and removes it from the list; undo restores both.
        Annotation text;
        text.shape        = Annotation::Shape::Text;
        text.text         = "HDR";
        text.font_size    = 0.2f * size.y;
        text.points       = {0.2f * size, 0.2f * size};
        text.stroke_color = float4{1.f, 0.f, 1.f, 1.f};
        img->annotations  = {text};
        const auto unpainted = samples(img);
        on_main_thread(ctx, [app] { app->action("Rasterize all annotations").callback(); });
        IM_CHECK(img->annotations.empty());
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Rasterize annotation");
        IM_CHECK(samples(img) != unpainted);
        on_main_thread(ctx, [app] { app->undo(); });
        IM_CHECK(samples(img) == unpainted);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        img->annotations.clear();

        // and for a tool without settings, the options bar shows the view's controls again
        ctx->ItemClick(palette_tool_ref("Pan and zoom").c_str());
        ctx->Yield(2);
        IM_CHECK(ctx->ItemExists("//##Top_2123243/##ExposureSlider"));
    };

    // The zoom tool: a click steps in or out about the mouse, a scrubby drag zooms about where it began, and otherwise
    // a drag encloses the region that then fills the viewport.
    t           = IM_REGISTER_TEST(engine, "tools", "the zoom tool zooms by clicks, scrubbing and regions");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto        *app = hdrview();
        const OnExit restore{[app, ctx]
                             {
                                 app->toolbox()[MouseMode_Zoom].load(json{{"scrubby", true}});
                                 app->toolbox().select(MouseMode_PanZoom);
                                 reset_view_controls(ctx);
                                 app->center();
                             }};
        IM_CHECK(load_fixture(ctx));
        Tool &tool = app->toolbox()[MouseMode_Zoom];
        app->toolbox().select(MouseMode_Zoom);

        // clear of the center, so that zooming about the center instead would move the pixel under the mouse
        ctx->MouseMoveToPos(ImVec2(app->app_pos_at_vp_pos(app->viewport_size() * float2{0.4f, 0.6f})));
        const float2 at{ImGui::GetIO().MousePos}; // where the pointer landed, which Dear ImGui rounds
        for (bool scrubby : {true, false})
        {
            tool.load(json{{"scrubby", scrubby}});
            app->set_zoom(3.f);
            app->center();
            ctx->MouseMoveToPos(ImVec2(at));
            const float2 pinned = app->pixel_at_app_pos(at);
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->Yield(2);
            IM_CHECK_EQ(app->zoom(), 4.f);
            IM_CHECK(approx(app->pixel_at_app_pos(at), pinned, 1e-2f));
            ctx->KeyDown(ImGuiMod_Alt);
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->KeyUp(ImGuiMod_Alt);
            ctx->Yield(2);
            IM_CHECK_EQ(app->zoom(), 2.f);
            IM_CHECK(approx(app->pixel_at_app_pos(at), pinned, 1e-2f));
        }

        const std::string scrub  = "//##Top_2123243/##Drag/" + std::string(ICON_MY_SCRUB);
        const std::string region = "//##Top_2123243/##Drag/" + std::string(ICON_MY_SELECT);
        // the two halves of the switch meet, sharing at most a border
        const float gap = ctx->ItemInfo(region.c_str()).RectFull.Min.x - ctx->ItemInfo(scrub.c_str()).RectFull.Max.x;
        IM_CHECK_LE(gap, 0.f);
        IM_CHECK_GE(gap, -2.f);
        ctx->ItemClick(scrub.c_str());
        for (float direction : {1.f, -1.f})
        {
            app->set_zoom(3.f);
            const float2 pinned = app->pixel_at_app_pos(at);
            ctx->MouseMoveToPos(ImVec2(at));
            ctx->MouseDown(ImGuiMouseButton_Left);
            for (float x : {20.f, 60.f, 100.f}) ctx->MouseMoveToPos(ImVec2(at + float2{direction * x, 0.f}));
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
            IM_CHECK_GT(direction * std::log2(app->zoom() / 3.f), 0.5f);
            IM_CHECK(approx(app->pixel_at_app_pos(at), pinned, 1e-2f));
        }

        // The region's center moves to the viewport's, and its tighter side fills the viewport, in every flip. Escape
        // abandons a region.
        ctx->ItemClick(region.c_str());
        FlipState flip;
        for (int f = 0; f < 4; ++f)
        {
            flip.set(f);
            app->set_zoom(2.f);
            app->center();
            const float2 by{60.f, 90.f};
            const float2 middle = app->pixel_at_app_pos(at + 0.5f * by);

            ctx->MouseMoveToPos(ImVec2(at));
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(ImVec2(at + by));
            ctx->KeyPress(ImGuiKey_Escape);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
            IM_CHECK_EQ(app->zoom(), 2.f);

            drag(ctx, at, by);
            const float2 vp = app->viewport_size();
            IM_CHECK(approx(app->pixel_at_vp_pos(0.5f * vp), middle, 0.5f));
            IM_CHECK_LT(std::abs(app->zoom() / (2.f * std::min(vp.x / by.x, vp.y / by.y)) - 1.f), 0.02f);
        }
    };

    // Fit shows all of a window and Fill covers the viewport with it, both centered, from the options bar and from the
    // View menu. Auto repeats one of them after the view changes, until the user zooms.
    t           = IM_REGISTER_TEST(engine, "tools", "fit and fill frame each window, once or automatically");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        IM_CHECK(load_fixture(ctx));
        const OnExit restore{[app, ctx]
                             {
                                 for (bool fill : {false, true})
                                     for (ViewWindow w = 0; w < ViewWindow_COUNT; ++w)
                                         *app->action(ViewFit::action_name(true, fill, w)).p_selected = false;
                                 ctx->SetRef("//##Top_2123243");
                                 ctx->ComboClick("##FitWindow/Display window");
                                 ctx->SetRef("");
                                 app->toolbox().select(MouseMode_PanZoom);
                                 reset_view_controls(ctx);
                             }};
        // three windows with different sizes, shapes and centers
        auto        img  = app->current_image();
        const Box2i data = img->data_window;
        on_main_thread(ctx,
                       [img, data] { img->display_window = Box2i{data.min - int2{8, 2}, data.max + int2{30, 5}}; });
        const Box2i selection{data.min + 1, data.min + int2{3, 9}};
        app->set_selection(selection);
        app->toolbox().select(MouseMode_Zoom);
        ctx->Yield(2);

        // whether the view centers a window and shows all of it, or covers the viewport with it, as tightly as it can
        auto frames = [app](const Box2i &box, bool fill)
        {
            const float2 size = float2(box.size()) * app->zoom() / app->viewport_size();
            return std::abs((fill ? la::minelem(size) : la::maxelem(size)) - 1.f) < 1e-3f &&
                   approx(app->pixel_at_vp_pos(0.5f * app->viewport_size()), Box2f{box}.center(), 1e-2f);
        };
        auto disturb = [app, ctx]
        {
            app->set_zoom(1.5f);
            app->reposition_pixel_to_vp_pos(float2{0.f}, float2{0.f});
            ctx->Yield(2);
        };

        ctx->SetRef("//##Top_2123243");
        const Box2i windows[] = {img->display_window, data, selection};
        const char *names[]   = {"Display window", "Data window", "Selection"};
        for (ViewWindow w = 0; w < ViewWindow_COUNT; ++w)
        {
            ctx->ComboClick((std::string("##FitWindow/") + names[w]).c_str());
            for (bool fill : {false, true})
            {
                ctx->LogInfo("%s", ViewFit::action_name(false, fill, w).c_str());
                disturb();
                ctx->ItemClick(fill ? "Fill" : "Fit");
                ctx->Yield(2);
                IM_CHECK(frames(windows[w], fill));
                disturb(); // a single fit does not repeat
                IM_CHECK(!frames(windows[w], fill));

                on_main_thread(ctx, [app, w, fill] { app->action(ViewFit::action_name(false, fill, w)).callback(); });
                IM_CHECK(frames(windows[w], fill));
            }
        }

        // Shift+click turns Auto on for a button, and off again; a plain click also turns it off
        auto shift_click = [ctx](const char *button)
        {
            ctx->KeyDown(ImGuiMod_Shift);
            ctx->ItemClick(button);
            ctx->KeyUp(ImGuiMod_Shift);
        };
        for (bool fill : {false, true})
            for (bool plain : {false, true})
            {
                const char *button = fill ? "Fill" : "Fit";
                shift_click(fill ? "Fit" : "Fill"); // the other one, which this one replaces
                shift_click(button);
                disturb();
                IM_CHECK(frames(selection, fill));
                if (plain)
                    ctx->ItemClick(button);
                else
                    shift_click(button);
                disturb();
                IM_CHECK(!frames(selection, fill));

                // the Auto button repeats the last button used
                ctx->ItemClick("Auto");
                disturb();
                IM_CHECK(frames(selection, fill));
                ctx->ItemClick("Auto");
                disturb();
                IM_CHECK(!frames(selection, fill));
            }

        // a plain click also selects what Auto repeats
        for (bool fill : {false, true})
        {
            ctx->ItemClick(fill ? "Fill" : "Fit");
            ctx->ItemClick("Auto");
            disturb();
            IM_CHECK(frames(selection, fill));
            ctx->ItemClick("Auto");
        }

        // an automatic mode follows the window
        shift_click("Fit");
        ctx->ComboClick("##FitWindow/Data window");
        disturb();
        IM_CHECK(frames(data, false));

        // a click with the tool zooms, which turns Auto off
        ctx->MouseMoveToPos(ImVec2(app->app_pos_at_vp_pos(0.5f * app->viewport_size())));
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->Yield(2);
        IM_CHECK(!*app->action(ViewFit::action_name(true, false, ViewWindow_Data)).p_selected);
        IM_CHECK(!frames(data, false));
    };

    // Dear ImGui reports layout mistakes, such as moving the cursor past the last item, only where a theme's spacing
    // exposes them, so we draw every tool's options and the panels in every theme.
    t           = IM_REGISTER_TEST(engine, "tools", "no theme makes Dear ImGui report an error");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        IM_CHECK(load_fixture(ctx));

        static std::string errors, where;
        errors.clear();
        ImGuiContext    &g       = *ImGui::GetCurrentContext();
        const ImGuiStyle style   = ImGui::GetStyle();
        const char      *shown[] = {"Show Annotations window", "Show History window", "Show Log window"};
        bool             were_shown[3];
        for (int i = 0; i < 3; ++i) were_shown[i] = std::exchange(*app->action(shown[i]).p_selected, true);
        const OnExit restore{[&, callback = g.ErrorCallback]
                             {
                                 g.ErrorCallback = callback;
                                 for (int i = 0; i < 3; ++i) *app->action(shown[i]).p_selected = were_shown[i];
                                 on_main_thread(ctx, [&style] { ImGui::GetStyle() = style; });
                                 app->toolbox().select(MouseMode_PanZoom);
                             }};
        g.ErrorCallback = [](ImGuiContext *c, void *, const char *message)
        {
            if (errors.size() < 1000)
                errors +=
                    where + ", window " + (c->CurrentWindow ? c->CurrentWindow->Name : "") + ": " + message + "\n";
        };

        for (int theme = Theme::LIGHT_THEME; theme < ImGuiTheme::ImGuiTheme_Count; ++theme)
        {
            on_main_thread(ctx, [theme] { Theme{}.set(theme); });
            for (int mode = 0; mode < MouseMode_COUNT; ++mode)
            {
                app->toolbox().select(mode);
                where = std::string(Theme::name(theme)) + ", " + mouse_mode_action_name(mode);
                ctx->Yield(2);
                // the options fit the height of their bar, which would otherwise scroll
                if (ImGui::FindWindowByName("##Top_2123243")->ScrollMax.y > 0.f)
                    errors += where + ": the options bar scrolls\n";
            }
        }
        IM_CHECK_STR_EQ(errors.c_str(), "");
    };

    // On a touch screen the first finger of a pinch is a press until the second one lands, so every tool must undo
    // what that press did. A stroke that has gone on for a while stays. The brush is not drawn during the pinch.
    t           = IM_REGISTER_TEST(engine, "tools", "a pinch leaves nothing behind from its first finger");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto        *app = hdrview();
        const OnExit restore{[app]
                             {
                                 app->toolbox().select(MouseMode_PanZoom);
                                 app->toolbox()[MouseMode_Annotate].set_variant(0);
                                 app->toolbox().colors = PaintColors{};
                                 app->toolbox().measurements.clear();
                                 app->set_selection(Box2i{int2{0}});
                             }};

        // the number of vertices drawn over the image in the last frame
        auto overlay = []
        { return static_cast<ImGuiViewportP *>(ImGui::GetMainViewport())->BgFgDrawLists[0]->VtxBuffer.Size; };
        int while_pressed = 0, while_pinching = 0;

        // presses at one point and drags a little, as a finger does, then lands a second finger and spreads the two
        auto pinch = [&](float held)
        {
            const float2 center{ImGui::GetMainViewport()->GetCenter()}, half{50.f, 0.f};
            auto         finger = [](int id, float2 p, ImGuiTouchPhase phase)
            { ImGuiTouch::AddFingerEvent(id, ImVec2(p), phase); };
            // the fingers land on the image, whatever the last pinch did to the view
            app->set_zoom(2.f);
            app->center();
            ctx->Yield(2);
            const float zoom = app->zoom();

            ctx->MouseMoveToPos(ImVec2(center - half - 10.f));
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(ImVec2(center - half));
            finger(1, center - half, ImGuiTouchPhase_Began);
            ctx->SleepNoSkip(held, 1.f / 30.f);
            ctx->Yield();
            while_pressed = overlay();
            finger(2, center + half, ImGuiTouchPhase_Began);
            ctx->Yield();
            ctx->MouseUp(ImGuiMouseButton_Left);
            finger(1, center - 1.5f * half, ImGuiTouchPhase_Moved);
            finger(2, center + 1.5f * half, ImGuiTouchPhase_Moved);
            ctx->Yield(2);
            while_pinching = overlay();
            finger(1, center - 1.5f * half, ImGuiTouchPhase_Ended);
            finger(2, center + 1.5f * half, ImGuiTouchPhase_Ended);
            ctx->Yield(3);
            IM_CHECK_GT(app->zoom(), 1.2f * zoom);
        };

        // a color no pixel of the fixture holds
        PaintColors colors;
        colors.foreground          = float4{0.25f, 0.5f, 1.f, 1.f};
        colors.foreground_exposure = 3.f;

        int without_tool = 0; // the overlay's vertices while pinching with the pan tool, which draws nothing
        for (int mode = 0; mode < MouseMode_COUNT; ++mode)
        {
            Tool &tool = app->toolbox()[mode];
            const OnExit first_variant{[&tool]
                                       {
                                           if (!tool.variants().empty())
                                               tool.set_variant(0);
                                       }};
            for (int v = 0; v < std::max(1, int(tool.variants().size())); ++v)
            {
                IM_CHECK(load_fixture(ctx));
                auto img = app->current_image();
                app->toolbox().select(mode);
                if (!tool.variants().empty())
                    tool.set_variant(v);
                if (mode == MouseMode_Line || mode == MouseMode_Gradient)
                    tool.load(json{{"auto apply", mode == MouseMode_Line}});
                app->toolbox().colors = colors;
                app->toolbox().measurements.clear();
                // the two modes whose drawing we compare have no selection, since its crawling dashes vary in number
                const bool  counted = mode == MouseMode_PanZoom || mode == MouseMode_Brush;
                const Box2i selection =
                    counted ? Box2i{int2{0}} : Box2i{img->data_window.min, img->data_window.max - 1};
                app->set_selection(selection);
                ctx->Yield(2);
                ctx->LogInfo("%s, variant %d", mouse_mode_action_name(mode), v);

                // a pending gradient stays pending
                const float2 size{img->size()};
                if (mode == MouseMode_Gradient)
                    drag(ctx, app->app_pos_at_pixel(0.3f * size),
                         app->app_pos_at_pixel(0.7f * size) - app->app_pos_at_pixel(0.3f * size));

                // an edit that was undone can still be redone afterward
                on_main_thread(ctx,
                               [app]
                               {
                                   app->action("Invert").callback();
                                   app->undo();
                               });
                IM_CHECK(img->history.has_redo());

                const auto before = samples(img);
                pinch(0.f);
                IM_CHECK(samples(img) == before);
                IM_CHECK(!img->history.has_undo());
                IM_CHECK(img->history.has_redo());
                IM_CHECK(img->annotations.empty());
                IM_CHECK(app->toolbox().measurements.empty());
                IM_CHECK(app->toolbox().colors.exposed() == colors.exposed());
                IM_CHECK(app->roi() == selection);
                IM_CHECK(app->roi_live() == selection);

                if (mode == MouseMode_Gradient)
                {
                    ctx->ItemClick("//##Top_2123243/Apply");
                    IM_CHECK_EQ(img->history.size(), 1);
                }
                if (mode == MouseMode_PanZoom)
                    without_tool = while_pinching;
                if (mode == MouseMode_Brush)
                {
                    IM_CHECK_GT(while_pressed, without_tool);
                    IM_CHECK_EQ(while_pinching, without_tool);
                    pinch(0.6f);
                    IM_CHECK_EQ(img->history.size(), 1);
                }
            }
        }
        reset_view_controls(ctx);
        app->center();
    };

    // The pen adds an anchor per click, and a drag from an anchor pulls out its handles. Enter ends the path, and a
    // click on its first anchor closes it. We then move anchors, insert them by double-clicking the curve, and
    // delete them.
    t           = IM_REGISTER_TEST(engine, "tools", "the pen draws a path one anchor at a time and edits it");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        IM_CHECK(load_fixture(ctx));
        auto         img = app->current_image();
        const OnExit restore{[app, img]
                             {
                                 img->annotations.clear();
                                 app->toolbox().select(MouseMode_PanZoom);
                             }};
        img->annotations.clear();

        // once the annotate tool is selected, its action cycles through its shapes
        const char *annotate = mouse_mode_action_name(MouseMode_Annotate);
        app->toolbox().select(MouseMode_Annotate);
        for (int i = 0; i < int(Annotation::Shape::COUNT) && app->action(annotate).icon != ICON_MY_SHAPE_PATH; ++i)
            app->action(annotate).callback();
        IM_CHECK_STR_EQ(app->action(annotate).icon.c_str(), ICON_MY_SHAPE_PATH);

        // Holding the tool's palette button down opens a flyout with one item per shape; a click only selects the
        // tool. We choose the rectangle there, and then the path again.
        show_palette(ctx);
        ctx->SetRef("");
        for (const char *icon : {ICON_MY_SHAPE_RECT, ICON_MY_SHAPE_PATH})
        {
            const string button = palette_tool_ref(annotate);
            IM_CHECK(app->action(annotate).icon != icon);
            ctx->MouseMove(button.c_str());
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->SleepNoSkip(0.6f, 1.f / 30.f);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
            const Annotation::Shape shape = icon == string(ICON_MY_SHAPE_RECT) ? Annotation::Shape::Rect
                                                                                : Annotation::Shape::Path;
            ctx->ItemClick((string("//$FOCUSED/") + annotation_shape_name(shape)).c_str());
            ctx->Yield(2);
            IM_CHECK_STR_EQ(app->action(annotate).icon.c_str(), icon);
            IM_CHECK_EQ(app->toolbox().mode, MouseMode(MouseMode_Annotate));
        }

        // the buttons in the options bar select a shape too
        for (const auto shape : {Annotation::Shape::Rect, Annotation::Shape::Path})
        {
            const string icon = shape == Annotation::Shape::Rect ? ICON_MY_SHAPE_RECT : ICON_MY_SHAPE_PATH;
            ctx->ItemClick(("//##Top_2123243/##shape/" + icon + "##" + annotation_shape_name(shape)).c_str());
            IM_CHECK_STR_EQ(app->action(annotate).icon.c_str(), icon.c_str());
        }

        // A right click opens the flyout too. A finger's long press arrives as a hold and then a right click. The
        // palette's own context menu must not replace the flyout after either.
        for (const bool hold : {false, true})
        {
            ctx->MouseMove(palette_tool_ref(annotate).c_str());
            if (hold)
            {
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->SleepNoSkip(0.6f, 1.f / 30.f);
                ctx->MouseUp(ImGuiMouseButton_Left);
            }
            ctx->MouseClick(ImGuiMouseButton_Right);
            ctx->Yield(4);
            IM_CHECK(ctx->ItemExists((string("//$FOCUSED/") + annotation_shape_name(Annotation::Shape::Rect)).c_str()));
            ctx->PopupCloseAll();
        }

        const float2 size{img->size()};
        auto         pos   = [app, size](float2 t) { return app->app_pos_at_pixel(t * size); };
        auto         click = [ctx, &pos](float2 t)
        {
            ctx->MouseMoveToPos(ImVec2(pos(t)));
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->Yield(2);
        };
        auto near = [&size](float2 p, float2 t) { return length(p - t * size) < 1.5f; };

        // a corner, an anchor with its handles dragged out, and another corner
        const float2 a{0.2f, 0.3f}, b{0.5f, 0.6f}, b_out{0.6f, 0.7f}, c{0.8f, 0.3f};
        click(a);
        drag(ctx, pos(b), pos(b_out) - pos(b));
        click(c);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        // we read it each time, since an undo, a redo or a new annotation may reallocate the list
        const auto path = [&img]() -> const Annotation & { return img->annotations[0]; };
        IM_CHECK(path().shape == Annotation::Shape::Path);
        IM_CHECK_EQ(path_anchor_count(path()), 3);
        IM_CHECK(near(path().points[1], a) && near(path().points[4], b) && near(path().points[7], c));
        IM_CHECK(near(path().points[5], b_out));
        IM_CHECK(near(path().points[3], 2.f * b - b_out));
        IM_CHECK(path().points[2] == path().points[1]);

        // each anchor is an undo entry that leaves the image unmodified; after an undo and a redo, the path is
        // still being drawn
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Edit path");
        IM_CHECK(!img->history.is_modified());
        on_main_thread(ctx, [app] { app->undo(); });
        IM_CHECK_EQ(path_anchor_count(img->annotations[0]), 2);
        on_main_thread(ctx, [app] { app->redo(); });
        IM_CHECK_EQ(path_anchor_count(img->annotations[0]), 3);

        // Escape removes the last anchor, and a click on the first one closes and ends the path
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        IM_CHECK_EQ(path_anchor_count(path()), 2);
        click(c);
        click(a);
        IM_CHECK(path().closed);
        IM_CHECK_EQ(path_anchor_count(path()), 3);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));

        // The path's operations are actions, enabled only while they apply, which is when the command palette
        // lists them. A closed path can be opened but not closed, and each action adds an undo entry under its
        // name.
        IM_CHECK(app->action("Open path").enabled());
        IM_CHECK(!app->action("Close path").enabled());
        IM_CHECK(app->action("Simplify path").enabled());
        IM_CHECK(!app->action("Smooth scribble").enabled());
        IM_CHECK(!app->action("Edit annotation text").enabled());
        on_main_thread(ctx, [app] { app->action("Open path").callback(); });
        IM_CHECK(!path().closed);
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Open path");
        IM_CHECK(app->action("Close path").enabled());
        on_main_thread(ctx, [app] { app->action("Close path").callback(); });
        IM_CHECK(path().closed);

        // A duplicate goes on top and becomes selected. Sending it to the back makes it first in the list, and
        // deleting it leaves no annotation selected. Undo restores it and selects it again, which enables its
        // actions.
        on_main_thread(ctx, [app] { app->action("Duplicate annotation").callback(); });
        IM_CHECK_EQ(img->annotations.size(), size_t(2));
        IM_CHECK(!app->action("Bring annotation to front").enabled());
        on_main_thread(ctx, [app] { app->action("Send annotation to back").callback(); });
        IM_CHECK(app->action("Bring annotation to front").enabled());
        IM_CHECK(!app->action("Send annotation to back").enabled());
        IM_CHECK(img->annotations[0].points != img->annotations[1].points);
        on_main_thread(ctx, [app] { app->action("Delete annotation").callback(); });
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        IM_CHECK(!app->action("Duplicate annotation").enabled());
        on_main_thread(ctx, [app] { app->undo(); });
        IM_CHECK_EQ(img->annotations.size(), size_t(2));
        IM_CHECK(app->action("Bring annotation to front").enabled());
        on_main_thread(ctx, [app] { app->action("Delete annotation").callback(); });
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        ctx->MouseMoveToPos(ImVec2(pos(a)));
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->Yield(2);
        IM_CHECK(app->action("Simplify path").enabled());

        // on an ended path, a click beside an anchor's center selects the anchor without moving it
        const float2 moved{0.5f, 0.75f}, beside{3.f, 3.f};
        const auto   points = path().points;
        const int    edits  = img->history.size();
        ctx->MouseMoveToPos(ImVec2(pos(b) + beside));
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(ImVec2(pos(b) + beside + 1.f)); // less than Dear ImGui's drag threshold
        ctx->Yield(2);
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(2);
        IM_CHECK(app->action("Delete anchor").enabled());
        IM_CHECK(path().points == points);
        IM_CHECK_EQ(img->history.size(), edits);

        // a drag from there moves the anchor by the mouse's motion, along with its handles
        const float2 motion = pos(moved) - pos(b);
        drag(ctx, pos(b) + beside, motion);
        const float2 went = app->app_pos_at_pixel(path().points[4]) - app->app_pos_at_pixel(points[4]);
        IM_CHECK_LT(length(went - motion), 1.5f);
        IM_CHECK_LT(length(path().points[5] - path().points[4] - (points[5] - points[4])), 1e-2f);

        // With Alt, a drag from a corner anchor pulls out both handles symmetrically. Dragging one handle with Alt
        // leaves the other in place, and dragging it without Alt rotates the other to stay in line. "Make anchor a
        // corner" then moves both handles back onto the anchor.
        const float2 c_out{0.9f, 0.4f}, c_up{0.9f, 0.2f};
        drag(ctx, pos(c), pos(c_out) - pos(c), ImGuiMod_Alt);
        IM_CHECK(near(path().points[8], c_out));
        IM_CHECK(near(path().points[6], 2.f * c - c_out));
        drag(ctx, pos(c_out), pos(c_up) - pos(c_out), ImGuiMod_Alt);
        IM_CHECK(near(path().points[8], c_up));
        IM_CHECK(near(path().points[6], 2.f * c - c_out));
        drag(ctx, pos(c_up), pos(c_out) - pos(c_up));
        IM_CHECK(near(path().points[8], c_out));
        IM_CHECK(near(path().points[6], 2.f * c - c_out));
        IM_CHECK(app->action("Make anchor a corner").enabled());
        on_main_thread(ctx, [app] { app->action("Make anchor a corner").callback(); });
        IM_CHECK(path().points[6] == path().points[7]);
        IM_CHECK(path().points[8] == path().points[7]);
        IM_CHECK(!app->action("Make anchor a corner").enabled());

        // a double click on the straight span from the last anchor back to the first inserts an anchor there;
        // Delete then removes it and keeps the path
        ctx->MouseMoveToPos(ImVec2(pos(0.5f * (a + c))));
        ctx->MouseDoubleClick(ImGuiMouseButton_Left);
        ctx->Yield(2);
        IM_CHECK_EQ(path_anchor_count(path()), 4);
        IM_CHECK(near(path().points[10], 0.5f * (a + c)));
        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        IM_CHECK_EQ(path_anchor_count(path()), 3);

        // the context menu from a right click on the same span also inserts an anchor, and Backspace removes it
        // as Delete does
        ctx->MouseMoveToPos(ImVec2(pos(0.5f * (a + c))));
        ctx->MouseClick(ImGuiMouseButton_Right);
        ctx->Yield(2);
        ctx->ItemClick("//$FOCUSED/Insert anchor here");
        ctx->Yield(2);
        IM_CHECK_EQ(path_anchor_count(path()), 4);
        ctx->MouseMoveToPos(ImVec2(pos(float2{0.5f, 0.1f})));
        ctx->KeyPress(ImGuiKey_Backspace);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        IM_CHECK_EQ(path_anchor_count(path()), 3);

        // with Ctrl, a click on the curve inserts an anchor, and a click on an anchor deletes it
        ctx->KeyDown(ImGuiMod_Ctrl);
        click(0.5f * (a + c));
        IM_CHECK_EQ(path_anchor_count(path()), 4);
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Insert anchor");
        click(0.5f * (a + c));
        ctx->KeyUp(ImGuiMod_Ctrl);
        IM_CHECK_EQ(path_anchor_count(path()), 3);
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Delete anchor");

        // A locked path offers only the actions that leave it unchanged, and Delete leaves it in place. A drag
        // from one of its anchors begins a new path instead of moving the anchor, and Enter discards that path.
        on_main_thread(ctx, [app] { app->action("Lock annotation").callback(); });
        for (const char *name : {"Simplify path", "Open path", "Delete annotation", "Rasterize annotation"})
            IM_CHECK(!app->action(name).enabled());
        for (const char *name : {"Unlock annotation", "Hide annotation", "Duplicate annotation"})
            IM_CHECK(app->action(name).enabled());
        const auto locked = path().points;
        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        drag(ctx, pos(moved), pos(float2{0.4f, 0.9f}) - pos(moved));
        IM_CHECK(path().points == locked);
        ctx->KeyPress(ImGuiKey_Enter);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        img->annotations[0].locked = false;

        // Enter leaves a path open, and discards a path with a single anchor
        click(float2{0.1f, 0.9f});
        ctx->KeyPress(ImGuiKey_Enter);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(1));
        click(float2{0.1f, 0.9f});
        click(float2{0.3f, 0.9f});
        ctx->KeyPress(ImGuiKey_Enter);
        ctx->Yield(2);
        IM_CHECK_EQ(img->annotations.size(), size_t(2));
        IM_CHECK(!img->annotations[1].closed);
        IM_CHECK_EQ(path_anchor_count(img->annotations[1]), 2);

        // with no annotations, none is selected and all these actions are disabled
        img->annotations.clear();
        ctx->Yield(2);
        for (const char *name : {"Simplify path", "Close path", "Open path", "Delete annotation", "Delete anchor",
                                 "Duplicate annotation", "Lock annotation", "Hide annotation", "Rasterize annotation"})
            IM_CHECK(!app->action(name).enabled());
    };

    // While the selection tool is selected, a drag of the selection's handles resizes it
    t           = IM_REGISTER_TEST(engine, "tools", "the selection resizes by its handles");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        IM_CHECK(load_fixture(ctx));
        const OnExit restore{[app]
                             {
                                 app->set_selection(Box2i{});
                                 app->toolbox().select(MouseMode_PanZoom);
                             }};
        app->toolbox().select(MouseMode_RectangularSelection);

        const int2  size = app->current_image()->size(), step = size / 8;
        const Box2i start{size / 4, size / 2};
        const auto  pos     = [app](int2 p) { return app->app_pos_at_pixel(float2{p}); };
        const auto  resized = [&](int2 from, int2 by, ImGuiKeyChord mods = 0)
        {
            app->set_selection(start);
            ctx->Yield(2);
            // from beside the handle's center, which must not add to the motion
            drag(ctx, pos(from) + 2.f, pos(from + by) - pos(from), mods);
            return app->roi();
        };
        const auto near = [](Box2i a, Box2i b)
        { return la::maxelem(la::abs(a.min - b.min)) <= 1 && la::maxelem(la::abs(a.max - b.max)) <= 1; };

        const int2 mid = (start.min + start.max) / 2;
        IM_CHECK(near(resized(start.max, step), Box2i{start.min, start.max + step}));
        IM_CHECK(near(resized(start.min, step), Box2i{start.min + step, start.max}));
        IM_CHECK(near(resized(int2{start.max.x, mid.y}, step), Box2i{start.min, start.max + int2{step.x, 0}}));
        IM_CHECK(near(resized(int2{mid.x, start.min.y}, -step), Box2i{start.min - int2{0, step.y}, start.max}));
        // past the opposite corner, the selection flips
        IM_CHECK(near(resized(start.max, 2 * (start.min - start.max)), Box2i{2 * start.min - start.max, start.min}));

        // with Shift, a drag of one edge keeps the proportions, so the other two edges move apart by half as much each
        const int2 grown = start.size() / 2;
        IM_CHECK(near(resized(int2{start.max.x, mid.y}, int2{grown.x, 0}, ImGuiMod_Shift),
                      Box2i{start.min - int2{0, grown.y / 2}, start.max + int2{grown.x, grown.y / 2}}));

        // a click on a handle leaves the selection as it was, and a click elsewhere clears it
        IM_CHECK(resized(start.max, int2{0}) == start);
        IM_CHECK(!resized(mid, int2{0}).has_volume());

        // a drag released over the menu bar still sets the selection
        app->set_selection(Box2i{});
        const ImVec2 corner = ImGui::GetMainViewport()->Pos;
        drag(ctx, pos(start.max), float2{corner.x + 200.f, corner.y + 8.f} - pos(start.max));
        IM_CHECK(app->roi().has_volume());
        IM_CHECK(app->roi() == app->roi_live());

        // a drag that pans with Space from a handle does not resize the selection, even if Space is released first
        app->set_selection(start);
        const float2 handle = pos(start.max);
        ctx->MouseMoveToPos(ImVec2(handle));
        ctx->KeyDown(ImGuiKey_Space);
        ctx->Yield(2);
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(ImVec2(handle + 40.f));
        ctx->KeyUp(ImGuiKey_Space);
        ctx->Yield(2);
        ctx->MouseMoveToPos(ImVec2(handle + 80.f));
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(2);
        IM_CHECK(app->roi() == start);
        IM_CHECK(app->roi_live() == start);
        reset_view_controls(ctx);
        app->center();

        // the other two variants select the row or the column under the mouse, which a drag moves
        Tool        &tool = app->toolbox()[MouseMode_RectangularSelection];
        const OnExit rectangle{[&tool] { tool.set_variant(0); }};
        const Box2i  window = app->current_image()->data_window;
        for (int axis : {1, 0})
        {
            tool.set_variant(axis ? 1 : 2);
            ctx->MouseMoveToPos(ImVec2(app->app_pos_at_pixel(float2(mid) + 0.5f)));
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->Yield(2);
            Box2i expected     = window;
            expected.min[axis] = mid[axis];
            expected.max[axis] = mid[axis] + 1;
            IM_CHECK(app->roi() == expected);
            drag(ctx, app->app_pos_at_pixel(float2(mid) + 0.5f), pos(step) - pos(int2{0}));
            expected.min[axis] += step[axis];
            expected.max[axis] += step[axis];
            IM_CHECK(near(app->roi(), expected));
        }
    };

    // With Ctrl, dragging a handle of a shape rotates it. A shape converts to a path, whose points the pen edits, and
    // a path back to a shape, whose box resizes it.
    t           = IM_REGISTER_TEST(engine, "tools", "a shape rotates by its handles, and converts to a path and back");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        IM_CHECK(load_fixture(ctx));
        auto         img = app->current_image();
        const OnExit restore{[app, img]
                             {
                                 img->annotations.clear();
                                 app->toolbox().select(MouseMode_PanZoom);
                             }};

        const float2 size{img->size()}, lo = 0.3f * size, hi{0.7f * size.x, 0.5f * size.y}, center = 0.5f * (lo + hi);
        auto         pos = [app](float2 p) { return app->app_pos_at_pixel(p); };
        Annotation   box;
        box.points       = {lo, hi};
        img->annotations = {box};
        app->toolbox().select(MouseMode_Annotate);
        ctx->Yield(2);
        const auto shape = [&img]() -> const Annotation & { return img->annotations[0]; };

        // a click on its edge selects it
        ctx->MouseMoveToPos(ImVec2(pos(float2{center.x + 0.25f * (hi.x - lo.x), lo.y})));
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->Yield(2);

        // the corner moves through a quarter turn less 5 degrees, which Shift snaps to a quarter turn
        const float  by = float(M_PI) * 17.f / 36.f;
        const float2 d  = lo - center;
        const float2 to =
            center + float2{std::cos(by) * d.x - std::sin(by) * d.y, std::sin(by) * d.x + std::cos(by) * d.y};
        drag(ctx, pos(lo), pos(to) - pos(lo), ImGuiMod_Ctrl);
        IM_CHECK_LT(std::abs(shape().angle - by), 0.06f);
        IM_CHECK(shape().points == box.points);
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Edit rectangle");
        on_main_thread(ctx, [app] { app->undo(); });
        IM_CHECK_EQ(shape().angle, 0.f);
        drag(ctx, pos(lo), pos(to) - pos(lo), ImGuiMod_Ctrl | ImGuiMod_Shift);
        IM_CHECK_LT(std::abs(shape().angle - 0.5f * float(M_PI)), 1e-5f);

        // the rotated rectangle's first corner, as a path's first anchor
        on_main_thread(ctx, [app] { app->action("Convert annotation to path").callback(); });
        IM_CHECK(shape().has_anchors());
        IM_CHECK_LT(length(shape().points[1] - (center + float2{-d.y, d.x})), 1e-2f);
        IM_CHECK(!app->action("Convert annotation to path").enabled());

        // the buttons in the annotation's row convert it back and forth
        bool        &panel = *app->action("Show Annotations window").p_selected;
        const OnExit restore_panel{[&panel, was = panel] { panel = was; }};
        panel = true;
        ctx->Yield(4);
        ctx->WindowFocus("//Annotations");
        ctx->Yield(2);

        // as a shape, a drag of the box's right edge stretches the path away from its left edge
        ctx->ItemClick("//Annotations/**/" ICON_MY_SHAPE_WHOLE);
        ctx->Yield(2);
        IM_CHECK(shape().whole);
        IM_CHECK_STR_EQ(img->history.undo_name().c_str(), "Convert path to shape");
        IM_CHECK(!app->action("Close path").enabled());
        const Box2f  was = shape().bounds();
        const float2 right{was.max.x, was.center().y}, stretch{0.1f * size.x, 0.f};
        // from beside the handle's center, which must not add to the motion
        drag(ctx, pos(right) + 3.f, pos(right + stretch) - pos(right));
        IM_CHECK_LT(length(pos(shape().bounds().max) - pos(was.max + stretch)), 1.5f);
        IM_CHECK_LT(length(shape().bounds().min - was.min), 1e-2f);
        ctx->ItemClick("//Annotations/**/" ICON_MY_SHAPE_PATH);
        ctx->Yield(2);
        IM_CHECK(shape().has_anchors());
    };
}
