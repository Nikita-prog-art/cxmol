#!/bin/sh
# B17 visual check: a captured BMP becomes a PNG plus one PNG per crop, with
# python3 + zlib + struct only.
#
# Checked on this gate image before writing the encoder: the ImageMagick CLI is
# absent (no convert/magick; only imagemagick-7-common libs), netpbm is absent
# (bmp2png/pnmtopng) — but ffmpeg and the Debian python3-pil package ARE
# installed. Neither is a project requirement (README "Requirements" is clang,
# python3 and the SDL/FreeType/optional dev packages), so the checklist cannot
# depend on them: the encoder stays dependency-free and identical on a clean
# Debian 13.
#
#   ./dev/shot.sh .tmp/live-win32.bmp                 # whole frame -> .tmp/live-win32.png
#   ./dev/shot.sh .tmp/live-win32.bmp 8,72,600,160    # plus .tmp/live-win32.crop-8_72_600_160.png
#   ./dev/shot.sh .tmp/live-win32.bmp 0,0,320,64 8,72,600,160
#   ./dev/shot.sh --selftest                          # the gate: the negative cases below
#
# The BMP comes from `todo --win32-shot=<path> [--gl]`, `--live-shot=<path>` or
# `dev/live.sh` (which writes .tmp/live-win32.bmp and .tmp/live-wayland.bmp).
# A crop is `x,y,w,h` in top-left pixels, clamped to the image. Every PNG lands
# in .tmp/: the artifacts are for a human eye and are never committed (no
# golden files, ARCH section 14).
#
# One line per image, machine-readable:
#
#   shot: bmp=... size=1250x875 pixels=1093750 differing=950650
#         nonblank_share=0.8692 colors=2431 png=.tmp/live-win32.png
#
# `differing` counts pixels that differ from the top-left one, `colors` is the
# exact number of distinct RGB triples — together they prove "not a flat frame",
# never "this is the expected image".
#
# Exits 1 on a BMP that is missing, unreadable, not a BMP, truncated, of an
# unsupported layout, empty (zero pixels) or flat (one colour): a visual check
# that silently accepted a blank capture would be worse than no check. The same
# rules are what dev/live.sh calls instead of keeping a second encoder.
#
# dev/live.sh and this script are the two callers of the one encoder here; the
# `--selftest` case list is run from dev/accept.sh, so the failure modes stay
# exercised by a gate.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

mkdir -p .tmp

die() {
    printf 'shot: FAIL: %s\n' "$*" >&2
    exit 1
}

usage() {
    cat <<'EOF'
usage: dev/shot.sh <file.bmp> [x,y,w,h ...]
       dev/shot.sh --selftest

  <file.bmp>     a 24-bit BI_RGB capture from --win32-shot/--live-shot/dev/live.sh
  x,y,w,h        a crop of interest, top-left pixels, clamped to the image
  --selftest     assert that the empty/unreadable/truncated/flat cases fail
  -h|--help      this text

PNGs are written under .tmp/ (an artifact for the eye, never committed).
Exit 0 when every requested image was written; exit 1 when the BMP cannot be
read or is blank, or a crop lies outside it.
EOF
}

# The one BMP decoder/PNG encoder. Each image prints one `shot:` line.
encode() {
    python3 - "$@" <<'PY'
import os
import struct
import sys
import zlib

bmp = sys.argv[1]
crops = sys.argv[2:]
out_dir = os.path.abspath(".tmp")


def fail(message):
    sys.exit("shot: FAIL: %s: %s" % (bmp, message))


def read_bmp(path):
    try:
        with open(path, "rb") as handle:
            data = handle.read()
    except OSError as error:
        fail("cannot read the BMP (%s)" % (error.strerror or error))
    if len(data) < 54:
        fail("not a BMP (%d bytes)" % len(data))
    if data[:2] != b"BM":
        fail("not a BMP (missing BM header)")
    offset = struct.unpack_from("<I", data, 10)[0]
    header = struct.unpack_from("<I", data, 14)[0]
    if header < 40:
        fail("unsupported BMP header size %d" % header)
    width, height = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    compression = struct.unpack_from("<I", data, 30)[0]
    if bpp != 24 or compression != 0:
        fail("unsupported BMP: %d bpp, compression %d (need 24-bit BI_RGB)" % (bpp, compression))
    if width <= 0 or height == 0:
        fail("empty BMP (%dx%d)" % (width, height))

    bottom_up = height > 0
    rows_count = abs(height)
    stride = (width * 3 + 3) // 4 * 4
    used = offset + stride * rows_count
    if used > len(data):
        fail("truncated BMP (needs %d payload bytes, has %d)" % (used, len(data)))

    rows = []
    for y in range(rows_count):
        source = rows_count - 1 - y if bottom_up else y
        start = offset + source * stride
        line = data[start:start + width * 3]
        # BMP stores BGR; the PNG is RGB. Slice assignment keeps this linear.
        rgb = bytearray(width * 3)
        rgb[0::3] = line[2::3]
        rgb[1::3] = line[1::3]
        rgb[2::3] = line[0::3]
        rows.append(bytes(rgb))

    return width, rows_count, rows


def measure(rows, x0, y0, width, height):
    first = rows[y0][x0 * 3:x0 * 3 + 3]
    differing = 0
    colors = set()
    for line in rows[y0:y0 + height]:
        segment = line[x0 * 3:(x0 + width) * 3]
        for x in range(0, width * 3, 3):
            pixel = segment[x:x + 3]
            if pixel != first:
                differing += 1
            colors.add(pixel)

    return differing, len(colors)


def write_png(path, rows, x0, y0, width, height):
    raw = b"".join(b"\x00" + line[x0 * 3:(x0 + width) * 3] for line in rows[y0:y0 + height])

    def chunk(kind, payload):
        body = kind + payload
        return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")

    # Write beside the target and rename: an interrupted run leaves no half PNG.
    partial = path + ".part"
    with open(partial, "wb") as handle:
        handle.write(png)
    os.replace(partial, path)


def parse_crop(text, width, height):
    parts = text.split(",")
    if len(parts) != 4:
        fail("crop '%s' is not x,y,w,h" % text)
    try:
        x, y, w, h = (int(part) for part in parts)
    except ValueError:
        fail("crop '%s' is not four integers" % text)
    if w <= 0 or h <= 0:
        fail("crop '%s' has a non-positive size" % text)
    if x < 0 or y < 0 or x >= width or y >= height:
        fail("crop '%s' is outside the %dx%d BMP" % (text, width, height))

    # Clamp to the image; the line reports the extent that was actually written.
    return x, y, min(w, width - x), min(h, height - y)


width, height, rows = read_bmp(bmp)
pixels = width * height
if pixels <= 0:
    fail("empty BMP (%dx%d)" % (width, height))

differing, colors = measure(rows, 0, 0, width, height)
if colors < 2:
    fail("the capture is a flat frame (one colour, %d pixels)" % pixels)

stem = os.path.splitext(os.path.basename(bmp))[0]
full = os.path.join(out_dir, stem + ".png")
write_png(full, rows, 0, 0, width, height)
print(
    "shot: bmp=%s size=%dx%d pixels=%d differing=%d nonblank_share=%.4f colors=%d png=%s"
    % (bmp, width, height, pixels, differing, differing / pixels, colors, os.path.relpath(full))
)

for crop in crops:
    x, y, w, h = parse_crop(crop, width, height)
    name = "%s.crop-%d_%d_%d_%d.png" % (stem, x, y, w, h)
    path = os.path.join(out_dir, name)
    crop_differing, crop_colors = measure(rows, x, y, w, h)
    write_png(path, rows, x, y, w, h)
    print(
        "shot: crop=%d,%d,%d,%d bmp=%s size=%dx%d pixels=%d differing=%d nonblank_share=%.4f colors=%d png=%s"
        % (
            x,
            y,
            w,
            h,
            bmp,
            w,
            h,
            w * h,
            crop_differing,
            crop_differing / (w * h),
            crop_colors,
            os.path.relpath(path),
        )
    )
PY
}

# Fixtures for --selftest: one varied 2x2 frame, one flat 4x4 frame, a truncated
# copy and a text file that is not a BMP.
fixtures() {
    python3 - "$1" <<'PY'
import os
import struct
import sys

directory = sys.argv[1]


def write_bmp(path, width, height, pixels):
    stride = (width * 3 + 3) // 4 * 4
    payload = bytearray()
    # Bottom-up rows, BGR, padded to a 4-byte boundary.
    for y in reversed(range(height)):
        line = bytearray()
        for x in range(width):
            r, g, b = pixels[y][x]
            line += bytes((b, g, r))
        line += b"\x00" * (stride - width * 3)
        payload += line
    header = struct.pack("<2sIHHI", b"BM", 14 + 40 + len(payload), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(payload), 2835, 2835, 0, 0)
    with open(path, "wb") as handle:
        handle.write(header + info + payload)


write_bmp(
    os.path.join(directory, "varied.bmp"),
    2,
    2,
    [[(255, 0, 0), (0, 255, 0)], [(0, 0, 255), (255, 255, 255)]],
)
write_bmp(os.path.join(directory, "flat.bmp"), 4, 4, [[(12, 34, 56)] * 4] * 4)

data = open(os.path.join(directory, "varied.bmp"), "rb").read()
with open(os.path.join(directory, "truncated.bmp"), "wb") as handle:
    handle.write(data[:len(data) // 2])
with open(os.path.join(directory, "notbmp.bmp"), "wb") as handle:
    handle.write(b"this is not a BMP\n")
PY
}

selftest() {
    directory=.tmp/shot-selftest
    rm -rf "$directory"
    mkdir -p "$directory"
    fixtures "$directory"

    cases=0
    ok() {
        cases=$((cases + 1))
    }

    # A varied frame converts and reports its numbers.
    if ! out=$(./dev/shot.sh "$directory/varied.bmp"); then
        die "selftest: a valid BMP was rejected"
    fi
    printf '%s\n' "$out" | grep -q '^shot: bmp=.* size=2x2 pixels=4 differing=3 nonblank_share=0.7500 colors=4 ' || {
        die "selftest: a valid BMP printed unexpected numbers: $out"
    }
    [ -f .tmp/varied.png ] || die "selftest: no PNG for a valid BMP"
    ok

    # A crop converts, is clamped and names its artifact.
    if ! out=$(./dev/shot.sh "$directory/varied.bmp" 0,0,1,1); then
        die "selftest: a valid crop was rejected"
    fi
    printf '%s\n' "$out" | grep -q '^shot: crop=0,0,1,1 bmp=.* pixels=1 ' || {
        die "selftest: a valid crop printed no crop line: $out"
    }
    [ -f .tmp/varied.crop-0_0_1_1.png ] || die "selftest: no PNG for a valid crop"
    ok

    # Every unusable input must fail loudly.
    for case in flat.bmp truncated.bmp notbmp.bmp missing.bmp; do
        if ./dev/shot.sh "$directory/$case" >/dev/null 2>&1; then
            die "selftest: $case was accepted"
        fi
        ok
    done

    # A crop outside the image is a user error, not a silent clamp to nothing.
    if ./dev/shot.sh "$directory/varied.bmp" 5,0,1,1 >/dev/null 2>&1; then
        die "selftest: a crop outside the BMP was accepted"
    fi
    ok

    printf 'shot: selftest ok cases=%d (flat, truncated, not-bmp, missing, outside-crop rejected)\n' "$cases"
}

if [ $# -eq 0 ]; then
    usage >&2
    die "no BMP given"
fi

case "$1" in
    --selftest)
        selftest
        exit 0
        ;;
    -h|--help)
        usage
        exit 0
        ;;
    -*)
        usage >&2
        die "unknown option: $1"
        ;;
esac

[ -f "$1" ] || die "no such BMP: $1"

encode "$@"
