#!/usr/bin/env bash
#
# Regenerates the screenshots the README shows, by running the capture harness in
# tests/gui/test_gui_screenshots.cpp. That file registers no tests unless HDRVIEW_SCREENSHOT_DIR is set, so
# this script is the only thing that shoots anything -- an ordinary ctest run is untouched.
#
# Capture reads back the app's own frame, which needs a desktop session. On Linux without one, run this under
# `xvfb-run -a`. On macOS the window stays hidden.
#
#   ./resources/regenerate-screenshots.sh        # whatever sample images are in the tree
#
# HDRVIEW_SCREENSHOT_IMAGES is a ":"-separated list of files and/or directories, in order: the first entry
# is the image the shots are actually of, and the rest are loaded so the Images panel has something to show.
# HDRVIEW_SCREENSHOT_DIFF_IMAGE names the multi-view file whose two views the comparison shot differences.
# HDRVIEW_SCREENSHOT_PALETTE_IMAGE names the file the command-palette and editing shots sit over: those two
# want recognizable content, one being marked up with an arrow that points at something and the other
# blurring part of the frame. The annotation and blur geometry is placed as fractions of the image, tuned
# for the still life below, so pointing this elsewhere still draws them, just not around anything.
# HDRVIEW_SCREENSHOT_DITHER_IMAGE is the smooth gradient the dithering pair shows, framed by
# HDRVIEW_SCREENSHOT_DITHER_VIEW as "x,y,zoom" and shown at HDRVIEW_SCREENSHOT_DITHER_EXPOSURE stops. That pair
# needs an SDR window, so on an HDR desktop run it under `xvfb-run -a -s "-screen 0 1920x1080x24"`.
# HDRVIEW_SCREENSHOT_ZOOM_PIXEL is the "x,y" the zoomed-in shot centers on; without it the harness picks the
# strongest edge it can find, which is serviceable but rarely the most telling spot in a photograph.
# The screenshots committed to this repository were taken with:
#
#   cd <hdrview-test-images>    # relative paths, since the Log window shows them
#   HDRVIEW_SCREENSHOT_IMAGES="HDR Lightroom export/_28A7394-HDR-sRGB.jpg:openexr/MultiView/Adjuster.exr:openexr/MultiView/LosPadres.exr:openexr/Beachball/singlepart.0001.exr" \
#   HDRVIEW_SCREENSHOT_DIFF_IMAGE="openexr/MultiView/Fog.exr" \
#   HDRVIEW_SCREENSHOT_PALETTE_IMAGE="self-generated/upbp large teaser.exr" \
#   HDRVIEW_SCREENSHOT_ZOOM_PIXEL="1511,2344" \
#       <hdrview>/resources/regenerate-screenshots.sh
#
# and the dithering pair, separately, on Linux in an SDR window:
#
#   HDRVIEW_SCREENSHOT_DITHER_IMAGE="self-generated/sphere-caustic.exr" \
#   HDRVIEW_SCREENSHOT_DITHER_VIEW="512,512,0.42" HDRVIEW_SCREENSHOT_DITHER_EXPOSURE=-1 \
#   HDRVIEW_GUI_TEST_FILTER=dither \
#       xvfb-run -a -s "-screen 0 1920x1080x24" <hdrview>/resources/regenerate-screenshots.sh
#
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
case "$(uname -s)" in
    Darwin)
        default_preset="macos-$(uname -m)-cpm"
        export HELLOIMGUI_TEST_HIDDEN_WINDOWS=1 # OpenGL cannot read back a hidden window, but Metal can
        ;;
    *) default_preset="linux-cpm" ;;
esac
preset="${HDRVIEW_SCREENSHOT_PRESET:-$default_preset}"
build="$root/build/$preset"
binary="$build/Release/hdrview_gui_tests"

export HDRVIEW_SCREENSHOT_DIR="${HDRVIEW_SCREENSHOT_DIR:-$root/resources}"
# A small window at 1x rather than a large one at 2x. What makes text legible in a screenshot is its size
# relative to the frame, not how many pixels it is drawn with, so this way the picture is close to the size it
# is displayed at -- neither downscaled into mush nor several megabytes.
# The scale is stated rather than left to hello_imgui's DPI detection, which would otherwise vary by monitor.
export HDRVIEW_SCREENSHOT_SIZE="${HDRVIEW_SCREENSHOT_SIZE:-1400x920}"
export HDRVIEW_SCREENSHOT_SCALE="${HDRVIEW_SCREENSHOT_SCALE:-1}"

magick="$(command -v magick || command -v convert || true)"
if [[ -z "$magick" ]]; then
    echo "error: ImageMagick ('magick' or 'convert') is needed to convert the captures to JPEG." >&2
    exit 1
fi

if [[ ! -x "$binary" ]]; then
    cmake --preset "$preset" -DHDRVIEW_BUILD_GUI_TESTS=ON
    cmake --build --preset "$preset-release" --target hdrview_gui_tests --parallel
fi

mkdir -p "$HDRVIEW_SCREENSHOT_DIR"

# The harness reports its own pass/fail; a failure here means a shot did not get taken.
"$binary"

# The themes scene writes one picture per theme, which we join left to right.
themes=("$HDRVIEW_SCREENSHOT_DIR"/screenshot-themes-[0-9].png)
if [[ -e "${themes[0]}" ]]; then
    "$magick" "${themes[@]}" +append "$HDRVIEW_SCREENSHOT_DIR/screenshot-themes.png"
    rm "${themes[@]}"
fi

# These two are mostly flat colors and small text, so they are captured at full resolution and reduced to 256 colors,
# which makes the PNG less than half the size of a JPEG. Dithering would make it larger and grainy.
for png in "$HDRVIEW_SCREENSHOT_DIR"/screenshot-{inspect,themes}.png; do
    [[ -e "$png" ]] && "$magick" "$png" -strip +dither -colors 256 -define png:compression-level=9 "PNG8:$png"
done

# The capture tool only writes PNG, and a PNG of a photograph is several megabytes apiece -- these would
# become the largest thing in the repository by some margin. They are screenshots meant to be looked at in a
# browser, so they are converted. 4:4:4 chroma rather than JPEG's usual 4:2:0: the interface is full of
# single-pixel-wide glyph edges and one-pixel borders, and subsampling visibly softens them.
for png in "$HDRVIEW_SCREENSHOT_DIR"/screenshot-*.png; do
    [[ -e "$png" ]] || continue
    # the dithering pair stays PNG: its whole subject is one code value of noise or banding, which JPEG erases
    [[ "$png" == *-dither-* || "$png" == *-themes.png || "$png" == *-inspect.png ]] && continue
    "$magick" "$png" -sampling-factor 1x1 -quality 92 "${png%.png}.jpg"
    rm "$png"
done

# The dithering pair's 8-bit values are tripled, as saved: one code of banding is at the edge of what a screen
# shows, and a uniform gain on the quantized values widens each step to three codes without hiding or adding any.
for png in "$HDRVIEW_SCREENSHOT_DIR"/screenshot-dither-*.png; do
    [[ -e "$png" ]] && "$magick" "$png" -alpha off -strip -evaluate multiply 3 "$png"
done

echo
echo "Screenshots written to $HDRVIEW_SCREENSHOT_DIR:"
ls -lh "$HDRVIEW_SCREENSHOT_DIR"/screenshot-*.jpg "$HDRVIEW_SCREENSHOT_DIR"/screenshot-*.png 2>/dev/null || true
