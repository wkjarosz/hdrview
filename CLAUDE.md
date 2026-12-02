# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

HDRView is a cross-platform (macOS/Linux/Windows/Emscripten web) research-oriented image viewer, with an
emphasis on high-dynamic-range (HDR) image formats. It's a single C++17 executable target built on
[Hello ImGui](https://github.com/pthom/hello_imgui) (Dear ImGui + ImPlot + a windowing/backend abstraction),
rendering through OpenGL/GLES everywhere except macOS, which uses GLFW+Metal.

## Build

Builds are driven through CMake presets (`CMakePresets.json`); there is no ad hoc build path. List them with
`cmake --list-presets=configure` / `--list-presets=build`.

Typical two-step configure+build, e.g. on macOS:
```bash
cmake --preset macos-arm64-cpm
cmake --build --preset macos-arm64-cpm-release
```
Linux:
```bash
cmake --preset linux-local        # or linux-cpm to let CPM build deps instead of using system libs
cmake --build --preset linux-local-release
```
Windows (Visual Studio generator):
```bash
cmake --preset windows-msvc
cmake --build --preset windows-msvc-release
```
Emscripten (web build): always through `emcmake`, which points `CMAKE_TOOLCHAIN_FILE` at the active SDK.
The preset's own `toolchainFile` resolves only against a Homebrew-style `EMSDK`, not an `emsdk`-installed
one, so `cmake --preset emscripten` on its own is not portable:
```bash
emcmake cmake --preset emscripten
cmake --build build/emscripten --parallel
```

Preset naming: `<platform>-<arch?>-<cpm|local>[-<buildtype>]`. `-cpm` presets fetch/build third-party
dependencies via [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake); `-local` presets prefer
system-installed packages (`find_package` first, via `CPM_USE_LOCAL_PACKAGES`). Build type suffixes are
`-debug`, `-release`, `-minsizerel`, `-relwithdebinfo`. Even `-cpm` presets need several system packages
pre-installed, since CPM-fetched deps still `find_package()` dependencies of their own; the relevant
`.github/workflows/ci-*.yml` has the list per platform. Those system packages' include directories are often a
shared prefix (`/opt/homebrew/include`) that can also hold an installed copy of a library CPM builds here, so
`hdrview_prefer_bundled_headers()` in `CMakeLists.txt` puts every bundled dependency's headers ahead of them;
`tests/test_library_versions.cpp` checks each linked library against the headers it was compiled with.

After building, verify the binary runs, e.g.:
```bash
./build/<preset>/<buildtype>/HDRView.app/Contents/MacOS/HDRView --help   # macOS
./build/<preset>/HDRView --help                                          # Linux/Windows
```

CI's "checking that HDRView runs" step invokes `HDRView --help` on every built preset; keep it working even
when the GUI itself can't be exercised headlessly.

Packaging (DMG on macOS, AppImage on Linux) is done via the `workflowPresets` (`dmg-*`, `appimage`) or
directly with `cpack -C Release -G DragNDrop` / `cpack -C Release -G External` after building.

### Key CMake options (top of `CMakeLists.txt`)
Per-format support is individually toggleable, e.g. `HDRVIEW_ENABLE_LIBJXL`, `HDRVIEW_ENABLE_LIBRAW`,
`HDRVIEW_ENABLE_AVIF`, `HDRVIEW_ENABLE_LIBWEBP`, `HDRVIEW_ENABLE_LIBTIFF`, `HDRVIEW_ENABLE_LIBUHDR`, etc.
(pass as `-D<OPTION>=OFF` at configure time). `HDRVIEW_ICONSET` selects which icon font/set the GUI uses
(`HDRVIEW_ICONSET_FA6|LC|MS|MD|MDI`). `HDRVIEW_BUILD_TESTS` (default `OFF`) builds the `hdrview_tests`
doctest binary described below; `HDRVIEW_BUILD_GUI_TESTS` (default `OFF`) builds the `hdrview_gui_tests`
Dear ImGui Test Engine binary, also described below.

### Tests
`HDRVIEW_BUILD_TESTS=ON` builds a `hdrview_tests` executable (doctest-based, see `tests/*.cpp`) that reuses
the main app's sources/dependencies (minus `src/hdrview.cpp`, since doctest supplies its own `main()`), and
registers with ctest via `doctest_discover_tests`:
```bash
cmake --preset macos-arm64-cpm -DHDRVIEW_BUILD_TESTS=ON
cmake --build --preset macos-arm64-cpm-release
ctest --test-dir build/macos-arm64-cpm -C Release --output-on-failure
```
Coverage is roughly two dozen files: color math (`test_colorspace.cpp`, `test_icc_cicp.cpp`,
`test_gainmap.cpp`, and `test_colour_reference.cpp`, which checks the transfer functions, gamuts, adaptation,
L\*a\*b\*, HSL and color temperatures against [colour-science](https://www.colour-science.org)'s values; those
are generated offline into `tests/colour_reference.h` by `tests/reference/generate_colour_reference.py`, so the
tests need no Python), the loaders and their edge cases
(`test_exr_io.cpp`/`test_png_io.cpp`/`test_tiff_io.cpp`/`test_dds_io.cpp`/`test_heif_io.cpp`/`test_qoi_io.cpp`,
`test_loader_limits.cpp`), metadata (`test_exif.cpp`, `test_xmp.cpp`,
`test_psd_metadata.cpp`), export round-trips (`test_export_roundtrip.cpp`), and assorted helpers.
`tests/test_support.h` holds the fixtures both suites share (byte writers over `endian-utils.h`, an image
builder, loading from bytes, a TIFF builder); `tests/test_zip.h` holds the zip ones, kept apart because
miniz declares zlib's names itself and a translation unit reaching zlib.h cannot see both. `tests/test_apple.h`
decodes a file through macOS's ImageIO (`apple_decode()`), as an independent reader of what HDRView writes, and
`tests/test_asan.h` defines `HDRVIEW_TEST_ASAN`, under which the tests that write JPEG XL are left out, since
libjxl's encoder trips spurious AddressSanitizer reports. There are
also libFuzzer targets for the loaders under `tests/fuzz/`, behind `HDRVIEW_BUILD_FUZZERS` (Clang only). The
EXR/PNG tests conditionally compile in extra cases against vendored real-world test images (OpenEXR's test
suite, libpng's pngsuite/testpngs), present only when CPM fetched those libraries from source: the
`-cpm`/`-universal` presets, not the `-local` ones. See the
`HDRVIEW_TEST_OPENEXR_DIR`/`HDRVIEW_TEST_PNG_CONTRIB_DIR` guards in `CMakeLists.txt` and those test files.
CI runs the full suite on one `-cpm`/`-universal` preset per platform (Release only), not across the whole
matrix; see `run_tests`/`HDRVIEW_BUILD_TESTS` in `.github/workflows/ci-{mac,linux,windows}.yml`. Treat a
successful build plus `ctest` as the verification bar for anything covered by these tests; for everything
else (most GUI/interaction code), fall back to a manual/CLI smoke check or the GUI tests below.

#### What to test, and where

The goal is the best coverage per second of runtime, not the largest number of tests: the suite is run
constantly, and a slow one stops being run.

- **Broaden an existing test before adding a new one.** When a bug turns up, ask which existing test
  *should* have caught it and why it didn't, usually because it was too narrow or built on an input that
  agreed with the bug, and fold the case in there. A new `TEST_CASE` per fixed bug produces a suite that is
  long, slow, and still full of holes.
- **Test the category, not the instance.** A sweep over every registered command, mapping or loader,
  asserting one property of all of them, is worth more than one test of the case that broke, and covers the
  ones nobody has broken yet.
- **State the property, not the observed output.** Pinning what the code currently prints makes a test that
  fails when the code improves. Prefer invariants: a round trip, a symmetry the input has, agreement with
  an independent path, a bound that separates right from wrong with room to spare.
- **Mutation-check every test.** Break the thing it covers, confirm it fails, and look at *how many*
  assertions fail: one out of forty thousand means the test barely detects it and wants broadening. This has
  caught tests that could never have failed, such as a symmetric input that agreed with an asymmetric bug.
- **Prefer the cheapest level that can see the failure.** Logic in `hdrview_tests` runs in milliseconds; a
  GUI test spins a real window and frame loop. Edit commands are written against the plain `EditContext`
  struct (`src/edit/command.h`) and apply through the free functions in `src/edit/edit_ops.h`, so a test
  fills in the same struct the app does and drives the same code without a GUI; see
  `tests/test_edit_commands.cpp`. Reserve `hdrview_gui_tests` for what only the GUI can show: menus and
  shortcuts, dialog wiring, progress and cancellation, undo through the app.

Where a test's expected values come from decides whether it can fail. **Never test HDRView's code against a
copy of itself**: an expected value taken from the function under test, from a function it calls to do the
work, or from the same logic written again in the test (the same formula, a switch mirroring its cases, a
hand copy of a table such as the loader list) agrees with the code whatever the code does. Take expected
values from one of these instead:
- **a round trip or an inverse:** what is written reads back, what is converted converts back;
- **an invariant or a relation between outputs:** what must stay the same (nothing outside the selection
  changes; a shift by a whole period changes nothing) or how two outputs must relate (the mix at 0.5 lies
  halfway between those at 0 and 1);
- **values the input fixes:** a one-channel source lands unchanged in every channel; a gray converted to
  color and back is the same gray;
- **a published reference or a value worked out by hand:** colour-science's tables, a standard's matrix,
  a blend computed on paper, written into the test as numbers;
- **an independent implementation:** macOS's ImageIO, or a library reading what HDRView wrote.

A helper that is itself held to one of these elsewhere may build expected values; say where in a comment.

Every test and every assertion has to be able to fail on its own, so the suite stays as small as its
coverage allows:
- **No check that cannot fail.** One that asserts a literal, a compile-time constant (make it a
  `static_assert`), a library's own arithmetic, or something an earlier assertion already implies adds
  length and nothing else.
- **Test HDRView, not its libraries.** Check what HDRView hands a library and what it makes of the answer,
  not the library's own behavior, such as half-float rounding or deinterlacing.
- **Every case in a sweep must reach different HDRView code.** Settings that differ only inside a library
  (a compression option, interlacing), or a second identical click, cost time for no coverage; cover them
  once.
- **A failure belongs to one test.** When two tests catch exactly the same breakages, keep the cheaper or
  broader one; fold what is unique to the other into it.
- **Share how inputs are built, not what is expected.** Fixtures and builders live in `tests/test_support.h`
  and `tests/gui/test_gui_support.h` rather than copied per file; the expected values stay visible in each
  test.

#### GUI regression tests (Dear ImGui Test Engine)
`HDRVIEW_BUILD_GUI_TESTS=ON` builds `hdrview_gui_tests`, which drives a real `HDRViewApp` instance (menus,
dialogs, dockable windows, viewport widgets) via [Dear ImGui Test
Engine](https://github.com/ocornut/imgui_test_engine). It registers as its own `ctest` entry, separate from
`hdrview_tests`'s `doctest_discover_tests` registration, so GUI-test failures and logs never mix in with the
logic-level suite's. The option also asks hello_imgui's CPM package for `HELLOIMGUI_WITH_TEST_ENGINE ON`,
which fetches and builds the engine itself:
```bash
cmake --preset macos-arm64-cpm -DHDRVIEW_BUILD_GUI_TESTS=ON
cmake --build --preset macos-arm64-cpm-release --target hdrview_gui_tests
./build/macos-arm64-cpm/Release/hdrview_gui_tests   # runs the queued tests, prints a pass/fail summary, exits with the result
```
The binary takes no arguments: it opens a real HDRView window, runs every registered test, and exits.
`HDRVIEW_GUI_TEST_FILTER` narrows the run with the engine's filter syntax: comma-separated, case-insensitive
substrings of a test's name or category, `^` anchoring one to the start and `-` excluding, e.g.
`HDRVIEW_GUI_TEST_FILTER=navigated,hue ./hdrview_gui_tests`. A full run takes about a minute, so run only the
tests a change can affect; CI runs the whole suite on Linux. There is no headless mode, since capture and input
both go through a live GL context, so CI runs it under `xvfb-run`, whose OpenGL is a software rasterizer: keep
what a test previews cheap per pixel, or its frames grow slow enough to trip the engine's watchdog.
Test source lives under `tests/gui/`, one file per category (mirroring Dear ImGui's own `imgui_test_suite`
convention), each exposing a `RegisterTests_X(ImGuiTestEngine*)` aggregated by
`tests/gui/test_gui_registry.h`. `src/app.h`/`src/app-windows.cpp` add a small
`HDRViewApp::enable_gui_test_engine()` opt-in hook, guarded behind `HDRVIEW_ENABLE_GUI_TEST_ENGINE` (defined
only for the `hdrview_gui_tests` target) so the production `HDRView` binary and `hdrview_tests` are untouched
by it. That hook also overrides `io.ConfigRunSpeed` to `ImGuiTestRunSpeed_Fast`: Hello ImGui's test-engine
`Setup()` hardcodes `Normal` speed ("slowest mode... in this demo"), which animates every simulated mouse
move over many real frames instead of teleporting it.

Addressing quirks worth knowing before writing new tests here:
- The menu bar lives in a top-level `ImGui::BeginMainMenuBar()` window named `"##MainMenuBar"`, and each
  `EdgeToolbar` (e.g. the exposure/offset toolbar) is its own floating window with a fixed internal name
  (`"##" + EdgeToolbarTypeName(...) + "_2123243"`, baked into hello_imgui). Neither is a child of the
  `"MainDockSpace"` host window that the regular dockable windows (Images, Pixel statistics, etc.) are
  displayed inside.
- `WindowInfo()`/`GatherItems()`/`MenuClick()` all resolve a bare (non-`"//"`-prefixed) ref *relative to
  whatever `ctx->SetRef(...)` is still active*, not relative to root. Always call `ctx->SetRef("")` (or use
  an explicit `"//Window"` absolute ref) before looking up something that isn't a child of the current ref,
  or the lookup silently searches the wrong scope and just doesn't find it. This is the most common mistake
  in this suite.
- A menu/action name containing a literal `/` (e.g. `"Pixel/color inspector"`) needs it escaped as `\/` in a
  `MenuClick()` path, or the `/` gets parsed as a submenu separator; this mirrors how Dear ImGui's own demo
  addresses `"Tools/Metrics\\/Debugger"`.
- `BeginTable(...)`-hosted content (e.g. the Images-window file list) lives in a child window whose name gets
  a runtime ID-hash suffix (`"Images/ImageList_<hex>"`), not the literal table name, so don't hardcode that
  path. Gather broadly (`GatherItems(&list, "//Images", -1)`) and filter the result by `.Depth` and
  `.Window->Name` substring instead (see `tests/gui/test_gui_navigation.cpp`).
- `HDRViewApp::load_images({pathA, pathB})` does not guarantee the resulting `m_images` order matches the
  request order: background loads can complete in either order. Tests that care which loaded image is which
  should look it up by filename after loading (see `find_image_index_containing()` in
  `tests/gui/test_gui_filtering.cpp`).
- A test's body runs on the Test Engine's own coroutine thread, and the GL context is current on the main
  thread only, so **any GL call made directly from a test is a no-op**. Calling `modify_image()` with a
  structural extent (or anything else that rebuilds textures) straight from a test therefore builds them
  with no context: `glGenTextures` quietly yields a handle of 0, the channel is marked clean anyway, and
  the *next* edit throws `Texture::upload_sub_region(): not implemented for render targets!` — or, more
  often, nothing visibly fails and the shader merely logs `unbound argument "primary_0_texture..."` for a
  few frames. Driving the same edit through `MenuClick()` is safe, because the action then runs inside the
  main thread's frame, which is also how the application reaches it. Prefer the menu for anything that
  changes an image's shape; calling the edit functions directly is fine for edits that only write pixels
  into textures that already exist.

Like `hdrview_tests`' EXR/PNG doctests, `tests/gui/test_gui_multipart.cpp` builds real assertions against a
vendored multi-part OpenEXR fixture (`HDRVIEW_TEST_OPENEXR_DIR`, only set on `-cpm`/`-universal` presets) and
registers zero tests otherwise, complementing the single-layer PNG fixtures (`HDRVIEW_GUI_TEST_IMAGE`/`_2`)
the rest of the suite uses. A multi-part EXR loads as one `Image` per part, not as several `ChannelGroup`s
within one `Image`; that is how a single-part *multi-layer* EXR behaves.

`tests/gui/test_gui_screenshots.cpp` rides the same harness to regenerate the README's screenshots. It
registers zero tests unless `HDRVIEW_SCREENSHOT_DIR` is set, so an ordinary `ctest` run never sees it;
`resources/regenerate-screenshots.sh` is the entry point, and `HDRVIEW_SCREENSHOT_IMAGES` points it at
subject images other than the in-tree fixtures. Capture rides hello_imgui's test-engine integration, which
installs `ImGuiApp_ImplGL_CaptureFramebuffer` as the engine's `ScreenCaptureFunc`, but only under
`#ifdef HELLOIMGUI_HAS_OPENGL`: an OpenGL-backend-only facility, which cannot produce macOS screenshots.
`enable_gui_test_engine()` also honors `HDRVIEW_SCREENSHOT_SIZE`/`_SCALE`, so the window geometry and UI
density are stated rather than inherited.

**A screenshot must be read back from the colorpass's offscreen target, not from the window.** Hello ImGui's
capture reads the window, which is display-referred: whenever the colorpass runs, that buffer holds whatever
transfer function the display negotiated (linear light under a Wayland compositor reporting a linear
transfer, PQ on an HDR display), and a PNG holding linear light is read back as sRGB and looks far too dark.
So `enable_gui_test_engine()` overrides `ScreenCaptureFunc` with `capture_colorpass_framebuffer()`
(`app-windows.cpp`), which binds `HDRViewApp::capture_source()`'s FBO for the read. That target holds
HDRView's extended sRGB, already sRGB-encoded with 1.0 at SDR white, so reading it as fixed-point clamps to
[0, 1] and quantizes, which is the SDR rendition a PNG wants, with the app still rendering in HDR.
`capture_source()` returns nullptr when no color management is in force, and then the window's framebuffer
is already the sRGB one. The one exception is the dithering pair (`screenshot-dither-off`/`-on`), which must
come from such a window: the dither is sized to the output's depth, so an HDR window's float target is
dithered at 10 bits, and its 8-bit readback bands either way. Shoot it under `xvfb-run`; the script keeps
that pair as PNG, since JPEG would erase the single code value it shows.

The imgui_test_engine license is non-standard (not MIT) but free for OSI-licensed open-source projects like
HDRView (see `LICENSE.txt` in the fetched package). CI runs it headlessly only on Linux (`ci-linux.yml`'s
`linux-cpm` Release job, under `xvfb-run`, since GitHub's Ubuntu runners have no display server). macOS and
Windows headless GUI automation is buildable but not yet exercised in CI, a gap Hello ImGui's own CI shares
(its `Automate.yml` skips macOS).

### Code formatting
`.clang-format` (Microsoft-based, 4-space indent, 120 col, Allman braces) governs C++ style; run
`clang-format` before committing. `.cmake-format`/`.cmake-format.json` similarly govern `CMakeLists.txt`
formatting.

### Comments
Keep comments concise and describe what the code currently does and why. A comment should read the same
whether written with the file or years later; a reader should not be able to tell that a bug was just fixed
here. Avoid changelog notes ("previously X", "this used to race"), justifying a line by contrasting it with a
version that no longer exists, and restating an investigation that belongs in the commit message. Prefer a
short note on a non-obvious constraint, invariant, or the reason a surprising approach is necessary.

Comments accumulate cruft across multi-step edits, so at the end of a multi-iteration editing session re-read
every touched file as a whole, not just the diffs, and revise for concise, logically ordered comments.

Doxygen markers are JavaDoc style throughout: `///` before a declaration, `///<` after a member on the same
line, `/** ... */` for a block. Do not use the Qt-style `//!` and `/*! ... */`. **A `///` comment is one line
and one sentence**; when more is needed, the `///` line states what the thing is and a `/** ... */` block
below it carries the detail. This is not only style: `JAVADOC_AUTOBRIEF` defaults to off, so a multi-line
`///` produces no brief at all and the whole block becomes the detailed description.

### Enums
An enum whose values are stored or passed as integers (settings, ImGui combos, the shaders' constants) follows
Dear ImGui's convention: an `int` alias without the underscore, the enum with it, and every value prefixed with
the enum's exact name, with an optional `_COUNT` last.
```cpp
using Tonemap = int;
enum Tonemap_ : Tonemap
{
    Tonemap_Gamma = 0,
    Tonemap_FalseColor,
    Tonemap_COUNT
};
```
Variables and parameters use the alias, which keeps an ImGui combo's `int *` and a stored setting free of casts.
The exception is a value that a `switch` without a `default` covers: typed as the enum, it gets the compiler's
warning for any value the switch leaves out, which an `int` does not, though a `_COUNT` then needs a case too.
An `enum class` suits a type never used as an integer, such as the renderer's, and its values need no prefix.
A few older enums predate this: the nested `TransferFunction::Type_` and `ChannelGroup::Type`, `EColormap`, whose
alias would take the `Colormap` class's name, and those mirroring an outside code set (Wayland's, PSD's). Rename
one when touching it, without reordering its values, since settings store them as integers.

### Spelling
Use American English: **color** not colour, **behavior** not behaviour, **normalize**/**initialize**/
**recognize** not `-ise`, **honor**, **gray**, **center**, **analyze**. This applies to comments and commit
messages as much as to identifiers: the API bakes it in (`colorspace.h`, `color_conversion_matrix()`,
`ColorGamut_`, `colormap.cpp`), so a comment spelling it the other way hides from a grep for `color`.

### Code reviews
A review covers the feature a change belongs to, not only its diff. Read every file that implements or tests that
feature in full, and judge the code against what the feature now provides: one built over several iterations keeps
the shape of its earlier steps, which no single diff shows. Beyond correctness, look for:
- simplification the final shape allows: duplicated logic, helpers and parameters that no longer earn their place,
  special cases that a general path now covers, and a more direct structure where one exists;
- dead code: functions, options and branches nothing reaches any more, which compiler warnings often point at;
- comments that no longer match the code, or give a reason that a later change made untrue, and the same rationale
  written in more than one place, where one copy goes stale;
- tests whose comments or coverage still describe an earlier shape.

Report each finding with its file and line and a concrete proposed change, most consequential first, and say which
ones predate the change under review. Apply nothing until asked.

## Architecture

### Application core: the `HDRViewApp` god-object
`src/app.h` declares a single `HDRViewApp` class that owns essentially all mutable state: the loaded image
list, current/reference image selection, viewport pan/zoom/exposure/tonemap settings, GUI dialog state, and
the render pass/shader. There's a global singleton accessor `hdrview()` (set up by `init_hdrview()` in
`hdrview.cpp`, the `main()` entry point). Its implementation is split by concern across files:
- `app.cpp` — construction, lifecycle, core state
- `app-gui.cpp` — ImGui widget/window drawing (menus, panels, status bar, dialogs)
- `app-draw.cpp` — image/viewport rendering (background, pixel grid, overlays)
- `app-file-io.cpp` — open/save/load-folder/drag-drop plumbing (delegates decode to `imageio/`)
- `app-windows.cpp` — auxiliary windows (channel stats, pixel inspector, command palette, etc.)
- `app-zoom.cpp` — pan/zoom/viewport-fit math and coordinate transforms

`app.h` documents three coordinate systems used throughout: **app position** (whole native window, same
space as `ImGui::GetIO().MousePos`), **viewport position** (the central dockspace area showing the image),
and **pixel** (image-local, origin top-left). Conversion helpers between them live on `HDRViewApp`
(`pixel_at_vp_pos`, `vp_pos_at_pixel`, `app_pos_at_pixel`, etc.); reuse these instead of hand-rolling
transforms.

### Image model
`image.h`/`image.cpp` define `Image` (referenced everywhere as `ImagePtr = shared_ptr<Image>` /
`ConstImagePtr`, see `src/fwd.h`), representing one loaded image with its channels, metadata, and GPU
texture. `image-gui.cpp` holds the ImGui-facing rendering/inspection code for a single image (histograms,
stats), separate from `image.cpp`'s data-model logic.

### Edit commands and their previews
An edit command (`src/edit/command.h`) describes its effect through `point_edit()`, `shift_preview()`,
`remap_preview()`, `bump_preview()` or `irradiance_preview()`, and `apply()` runs that same description
(`apply_point_edit()`, `shifted()`, `remapped_envmap()`, `bump_normal()`, `irradiance_envmap()`), so a preview
cannot drift from the edit. `make_edit_preview()` (`src/edit/preview.cpp`) adds what the shader needs: the slots
and rectangle the subject covers, and for a remap or irradiance map the window the result will have. The dialog
shell (`draw_edit_command_dialog()`) posts it each frame and `edit_preview()` returns it for that frame and the
next, since the viewport draws before the dialogs; it ends as the dialog closes, except that an edit handed to a
worker keeps it up until the result lands. `draw_image()` passes it as uniforms, which `shader_edit()` packs into
one op and the slots `src/shared/edits.h` lists for it, and the image shader's `edit_preview()` applies it to the
stored samples. A command may take drags over its preview (`drag_preview()`), and one that reshapes the image
frames its result through `EditContext::view`, `set_view` and `fit_view`. Pixel readouts are hidden while a
preview shows. Keep preview logic in `src/edit/`, not in `HDRViewApp`.

### Tools
What the mouse does over the viewport is a `Tool` (`src/edit/tool.h`), one per `MouseMode_` in a `Toolbox`
(`src/edit/toolbox.h`), which also holds the selected tool, the paint colors, the measurements kept and their user
settings, and draws the palette's contents; `HDRViewApp` owns one and knows the tools through it alone. A tool has its
name, icon and shortcut, and four things called once a frame for the selected tool only, with no widgets to build or
keep in step: `update()` responds to the mouse and keyboard, read from Dear ImGui directly, `draw()` draws its
decorations over the viewport, `draw_options()` draws its settings into the top toolbar in place of the view's
exposure controls, led by the tool's icon (`ToolContext::icon`), and `finish()` ends whatever spans frames before an
undo, an edit command or another tool changes the image. A tool reads its keys through `tool_shortcut()`, a global
route in Dear ImGui's shortcut routing, which a focused window, a text field or an open popup outranks. A tool sees
the application through a `ToolContext`: the `EditContext`, the foreground and background `PaintColors` (linear, in
the image's own primaries, each with an exposure in stops), and the view's transforms. The pan, select and inspector
tools are `LambdaTool`s wrapping state `HDRViewApp` keeps (`app-tools.cpp`); the annotate tool, eyedropper, brush,
eraser, clone stamp, line, gradient and ruler are free of the application, in `src/edit/tools/`, as are the color
wells the tool palette ends with (`draw_paint_color_wells()`). A tool may also list `commands()`, each of which
`HDRViewApp` registers as an action enabled only while it applies, and draw a `draw_flyout()` behind its palette
button. Each saves its settings under its name in the user settings. Each
drag of the ruler adds a `Measurement` to `ToolContext::measurements`, a list every image shares, which the pixel
inspector shows after its watched pixels and the viewport draws with them. The palette's title-bar button widens it to
two buttons across, with the wells twice the size and a button between them that swaps the two colors.

A brush tool paints through a `PaintStroke` (`src/edit/stroke.h`), one from mouse down to mouse up and one undo entry.
The stroke keeps a coverage mask and the pixels as they were, in 64 by 64 tiles saved as a stamp first reaches them,
and shows `original` with the paint laid over by `opacity * coverage`; each stamp of the `Brush` mask builds the
coverage up by the share of the flow that its travel is of the brush's width, so one pass lays down the flow however
closely the stamps are spaced. So a clone stamp reads the image as it was when the stroke began, and undo
(`ChannelRectsUndo`) holds only the tiles touched. `add_point()` only collects stamps, along the curve a scribble is
smoothed by (`catmull_rom_bezier()`); `flush()`, once a frame, composites the tiles they reach across the worker
threads, one tile to a task, and then uploads them from the main thread, the only one that may touch the graphics API.
The image's statistics are paused meanwhile (`Image::stats_paused`) and computed once the stroke ends. The line and
the gradient are single edits through `modify_group()`, by `line_coverage()` (a rectangle whose ends run from square
to round) and `gradient_sample()` in `src/shared/edits.h`. Both are a `LaidTool`: the image shader previews what a
drag lays (`EDIT_LINE`, `EDIT_GRADIENT`) through `ToolContext::preview`, while it is dragged and while it then waits,
its ends and settings adjustable, for Apply or Enter, unless Auto-apply lays it on release; anything that finishes the
tool drops it. A brush shows one stamp under the mouse the same way (`EDIT_BRUSH`, by `brush_opacity()`, which also
builds the `Brush` mask; the clone stamp's reads the pixels around its source) until a stroke begins.
`tests/test_paint.cpp` covers the brush, the strokes, the line and the gradient with no window;
`tests/gui/test_gui_tools.cpp` drags each tool over an image.

The annotate tool is an `AnnotateTool` (`src/edit/tools/annotate.h`), which holds everything about working on
annotations: the active one, the drag under way, the shape and look the next one gets, the Annotations panel
(`draw_panel()`) and the context menu. `HDRViewApp` holds only whether the viewport shows annotations, and reaches the
tool through `annotate_tool()` for what goes on under any tool: the panel, `frame()` once a frame, the marks over a text
annotation being typed into, and the two calls around an undo or a redo. Its pen draws a `Shape::Path`, a chain of cubic
Beziers held three points to an anchor (`annotations.h`, under "Paths"): a click adds an anchor and a drag from it pulls
its handles out, until Enter or a double click ends the path or a click on its first anchor closes it. Afterwards a drag
moves an anchor or a handle, Alt letting go of the handle across; a double click on the curve inserts an anchor, and
Delete removes the selected one. A right click on an annotation, or on its row in the panel, opens its context menu. The
pen is a `PathPen` (`src/edit/pen.h`) that the tool owns: `target()` decides what a click would do from where the mouse
is and the modifiers held, `update()` does it, and the tool's `draw()` shows `mark()` of it beside the mouse, a plus, a
minus, a ring or a caret. With Ctrl a click on the curve inserts an anchor and one on an anchor removes it. Delete and
Backspace are the annotate tool's alone. The path functions are covered by `tests/test_annotations.cpp`, the gestures by
`tests/gui/test_gui_tools.cpp`. `simplify_path()` takes a path down to a number of spans by the two-to-one removal of
Wang et al. (SIGGRAPH Asia 2023), `merge_cubics()`, from a priority queue ordered by how far each removal would move the
curve from where it ran at the start; the menu asks for three quarters of the spans.

What can be done to the selected annotation is the tool's `commands()`, built in its constructor, each applying
only in the right state, which is when the command palette lists it; the context menu draws the same ones. Holding the
annotate tool's palette button down, or a right click on it, opens its `draw_flyout()`, a button to each shape. The
selected tool's icon is drawn beside the mouse in one place, `draw_tool_decorations()`, from the icon its action has,
which follows the tool's own and for the annotate tool is the shape it draws.

An edit of the annotations is an entry in the image's history. Nothing that edits them says so: once a frame, with no
drag under way, no widget held and nothing being typed, `AnnotateTool::frame()` calls `record_annotation_edit()`
(`src/edit/undo.h`), which compares the list with `Image::annotations_recorded` and adds an `AnnotationsUndo` holding
the whole list before and after, named by `describe_annotation_edit()`. Such an entry reports `changes_pixels()` false, so it leaves the image unmodified,
bumps no content version, and steps on an image that refuses pixel edits. Rasterizing is the one annotation edit that
carries pixels too.

An annotation is painted into the pixels by `rasterize_annotations()` (`src/edit/rasterize.h`), from its row in the
Annotations panel or the two actions: one undo entry, which also brings the annotation back. `rasterize_vg()` runs the
same `VgCommand`s the overlay draws into `PaintCoat`s of coverage, by distance to the flattened paths and a winding
count for fills, with text set by a stb_truetype of its own from the font files Dear ImGui holds, since Dear ImGui's
is compiled out where FreeType draws its text. Sizes given in screen pixels come out as the current zoom shows them,
and colors go from the screen's sRGB into the image's linear primaries.

### Image I/O: pluggable loader registry
`src/imageio/image_loader.h` declares `BackgroundImageLoader`, which loads images asynchronously (off the
main thread, tile-uploaded to the GPU across frames to avoid stalling), watches directories for changed
files, and manages recent files. Format decoding lives in `src/imageio/<format>.cpp`, one file per codec
(`exr.cpp`, `png.cpp`, `jpg.cpp`, `jxl.cpp`, `j2k.cpp` for JPEG 2000 and HTJ2K, `heif.cpp` — also handles
AVIF/HEIC/AVCI/J2K/HTJ2K, all libheif plugin codecs gated by their own `HDRVIEW_ENABLE_*` options —
`uhdr.cpp` (Ultra HDR), `webp.cpp`, `tiff.cpp`, `raw.cpp`, `dds.cpp`, `qoi.cpp`, `pfm.cpp`, `stb.cpp` for
the stb_image-covered formats, plus
`exif.cpp`/`icc.cpp`/`xmp.cpp` for metadata (`psd.cpp` similarly only parses PSD metadata — color mode, ICC
profile, etc. — consumed by `stb.cpp`, since stb_image itself decodes PSD pixel data). `image_loader.cpp`
holds a `default_loaders()` table of `{name, try_load}` entries, each guarded by an `is_<format>_image()`
magic-byte sniff (not file extension) and an `#if HDRVIEW_ENABLE_<FORMAT>` compile-time guard matching the
CMake options above. To add a new format: implement `is_X_image()` + `load_X_image()` in a new
`imageio/x.{h,cpp}`, add a CMake option/target wiring, and register it in `default_loaders()`.

A loader that finds HDR light-level metadata (a content light level, a mastering display's color volume, or the
luminance its (1, 1, 1) stands for) records it through `imageio/hdr_metadata.h`, so every format reports it under
the same keys: PNG's `cLLI`/`mDCV` chunks, HEIF/AVIF's `clli`/`mdcv` boxes, and OpenEXR's `whiteLuminance` do so
today. JPEG XL's intensity target appears among its own header fields.

Loaders take a plain `std::istream`, but the background loader passes one of two subclasses from
`imageio/streams.h`: a `FileIStream` for a file on disk, which remembers its path, or a `SpanIStream` over bytes
already in memory (zip entries, downloads, every web load), whose `view()` reaches them without a copy. A loader
that needs the whole file takes it through `StreamBytes`, which views a `SpanIStream`'s bytes and reads a
`FileIStream`'s file with one `fread()`, about three times as fast as libc++'s `std::ifstream::read()`. The EXR
loader instead lets OpenEXR open a `FileIStream`'s path itself: OpenEXR reads chunks from many threads only
through its own file reader or an `IStream` supporting stateless reads (`MemoryIStream` in
`imageio/exr_streams.h`, OpenEXR 3.3+), and otherwise serializes them behind one lock. Every `is_<format>_image()`
sniff runs on every file a later loader claims, so it must decide from a header-sized prefix;
`tests/test_loader_limits.cpp` holds them all to that.

libheif is the one dependency that finds its own codecs, with `find_package()` calls that only ever turn up
an installed library, of which Emscripten and a bare Windows runner have none. So the build fetches libaom
(AVIF) itself under Emscripten and on a macOS with none installed (a release runner installs no libraries, since a
Homebrew bottle requires the macOS it was built on; `.github/scripts/check-macos-dmg.sh` holds every binary in the
DMG to the app's `LSMinimumSystemVersion`), and OpenJPEG whenever no installed copy answers — `imageio/j2k.cpp` needs it
too — in `CMakeLists.txt` just above the libheif block, reaching libheif through the `<pkg>-extra.cmake`
files it writes into `CMAKE_FIND_PACKAGE_REDIRECTS_DIR`: CPM already leaves a redirect config there for every
package it adds, and the `-extra.cmake` fills in the `AOM_*`/`OPENJPEG_*` variables libheif's own find
modules would otherwise have set. Both packages also write their own preferences into the CMake cache, which
is global and read at generate time, so each block undoes that afterwards; see the comments there.
`HEIC`/`AVCI` stay off in released builds for patent reasons, and `HTJ2K` encoding is off in the web build
because libheif's `FindOPENJPH.cmake` insists on an install tree.

AVIF has two AV1 decoders in play. libaom is always there, and is also the AVIF *encoder*, which dav1d cannot
be, but dav1d decodes several times faster, so `HDRVIEW_ENABLE_DAV1D` asks libheif for its dav1d plugin too
and libheif then prefers it (plugin priority 150 vs libaom's 100). Output is bit-identical, AV1 decoding
being specified exactly. dav1d builds only under meson, so unlike libaom there is no CPM fallback: the CMake
block finds a system dav1d or leaves AVIF on libaom, as currently happens on Windows and Emscripten. A macOS
release builds a static dav1d for its deployment target first (`.github/scripts/build-dav1d.sh`) and points the
configure at it.

Saving has two entries, each opening `draw_save_dialog()` in a fixed `SaveMode`. **Save as...** writes the image's
data, whole or cropped to the selection. **Export rendition...** writes what the view shows, blended with the
reference when there is one: exposure, tonemap and highlight mode baked in, resolved against the display the dialog
targets (SDR white for an SDR encoding, a chosen peak for PQ/HLG/float), which the file records as its mastering
display where the format has room; Pass through writes the values unchanged, so a float rendition with exposure 0
and gamma 1 is the comparison's data. `image_to_save()` builds the image for either; a rendition is converted into
the chosen primaries, or the current image's, and carries alpha only when a source has it. A format's options GUI
receives a `SaveContext` (`imageio/save_options.h`), through which it reports whether its encoding keeps values
above SDR white and whether the file can record its primaries. Scaling the data is an edit (Exposure/gamma...), not
a save option, so it applies the same way to every format.

A gain map holds two renditions, a base image and a map to the other, so only Export rendition offers one: Ultra
HDR JPEG, and JPEG XL's Gain map option. A format's options set `SaveContext::sdr_base` to ask for the SDR
rendition, which the dialog builds as the same view resolved at SDR white and passes to the writer beside the HDR
one; the map reaches the peak the HDR rendition's mastering display names. libultrahdr computes Ultra HDR's map,
over an SDR base, and can tone-map that base itself instead. JPEG XL's base is either rendition, with the map from
`compute_iso_gainmap()` and `serialize_iso_gainmap()` (`imageio/gainmap.h`) in a `jhgm` box; its gains are the
boost from SDR to HDR whichever is the base, as ISO 21496-1 files store them, and a map down to SDR applies them
with negative weight. macOS applies Ultra HDR's map but ignores JPEG XL's, which `jxl_gainmap_caveat()` warns of;
`tests/test_gainmap.cpp` reads every gain-map writer's file back as both renditions, and on macOS 26 and later
holds those caveats to ImageIO, as `tests/test_export_roundtrip.cpp` holds the others.

A format offers only the transfer functions it can label, through its `X_offers_tf()`, which both its options
GUI and `tests/test_export_roundtrip.cpp` use; TIFF, JP2 and WebP label one with an ICC profile, which names PQ
and HLG through a `cicp` tag (`ICCProfile::can_label()`). Its `X_caveat()` names applications known to misread a
file anyway (`Caveat` and the `Misreader_` flags in `save_options.h`: macOS's ImageIO, Chromium, Firefox), which the
dialog shows as a warning. That test sweeps every setting of every writer against every transfer function its
dialog offers, checking the pixels, the labels and the HDR metadata through HDRView's own reader and, on macOS,
through ImageIO, the decoder every macOS application uses; it holds each caveat naming macOS to what ImageIO does,
both ways, while the browsers' are checked by hand.

### System clipboard
`src/clipboard/` holds it. HDRView's own clipboard is `HDRViewApp::m_clipboard`, an `Image` at full precision, and
each Copy also puts that image on the system clipboard as encoded files (`ClipboardFile`), which
`encode_for_clipboard()` in `app-edit.cpp` writes: which ones, an EXR, a half-float TIFF, a PQ or sRGB PNG and a BMP,
depends on the platform, which `clipboard_encodings()` reports with the applications that take each. A paste reads
the system clipboard first; HDRView recognizes its own files there by their bytes (`is_own_clipboard_file()`) and
pastes `m_clipboard` instead, and drops `m_clipboard` once a read finds no image, since another application has
copied since. The platform code only moves bytes, behind `platform.h`: `native.cpp` through dacap/clip on macOS and
X11, with `cocoa.mm` listing the types an application put on the pasteboard (macOS converts any image to a TIFF on
request), and through Win32 directly on Windows, where clip's `set_data()` prefixes a length; `wayland.cpp` with a
`wl_data_source` of its own; `web.cpp` through the browser's async clipboard. The GUI tests swap in a clipboard in
memory (`use_private_clipboard()`), so they never reach the platform code, which only a hand test or CI's build of
each platform exercises. dacap/clip bans AI-co-authored contributions, so fixes to it stay in HDRView.

### Rendering backend abstraction (GL vs Metal)
`renderpass.h`, `shader.h`, and `texture.h` declare platform-agnostic interfaces (adapted from NanoGUI),
each with two mutually-exclusive implementations selected at CMake configure time:
- `*_gl.cpp` (`renderpass_gl.cpp`, `shader_gl.cpp`, `texture_gl.cpp`) — used on Linux, Windows, and
  Emscripten (OpenGL/GLES).
- `*_metal.mm` (`renderpass_metal.mm`, `shader_metal.mm`, `texture_metal.mm`) — used on macOS (GLFW+Metal).

Don't assume GL is always active: code touching these classes must work through the shared header
interface, not backend-specific details.

### Forward declarations and shared aliases
`src/fwd.h` is included pervasively and centralizes: the `linalg`-based vector/matrix aliases (`la`
namespace, `float2`/`float3`/`float4`/`int2`/etc. via `la::aliases`), ImGui/linalg interop macros
(`IM_VEC2_CLASS_EXTRA`), and the core scoped enums used across the app (`Channels_`, `Tonemap_`,
`BlendMode_`, `BackgroundMode_`, `AxisScale_`, `MouseMode_`, `Target_`). Check here first before adding a
new cross-cutting enum or type alias.

### Color/dynamic-range handling
`colorspace.h`/`colorspace.cpp` implement gamut/transfer-function conversions (used at load time via
`ImageLoadOptions::gamut_override`/`tf_override` and at display time). `colormap.h`/`colormap.cpp` provide
false-color palettes (Viridis, Turbo, etc., listed in `HDRViewApp::m_colormaps`) for the `Tonemap_FalseColor`
mode. `dithermatrix256.*` supplies the blue-noise dithering used when downconverting HDR to an SDR display or
file format.

**Math shared by C++ and the shaders.** `src/shared/` holds what the shaders and C++ compile from one source:
each `.sglsl` `@include`s the headers into its `@fs` section (by a relative path, since sokol-shdc has no
include path), and C++ `#include`s them into `namespace shader`. `shim.h` sets up the dialect and lists its
rules, chief among them `mul(M, v)` for a matrix product, since linalg's `M * v` is component-wise where GLSL's
is a matrix product. `colorspace.h` there has every transfer function HDRView reads or writes, and the
`from_linear()`/`to_linear()` dispatch over them, which `src/colorspace.cpp`'s versions and the colorpass
both call; `pipeline.h` has the image shader's per-pixel steps (channel isolation, blending, exposure,
tonemapping, and the highlight rolloff: BT.2390's EETF taken in stops of SDR white, whose ceiling and content
peak `app-rolloff.cpp` works out each frame), all but the colormap lookup, which is a texture on the GPU and
`Colormap::sample()` on the CPU.
`constants.h` lists the enum values the shader branches on: GLSL gets them as constants, and C++ `static_assert`s
each against `fwd.h`, so an enum reordered there without a matching edit fails to compile (the transfer functions'
`TF_*` constants are checked the same way in `colorspace.cpp`). `src/colorspace.h` brings a few shared names into
the global namespace with `using`, and its `tonemap()` and `HDRViewApp::tonemap_value()` compose the shared steps,
so C++ computes what the screen shows. The shared code is float only, as shading languages have no double;
`tests/test_colour_reference.cpp` holds it to colour-science's values, and `tests/test_colorspace.cpp` to its own
inverses and symmetries. Shader math belongs in `src/shared/` rather than copied into an `.sglsl` and mirrored in
C++.
`edits.h` holds the point-wise edits (an `EDIT_` op and the vectors and matrices it reads) and the bump map's
normals, `resample.h` Shift's border modes and samplers, and `envmap.h`/`envmap_sample.h` the environment-map
mappings and their filtered reads. `resample.h` and `envmap_sample.h` leave where the samples come from to the
includer, which defines a value type, a `*Source` struct and a `*_fetch()` before including them: one channel's
`Array2Df` on the CPU, the four shown channels' textures (and their mipmaps) in the shader.

**Working color space and the HDR display "colorpass".** Everything HDRView draws — image content *and*
Dear ImGui's own UI, which has no notion of display color space — is emitted in **extended sRGB**: sRGB
encoding over an unbounded signed range, with `1.0` meaning the display's SDR reference white (see the tail
of `assets/shaders/image-shader.sglsl`). How that reaches the display differs by platform:
- **macOS**: Metal consumes it directly. `requestFloatBuffer` makes Hello ImGui set up a `CAMetalLayer`
  with `RGBA16Float` + `kCGColorSpaceExtendedSRGB`, which *is* this convention. No extra pass.
- **Windows/Linux (GLFW+OpenGL)**: the display may instead want scRGB linear, a power curve, or PQ, possibly
  over a wider gamut. So the whole frame is redirected into an offscreen `RGBA16F` target and a final
  full-screen "colorpass" converts it: `update_colorpass()`/`begin_colorpass_frame()`/`end_colorpass_frame()`
  in `app-colorpass.cpp`, plus `assets/shaders/colorpass.sglsl`. The two halves straddle Dear ImGui's rendering
  (`CustomBackground` … `BeforeSwap`), so `update_colorpass()` makes the decision once per frame up front.

`display_colorspace.{h,cpp}` is the boundary: the **only** place `wp_color_manager_v1` protocol integers
(what the GLFW fork reports) exist, translating them once into `colorspace.h`'s `TransferFunction` and
`Chromaticities`. Everything downstream, the shader included, speaks HDRView's own vocabulary, and the gamut
conversion is `color_conversion_matrix()` uploaded as a uniform. When adding display-side color handling,
extend that translation instead of plumbing protocol code points further in.

HDR display output requires a patched GLFW (`Tom94/glfw`, pinned in `CMakeLists.txt`); every use of its API
is guarded by `#if defined(GLFW_FLOATBUFFER)` / `#if defined(GLFW_WAYLAND_COLOR_MANAGEMENT)` and degrades to
plain SDR against stock GLFW. Keep it that way: upstreaming to glfw/glfw has no timeline.
