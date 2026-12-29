# CLAUDE.md

Guidance for Claude Code in this repository.

## What this is

HDRView is a cross-platform (macOS, Linux, Windows, Emscripten) image viewer with an emphasis on HDR formats. It is
one C++17 executable built on [Hello ImGui](https://github.com/pthom/hello_imgui) (Dear ImGui, ImPlot, and a
windowing abstraction). It renders through OpenGL/GLES everywhere except macOS, which uses GLFW with Metal.

## Build

All builds go through CMake presets (`CMakePresets.json`). Preset names are `<platform>-<arch?>-<cpm|local>`, with
build presets adding `-debug`, `-release`, `-minsizerel` or `-relwithdebinfo`.

```bash
cmake --preset macos-arm64-cpm     && cmake --build --preset macos-arm64-cpm-release
cmake --preset linux-local         && cmake --build --preset linux-local-release
cmake --preset windows-msvc        && cmake --build --preset windows-msvc-release
emcmake cmake --preset emscripten  && cmake --build build/emscripten --parallel
```

- `-cpm` presets build third-party dependencies with CPM.cmake; `-local` presets prefer installed packages. Even
  `-cpm` presets need some system packages, listed per platform in `.github/workflows/ci-*.yml`.
- A shared prefix such as `/opt/homebrew/include` may hold a second copy of a library that CPM builds.
  `hdrview_prefer_bundled_headers()` in `CMakeLists.txt` puts the bundled headers first, and
  `tests/test_library_versions.cpp` checks each linked library against its headers. Include fmt as
  `<spdlog/fmt/fmt.h>`: `<fmt/format.h>` only resolves where fmt is installed.
- Always configure the web build through `emcmake`. The preset's own toolchain path resolves only for a
  Homebrew-style `EMSDK`.
- After building, run `HDRView --help` (`build/<preset>/<type>/HDRView.app/Contents/MacOS/HDRView` on macOS,
  `build/<preset>/HDRView` elsewhere). CI runs it on every preset, so it must keep working.
- Packaging uses the workflow presets (`dmg-*`, `appimage`) or `cpack -C Release -G DragNDrop|External`.

Options, at the top of `CMakeLists.txt`: `HDRVIEW_ENABLE_<FORMAT>` per format, `HDRVIEW_ICONSET`
(`HDRVIEW_ICONSET_FA6|LC|MS|MD|MDI`), `HDRVIEW_BUILD_TESTS`, `HDRVIEW_BUILD_GUI_TESTS`, `HDRVIEW_BUILD_FUZZERS`
(Clang only; targets in `tests/fuzz/`).

## Tests

```bash
cmake --preset macos-arm64-cpm -DHDRVIEW_BUILD_TESTS=ON -DHDRVIEW_BUILD_GUI_TESTS=ON
cmake --build --preset macos-arm64-cpm-release
ctest --test-dir build/macos-arm64-cpm -C Release --output-on-failure
```

`hdrview_tests` (doctest, `tests/*.cpp`) compiles the app's sources without `src/hdrview.cpp`. A successful build
plus `ctest` is the verification bar for anything these tests cover. For the rest, mostly GUI code, use a manual
check or the GUI tests. CI runs the suite on one `-cpm` or `-universal` Release preset per platform.

- The EXR and PNG tests add cases over vendored images (`HDRVIEW_TEST_OPENEXR_DIR`,
  `HDRVIEW_TEST_PNG_CONTRIB_DIR`), which exist only when CPM fetched those libraries: not on `-local` presets.
- `tests/test_support.h` has the shared fixtures. `tests/test_zip.h` is separate because miniz declares zlib's
  names. `tests/test_apple.h` decodes a file through macOS's ImageIO as an independent reader.
  `tests/test_asan.h` defines `HDRVIEW_TEST_ASAN`, under which we skip tests that write JPEG XL, because libjxl's
  encoder causes spurious AddressSanitizer reports.
- `tests/test_colour_reference.cpp` checks the color math against colour-science values, generated offline into
  `tests/colour_reference.h` by `tests/reference/generate_colour_reference.py`.

### What to test

The goal is the most coverage per second of run time. The suite runs constantly, and a slow suite stops being run.

- **Broaden an existing test before adding one.** Ask which test should have caught the bug and why it did not.
- **Test the category, not the instance:** sweep every registered command, mapping or loader for one property.
- **Assert a property, not the current output:** a round trip, a symmetry, agreement with an independent path, or
  a bound with room to spare.
- **Mutation-check every test.** Break the code, confirm the test fails, and count how many assertions fail.
- **Use the cheapest level that can show the failure.** Edit commands run against the plain `EditContext`
  (`src/edit/command.h`) through `src/edit/edit_ops.h`, so `tests/test_edit_commands.cpp` needs no GUI. Keep GUI
  tests for menus, shortcuts, dialogs, progress, cancellation and undo through the app.
- **Never test HDRView against a copy of itself.** An expected value must not come from the function under test,
  a function it calls, or the same logic rewritten in the test. Take it from a round trip or inverse, an
  invariant, a value the input fixes, a published reference or hand calculation, or an independent
  implementation such as ImageIO.
- **Every assertion must be able to fail on its own.** No checks of literals, compile-time constants (use
  `static_assert`), a library's own behavior, or something an earlier assertion implies.
- **Every case in a sweep must reach different HDRView code.** Settings that differ only inside a library need
  one case.
- **One failure, one test.** When two tests fail for the same breakages, keep the cheaper or broader one.
- **Share builders, not expected values.** Fixtures go in `tests/test_support.h` and
  `tests/gui/test_gui_support.h`; expected values stay visible in each test.

### GUI tests

`hdrview_gui_tests` drives a real `HDRViewApp` window through
[Dear ImGui Test Engine](https://github.com/ocornut/imgui_test_engine) and is its own `ctest` entry.

- It takes no arguments. `HDRVIEW_GUI_TEST_FILTER` narrows the run: comma-separated substrings of test names or
  categories, `^` to anchor, `-` to exclude. A full run takes about a minute, so run only what a change affects.
- There is no headless mode. CI runs it on Linux under `xvfb-run`, where OpenGL is a software rasterizer, so keep
  what a test previews cheap per pixel or the engine's watchdog fires.
- Tests are in `tests/gui/`, one file per category, each with a `RegisterTests_X()` listed in
  `tests/gui/test_gui_registry.h`. `HDRViewApp::enable_gui_test_engine()` exists only under
  `HDRVIEW_ENABLE_GUI_TEST_ENGINE`.
- The engine's license is not MIT but is free for open-source projects.

Quirks to know before writing a test:

- **Refs are relative.** `WindowInfo()`, `GatherItems()` and `MenuClick()` resolve a ref without a leading `//`
  against the last `ctx->SetRef()`. Call `ctx->SetRef("")` or use `"//Window"` first. This is the most common
  mistake in the suite.
- **Window names.** The menu bar is the window `"##MainMenuBar"`, and each edge toolbar is its own window
  (`"##" + EdgeToolbarTypeName(...) + "_2123243"`). Neither is inside `"MainDockSpace"`.
- **Escape `/` in a name** as `\/` in a `MenuClick()` path, as in `"Pixel\/color inspector"`.
- **Table contents** are in a child window whose name ends in a hash (`"Images/ImageList_<hex>"`). Gather from
  `"//Images"` and filter by `.Depth` and `.Window->Name`; see `tests/gui/test_gui_navigation.cpp`.
- **Load order is not request order.** Find a loaded image by file name (`find_image_index_containing()`).
- **No GL from a test body.** The test runs on the engine's thread, and the GL context belongs to the main thread,
  so a call that rebuilds textures silently produces handle 0 and a later edit throws or logs unbound textures.
  Change an image's shape through `MenuClick()`. Calling an edit function directly is safe only when it writes
  into existing textures.
- **Multi-part EXR.** `tests/gui/test_gui_multipart.cpp` needs `HDRVIEW_TEST_OPENEXR_DIR` and registers nothing
  without it. A multi-part EXR loads as one `Image` per part.

Screenshots: `tests/gui/test_gui_screenshots.cpp` regenerates the README's images when `HDRVIEW_SCREENSHOT_DIR` is
set (`resources/regenerate-screenshots.sh`; also `HDRVIEW_SCREENSHOT_IMAGES`, `_SIZE`, `_SCALE`). On macOS we
read the Metal layer's frame (`tests/gui/metal_capture.mm`). On OpenGL we read the colorpass's offscreen target
(`capture_colorpass_framebuffer()`), not the window, because the window may hold linear light or PQ. The dithering pair is the exception and must be shot
under `xvfb-run`, in an SDR window, and kept as PNG.

## Conventions

- **Formatting.** `.clang-format` (4 spaces, 120 columns, Allman braces) and `.cmake-format`.
- **Doxygen** is JavaDoc style: `///` before a declaration, `///<` after a member, `/** ... */` for a block.
  A `///` comment is one line and one sentence, because `JAVADOC_AUTOBRIEF` is off; put detail in a `/** */`
  block below it.
- **Enums stored or passed as integers** follow Dear ImGui: `using Tonemap = int;`, `enum Tonemap_ : Tonemap`,
  each value prefixed with the enum's name, and an optional `_COUNT` last. Variables use the alias. Use the enum
  type itself where a `switch` without `default` should warn about a missing case. Use `enum class` for a type
  that is never an integer. Do not reorder values, since settings store them. A few older enums predate this
  (`TransferFunction::Type_`, `ChannelGroup::Type`, `EColormap`); rename one when touching it.
- **Check `src/fwd.h` first** for vector aliases (`float2`, `int2`, ...) and the shared enums before adding one.

## Architecture

**Application.** `HDRViewApp` (`src/app.h`, singleton `hdrview()`) owns the image list, the view and the GUI
state. Its implementation is split by concern: `app.cpp` (lifecycle, actions), `app-gui.cpp`, `app-draw.cpp`,
`app-file-io.cpp`, `app-windows.cpp`, `app-zoom.cpp`, `app-edit.cpp`, `app-tools.cpp`, `app-colorpass.cpp`. Three
coordinate systems are in use: app position (the window, as `io.MousePos`), viewport position, and pixel. Use the
conversion helpers (`pixel_at_app_pos()` and the like).

**Images.** `Image` (`image.h`, `ImagePtr`) is one loaded image with its channels, metadata and textures.
`image-gui.cpp` has its ImGui code.

**Rendering.** `renderpass.h`, `shader.h` and `texture.h` each have a `*_gl.cpp` and a `*_metal.mm`
implementation. Write against the headers only.

**Edit commands** (`src/edit/command.h`). A command describes its effect once (`point_edit()`,
`shift_preview()`, `remap_preview()`, ...) and `apply()` runs the same description, so the preview and the edit
cannot differ. `make_edit_preview()` (`src/edit/preview.cpp`) adds what the shader needs. Keep preview logic in
`src/edit/`.

**Tools** (`src/edit/tool.h`, `toolbox.h`, `tools/`). Each `MouseMode_` has one `Tool` in the `Toolbox`.

- For the selected tool only, once per frame: `update()`, `draw()` and `draw_options()`. `finish()` ends whatever
  spans frames before an undo, an edit command or a tool change.
- A tool reaches the app only through `ToolContext`, and reads its keys with `tool_shortcut()`.
- A tool may list `commands()`, which the app registers as actions, and `variants()`, which the palette offers in
  a flyout behind its button. `Toolbox` also draws the palette (`draw_palette()`) and stores its layout.
- Pan and inspector are `LambdaTool`s over app state (`app-tools.cpp`). The others are independent of the app.
- Brushes paint through `PaintStroke` (`src/edit/stroke.h`): one stroke is one undo entry, composited in 64x64
  tiles on worker threads and uploaded from the main thread.
- The line and gradient are `LaidTool`s, previewed by the shader until applied.
- `tests/test_paint.cpp` and `tests/gui/test_gui_tools.cpp` cover the tools.

**Annotations** (`src/annotations.h`, `src/edit/tools/annotate.h`). `AnnotateTool` holds all annotation
interaction: the selected annotation, drags, the Annotations panel, the context menu, and the pen (`PathPen`,
`src/edit/pen.h`).

- A path stores three points per anchor: in-handle, anchor, out-handle.
- Code that edits annotations does not record history. `AnnotateTool::frame()` calls `record_annotation_edit()`
  (`src/edit/undo.h`) once per frame when no drag or text entry is in progress, and it adds an undo entry if the
  list changed. An entry that changes only annotations returns false from `changes_pixels()`.
- `rasterize_annotations()` (`src/edit/rasterize.h`) paints annotations into pixels as one undo entry, using its
  own stb_truetype for text.
- `simplify_path()` implements the two-to-one removal of Wang et al. (SIGGRAPH Asia 2023).

**Image I/O** (`src/imageio/`). One file per format, registered in `default_loaders()` (`image_loader.cpp`).

- To add a format: write `is_X_image()` and `load_X_image()`, add a CMake option, and register it.
- A sniff runs on every file and must decide from a header-sized prefix (`tests/test_loader_limits.cpp`).
- A loader receives a `FileIStream` or a `SpanIStream` (`streams.h`). To get the whole file, use `StreamBytes`.
  The EXR loader has OpenEXR open the path itself, which keeps its chunk reads multithreaded.
- Record HDR light-level metadata through `imageio/hdr_metadata.h`, so every format uses the same keys.

**Saving.** "Save as..." writes the image's data. "Export rendition..." writes what the view shows, with exposure
and tonemapping applied for a target display. `image_to_save()` builds either one.

- A format offers only the transfer functions it can label (`X_offers_tf()`), and `X_caveat()` names applications
  known to misread the file.
- Gain maps exist only for renditions: Ultra HDR JPEG, and JPEG XL's `jhgm` box (`imageio/gainmap.h`).
- `tests/test_export_roundtrip.cpp` and `tests/test_gainmap.cpp` read every writer's output back, through ImageIO
  as well on macOS.

**Dependencies with special handling** (see the comments in `CMakeLists.txt`):

- libheif finds its codecs only as installed libraries. The build therefore fetches libaom and OpenJPEG itself
  where none is installed, and passes them to libheif through `<pkg>-extra.cmake` redirect files.
- dav1d decodes AVIF faster than libaom but builds only with meson, so there is no CPM fallback for it.
- HEIC and AVCI stay off in released builds for patent reasons.
- HDR output needs a patched GLFW (`Tom94/glfw`). Guard every use with `GLFW_FLOATBUFFER` or
  `GLFW_WAYLAND_COLOR_MANAGEMENT`, so that stock GLFW still builds as SDR.
- dacap/clip bans AI-co-authored contributions, so fixes to it stay in HDRView.

**Clipboard** (`src/clipboard/`). Copy keeps a full-precision `Image` in `m_clipboard` and puts encoded files on
the system clipboard (`encode_for_clipboard()`). Paste reads the system clipboard first and recognizes HDRView's
own files by their bytes. The platform code is behind `platform.h`. GUI tests use an in-memory clipboard
(`use_private_clipboard()`), so only a manual test exercises the platform code.

**Color.** HDRView draws everything, Dear ImGui's UI included, in extended sRGB: sRGB encoding over an unbounded
signed range, with 1.0 at the display's SDR white.

- macOS: Metal displays that directly. Windows and Linux: the frame goes to an offscreen `RGBA16F` target and a
  final "colorpass" (`app-colorpass.cpp`, `assets/shaders/colorpass.sglsl`) converts it for the display.
- `display_colorspace.{h,cpp}` is the only place Wayland protocol integers exist. Extend that translation instead
  of passing protocol values further.
- `src/shared/` holds the math that C++ and the shaders compile from one source: transfer functions, the
  per-pixel pipeline, the edits and the resamplers. Put shader math there, not in an `.sglsl` with a C++ copy.
  Use `mul(M, v)` for a matrix product, since linalg's `M * v` is component-wise. The code is float only.
  `constants.h` values are `static_assert`ed against `fwd.h`.
- Say "transfer function", not "curve", unless a specific curve is named.
