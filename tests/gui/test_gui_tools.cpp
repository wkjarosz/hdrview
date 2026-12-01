/** \file test_gui_tools.cpp
    \author Wojciech Jarosz

    Mouse-mode actions, driven from the Tools menu and the floating tool palette: one of
    Pan/Rectangular-select/Pixel-inspector is active at a time, and the palette stays a compact box inside
    the image viewport, snaps to the corner it is dropped nearest, and can be widened to two buttons across and hidden.
*/

#include "app.h"
#include "edit/edit_ops.h"
#include "test_gui_registry.h"
#include "test_gui_support.h"

#include "imgui_internal.h"
#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"

#include <cmath>
#include <cstring>
#include <string>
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
static bool palette_expanded(ImGuiTestContext *ctx)
{
    return ctx->ItemExists(palette_tool_ref("Rectangular select").c_str());
}

/// Puts the palette in a known state: its visibility comes from the user's settings.
static void show_and_expand_palette(ImGuiTestContext *ctx)
{
    ctx->SetRef("##MainMenuBar");
    if (!*hdrview()->action("Show tool palette").p_selected)
        ctx->MenuClick("Windows/Show tool palette");

    ctx->SetRef("");
    ctx->WindowCollapse(palette_window_ref, false);
    ctx->Yield(4);
    IM_CHECK(palette_expanded(ctx));
}

/// A point on the palette's title bar clear of its arrow, which sits at the bar's center here.
static float2 palette_grab_point(ImGuiTestContext *ctx)
{
    ImGuiWindow *w = ctx->WindowInfo(palette_window_ref).Window;
    IM_CHECK_SILENT_RETV(w != nullptr, float2{0.f});

    const float arrow_right = ImGui::GetStyle().FramePadding.x + ImGui::GetFontSize();
    return float2{w->Pos} + float2{0.5f * (arrow_right + w->Size.x), 0.5f * w->TitleBarHeight};
}

/// Drag the palette by its title bar to \p target, where the snapping logic then takes over.
/**
    Not ImGuiTestContext::WindowMove(), which force-expands the window and skips the drag entirely when the
    target is where the window already sits.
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
    // one mouse mode at a time, whether chosen from the palette or the Tools menu, which are two views of the same
    // actions
    ImGuiTest *t = IM_REGISTER_TEST(engine, "tools", "the palette and the menu select one mouse mode at a time");
    t->TestFunc  = [](ImGuiTestContext *ctx)
    {
        show_and_expand_palette(ctx);

        for (int i = 0; i < MouseMode_COUNT; ++i)
        {
            ctx->ItemClick(palette_tool_ref(mouse_mode_action_name(i)).c_str());
            assert_only(mouse_mode_action_name(i));
            IM_CHECK_EQ(hdrview()->mouse_mode(), i);
        }

        for (int i = 0; i < MouseMode_COUNT; ++i)
        {
            // a name with a literal '/' ("Pixel/color inspector") would read to MenuClick as a submenu separator:
            // escaped, as Dear ImGui's demo does for "Tools/Metrics\\/Debugger"
            string path = string("Tools/") + mouse_mode_action_name(i);
            for (size_t s = path.find('/', 6); s != string::npos; s = path.find('/', s + 2)) path.insert(s, 1, '\\');
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick(path.c_str());
            assert_only(mouse_mode_action_name(i));
            IM_CHECK_EQ(hdrview()->mouse_mode(), i);
        }

        // and back to the default the other tests expect
        ctx->SetRef("");
        ctx->ItemClick(palette_tool_ref("Pan and zoom").c_str());
        assert_only("Pan and zoom");
    };

    t           = IM_REGISTER_TEST(engine, "tools", "palette_is_compact_and_snaps_to_corners");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        show_and_expand_palette(ctx);

        const float2 vp_min  = hdrview()->app_pos_at_vp_pos(float2{0.f});
        const float2 vp_size = hdrview()->viewport_size();

        ImGuiWindow *w = ctx->WindowInfo(palette_window_ref).Window;
        IM_CHECK(w != nullptr);

        // the buttons sit centered in the window's padding; ImGui truncates the layout cursor to whole
        // pixels, so fractional padding or spacing shows up as a bottom edge tighter than the top one
        {
            ImGuiTestItemInfo first = ctx->ItemInfo(palette_tool_ref(mouse_mode_action_name(0)).c_str());
            // the color wells come after the last tool, and are as tall as a button
            ImGuiTestItemInfo last = ctx->ItemInfo(PALETTE "/background/##swatch");
            IM_CHECK_EQ(first.RectFull.Min.y - (w->Pos.y + w->TitleBarHeight),
                        (w->Pos.y + w->Size.y) - last.RectFull.Max.y);
            IM_CHECK_EQ(first.RectFull.Min.x - w->Pos.x, (w->Pos.x + w->Size.x) - first.RectFull.Max.x);
        }

        // the title bar's button widens the palette to two buttons across, the wells growing to match, and narrows
        // it again, without ever folding it away
        {
            const ImVec2 narrow = w->Size;
            const float  well   = ctx->ItemInfo(PALETTE "/background/##swatch").RectFull.GetWidth();
            ctx->ItemClick(PALETTE "/#WIDEN");
            ctx->Yield(4);
            IM_CHECK(palette_expanded(ctx));
            ImGuiTestItemInfo first  = ctx->ItemInfo(palette_tool_ref(mouse_mode_action_name(0)).c_str());
            ImGuiTestItemInfo second = ctx->ItemInfo(palette_tool_ref(mouse_mode_action_name(1)).c_str());
            ImGuiTestItemInfo wells  = ctx->ItemInfo(PALETTE "/background/##swatch");
            IM_CHECK_EQ(first.RectFull.Min.y, second.RectFull.Min.y);
            IM_CHECK_GT(second.RectFull.Min.x, first.RectFull.Max.x);
            IM_CHECK_GT(wells.RectFull.GetWidth(), 1.9f * well);
            // still centered in the padding, both ways
            IM_CHECK_EQ(first.RectFull.Min.y - (w->Pos.y + w->TitleBarHeight),
                        (w->Pos.y + w->Size.y) - wells.RectFull.Max.y);
            IM_CHECK_EQ(first.RectFull.Min.x - w->Pos.x, (w->Pos.x + w->Size.x) - second.RectFull.Max.x);

            // and wide, the wells leave a corner for a button that swaps the two colors
            auto &colors      = hdrview()->toolbox().colors;
            const auto before = colors;
            colors.foreground_exposure = 2.f;
            const float4 fg = colors.exposed(false), bg = colors.exposed(true);
            ctx->ItemClick(PALETTE "/##swap");
            IM_CHECK(colors.exposed(false) == bg);
            IM_CHECK(colors.exposed(true) == fg);
            colors = before;

            ctx->ItemClick(PALETTE "/#WIDEN");
            ctx->Yield(4);
            IM_CHECK_EQ(w->Size.x, narrow.x);
            IM_CHECK_EQ(w->Size.y, narrow.y);
        }

        // the palette hugs its buttons; it is not an edge toolbar spanning the image view
        IM_CHECK_LT(w->Size.x, 0.25f * vp_size.x);
        IM_CHECK_LT(w->Size.y, 0.5f * vp_size.y);
        // a vertical palette is one button wide plus padding, and the title bar must not widen it
        IM_CHECK_LT(w->Size.x, 2.f * ImGui::IconButtonSize().x);

        // dropped anywhere, it snaps to the nearest corner of the central node and ends up inside it
        for (int corner = 0; corner < 4; ++corner)
        {
            float2 frac{(corner & 1) ? 0.8f : 0.2f, (corner & 2) ? 0.8f : 0.2f};
            drag_palette_to(ctx, vp_min + frac * vp_size);

            w = ctx->WindowInfo(palette_window_ref).Window;
            IM_CHECK(w != nullptr);
            float2 rel = float2{w->Pos} - vp_min;
            IM_CHECK_GE(rel.x, 0.f);
            IM_CHECK_GE(rel.y, 0.f);
            IM_CHECK_LE(rel.x + w->Size.x, vp_size.x);
            IM_CHECK_LE(rel.y + w->Size.y, vp_size.y);
            IM_CHECK_EQ(rel.x + 0.5f * w->Size.x > 0.5f * vp_size.x, (corner & 1) != 0);
            IM_CHECK_EQ(rel.y + 0.5f * w->Size.y > 0.5f * vp_size.y, (corner & 2) != 0);
        }

        drag_palette_to(ctx, vp_min + 0.2f * vp_size); // back to the top-left the other tests expect
    };

    t           = IM_REGISTER_TEST(engine, "tools", "palette_hides_from_the_windows_menu");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        show_and_expand_palette(ctx);

        // there is no close button: the Windows menu hides the palette and brings it back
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
        IM_CHECK(palette_expanded(ctx));
    };

    // The tools that edit: whatever one does over a drag is one entry in the history under the tool's name, which
    // undo takes back to the last sample, and its settings take the options bar over from the view's.
    t           = IM_REGISTER_TEST(engine, "tools", "each editing tool makes one undoable edit and shows its options");
    t->TestFunc = [](ImGuiTestContext *ctx)
    {
        auto *app = hdrview();
        show_and_expand_palette(ctx);
        const OnExit restore{[app]
                             {
                                 app->set_mouse_mode(MouseMode_PanZoom);
                                 app->toolbox().colors = PaintColors{};
                                 app->roi()          = Box2i{};
                             }};

        auto samples = [](const ImagePtr &img)
        {
            std::vector<float> out;
            for (const auto &ch : img->channels)
                for (int i = 0; i < ch.num_elements(); ++i) out.push_back(ch(i));
            return out;
        };

        // the settings a user may have left the brushes with would otherwise decide what a stroke does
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
                              Case{MouseMode_Gradient, "##GradientType"}})
        {
            IM_CHECK(load_fixture(ctx));
            auto img = app->current_image();
            // the line lays itself as the mouse is released; the gradient waits to be applied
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

            // the clone stamp reads from where Alt+click put its source, a corner here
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
            // A gradient waits to be applied, its ends still movable: with its end brought halfway back, the
            // background color it ends on reaches from there on.
            if (c.mode == MouseMode_Gradient)
            {
                IM_CHECK(!img->history.has_undo());
                IM_CHECK(samples(img) == before);
                drag(ctx, app->app_pos_at_pixel(float2(int2{0.7f * size}) + 0.5f),
                     app->app_pos_at_pixel(0.5f * size) - to);
                ctx->ItemClick("//##Top_2123243/Apply");
                IM_CHECK(holds(float2{0.6f}, colors.exposed(true)));

                // turning Auto-apply on lays down what is waiting, as Apply does
                on_main_thread(ctx, [app] { app->undo(); });
                drag(ctx, from, to - from);
                IM_CHECK(!img->history.has_undo());
                ctx->ItemClick("//##Top_2123243/Auto-apply");
                IM_CHECK(holds(float2{0.7f}, colors.exposed(true)));
                app->toolbox()[c.mode].load(settings);
            }
            IM_CHECK_EQ(img->history.size(), 1);
            IM_CHECK_STR_EQ(img->history.undo_name().c_str(), name);
            IM_CHECK(samples(img) != before);

            const float4 fg = colors.exposed(false), bg = colors.exposed(true);

            // The brush lays the foreground color and a gradient starts from it, ending on the background one; the
            // eraser clears to nothing, or to the background color in a group with no alpha to clear.
            if (c.mode == MouseMode_Brush || c.mode == MouseMode_Gradient)
                IM_CHECK(holds(float2{0.3f}, fg));
            if (c.mode == MouseMode_Gradient)
                IM_CHECK(holds(float2{0.7f}, bg));
            if (c.mode == MouseMode_Eraser)
                IM_CHECK(holds(float2{0.3f}, premultiplying_alpha_slot(*img) < 0 ? bg : float4{0.f}));

            on_main_thread(ctx, [app] { app->undo(); });
            IM_CHECK(samples(img) == before);

            // Escape during a drag leaves no trace of it
            ctx->MouseMoveToPos(ImVec2(from));
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(ImVec2(to));
            ctx->KeyPress(ImGuiKey_Escape);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
            IM_CHECK(!img->history.has_undo());
            IM_CHECK(samples(img) == before);

            // with Alt the brush lays the background color, and a Shift+click then draws a straight line from where
            // that stroke ended, in the foreground color again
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

            // a drag another tool was chosen in the middle of is dropped, not finished on coming back to this one
            if (c.mode == MouseMode_Line || c.mode == MouseMode_Gradient)
            {
                ctx->MouseMoveToPos(ImVec2(from));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImVec2(to));
                app->set_mouse_mode(MouseMode_PanZoom);
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                app->set_mouse_mode(c.mode);
                ctx->MouseMoveToPos(ImVec2(from));
                ctx->Yield(2);
                IM_CHECK(!img->history.has_undo());
            }

            // and a selection that shares no pixel with the image leaves a tool nothing to edit
            app->roi() = Box2i{img->data_window.max + 10, img->data_window.max + 20};
            drag(ctx, from, to - from);
            IM_CHECK(!img->history.has_undo());
            IM_CHECK(samples(img) == before);
        }

        // the two that only look: the eyedropper takes the pixel under it as the foreground color, exposure and
        // all, and the ruler measures between the ends of a drag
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
        // and a drag begun on one of its ends moves that end, unless Escape puts it back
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

        // and with a tool that has no settings of its own, the options bar is the view's again
        ctx->ItemClick(palette_tool_ref("Pan and zoom").c_str());
        ctx->Yield(2);
        IM_CHECK(ctx->ItemExists("//##Top_2123243/##ExposureSlider"));
    };
}
