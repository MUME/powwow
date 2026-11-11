#! /bin/sh
#
# make powwow.ico, the placeholder icon of powwow, in the current
# directory: "POW" and "WOW" in red on a comic book burst, over a
# computer monitor that shows green text on black; needs ImageMagick 7
# and a heavy font, such as Impact:
#
#     icons/make-icon.sh [FONT]
#
# FONT is the path of a font file; the default is Impact of macOS or
# Windows. The Windows installer and the launcher use icons/powwow.ico,
# made by running this in icons/. Each size in it is left as a PNG too,
# powwow-icon-SIZE.png, to look at

set -e

font=${1:-}
if [ -z "$font" ]; then
    for f in /System/Library/Fonts/Supplemental/Impact.ttf \
             /cygdrive/c/Windows/Fonts/impact.ttf; do
        if [ -e "$f" ]; then
            font=$f
            break
        fi
    done
fi
if [ -z "$font" ] || [ ! -e "$font" ]; then
    echo "$0: cannot find a font; give the path of one, such as" \
         "Impact" >&2
    exit 1
fi

# the layers, made in the current directory too
trap 'rm -f powwow-icon-back.png powwow-icon-outline.png \
            powwow-icon-fill.png powwow-icon-red.png powwow-icon.png \
            powwow-icon-letters.pbm powwow-icon-prompt.pbm \
            powwow-icon-*.dat' EXIT

# the points of the burst: 14 spikes, a little uneven
burst=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 28; ++i) {
        r = (i % 2 == 0 ? 98 : 68) * (1 + 0.08 * sin(i * 2.3))
        a = pi * i / 14 - pi / 2
        printf "%.1f,%.1f ", 128 + r * cos(a) * 1.08, 116 + r * sin(a) * 0.92
    }
}')
# the scan lines of the screen
lines=$(awk 'BEGIN { for (y = 30; y < 194; y += 4)
                         printf "line 30,%d 226,%d ", y, y }')
# the prompt and the cursor on the screen, in cells of 4 pixels, which
# fall on whole pixels scaled to 128 pixels too, where text would blur
{
    echo P1 9 5
    tr '.#' '01' <<'EOF' | sed 's/./& /g'
#........
.#.......
..#......
.#.......
#....####
EOF
} > powwow-icon-prompt.pbm

magick -size 256x256 xc:none \
    -fill '#c9c1a6' -stroke '#4a4636' -strokewidth 4 \
    -draw 'roundrectangle 10,10 246,214 22,22' \
    -fill '#8f8872' -stroke none \
    -draw 'polygon 92,214 164,214 182,244 74,244' \
    -fill '#b5ad92' -stroke '#4a4636' -strokewidth 3 \
    -draw 'roundrectangle 58,236 198,250 6,6' \
    -fill '#020a02' -stroke '#2a2a20' -strokewidth 3 \
    -draw 'roundrectangle 26,24 230,196 18,18' \
    \( -size 256x256 xc:none -stroke '#33ff3340' -strokewidth 1 \
       -draw "$lines" \) -composite \
    \( -size 256x256 xc:'#33ff33' \
       \( -size 256x256 xc:black \
          \( powwow-icon-prompt.pbm -negate -sample 400% \) \
          -geometry +36+36 -composite +geometry \) \
       -alpha off -compose copy_opacity -composite \) \
    -compose over -composite \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 5 \
    -draw "polygon $burst" \
    powwow-icon-back.png

# the letters, on a convex surface whose top is between POW and WOW, at
# (130,136): barrel distortion magnifies its middle, and the light that
# falls on it from the upper left shades their red, brightest at (112,116)
# the shape of the letters, as a mask: letters FILE OPTION...
letters() {
    out=$1
    shift
    magick -size 256x256 xc:none -font "$font" -pointsize 64 \
        -gravity center "$@" \
        -annotate -8x-8+0-22 'POW' -annotate -8x-8+4+38 'WOW' \
        -virtual-pixel transparent -distort Barrel '0 0 0.6 0.4 130 136' \
        -alpha extract "$out"
}
letters powwow-icon-outline.png -fill white -stroke white -strokewidth 9
letters powwow-icon-fill.png -fill white -stroke none
magick -size 256x256 xc:'#e3141b' \
    \( -size 400x400 radial-gradient:'#a0a0a0'-'#383838' \
       -crop 256x256+88+84 +repage \) -compose hard_light -composite \
    powwow-icon-fill.png -alpha off -compose copy_opacity -composite \
    powwow-icon-red.png
magick powwow-icon-back.png \
    \( -size 256x256 xc:'#111111' powwow-icon-outline.png -alpha off \
       -compose copy_opacity -composite \) -compose over -composite \
    powwow-icon-red.png -compose over -composite \
    powwow-icon.png

# the icons at 64 pixels and less: scaled down, the letters above blur
# into the burst, and so do those of a font at these sizes, so here they
# are drawn a pixel each, on a burst and a monitor without details

# put the letters of the grid on the input, "#" for a pixel of them, onto
# the square image IN of SIZE pixels at X,Y, red with an outline of a
# pixel at their sides, into OUT: letters_on IN SIZE X Y OUT
letters_on() {
    rows=$(cat)
    {
        echo P1 $(printf '%s\n' "$rows" | head -n 1 | tr -d '\n' | wc -c) \
             $(printf '%s\n' "$rows" | wc -l)
        printf '%s\n' "$rows" | tr '.#' '01' | sed 's/./& /g'
    } > powwow-icon-letters.pbm
    magick "$1" \
        \( -size $2x$2 xc:black \( powwow-icon-letters.pbm -negate \) \
           -geometry +$3+$4 -composite +geometry -write mpr:letters +delete \) \
        \( -size $2x$2 xc:'#111111' \
           \( mpr:letters -morphology Dilate Diamond:1 \) \
           -alpha off -compose copy_opacity -composite \) \
        -compose over -composite \
        \( -size $2x$2 xc:'#ff1a1a' mpr:letters \
           -alpha off -compose copy_opacity -composite \) \
        -compose over -composite \
        "$5"
}

# the icon at 64 pixels
burst64=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 24; ++i) {
        r = i % 2 == 0 ? 32 : 22
        a = pi * i / 12 - pi / 2
        printf "%.1f,%.1f ", 32 + r * cos(a), 27 + r * sin(a) * 0.85
    }
}')
magick -size 64x64 xc:none \
    -fill '#c9c1a6' -stroke '#4a4636' -strokewidth 1 \
    -draw 'roundrectangle 0.5,0.5 63.5,53.5 5,5' \
    -fill '#8f8872' -stroke none -draw 'polygon 24,54 40,54 44,60 20,60' \
    -fill '#b5ad92' -stroke '#4a4636' -strokewidth 1 \
    -draw 'rectangle 15.5,59.5 48.5,63.5' \
    -fill '#020a02' -stroke none -draw 'rectangle 4,4 59,48' \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 1 \
    -draw "polygon $burst64" \
    powwow-icon-64.png
letters_on powwow-icon-64.png 64 12 12 powwow-icon-64.png <<'EOF'
..#########...########..####......####..
..##########.##########.####......####..
..####..####.####..####.####......####..
..####..####.####..####.####......####..
..####..####.####..####.####.####.####..
..####..####.####..####.####.####.####..
..##########.####..####.####.####.####..
..#########..####..####.####.####.####..
..####.......####..####.####.####.####..
..####.......####..####.####.####.####..
..####.......####..####.####.####.####..
..####.......####..####.##############..
..####.......####..####.##############..
..####.......##########..############...
..####........########...####....####...
........................................
####......####..########..####......####
####......####.##########.####......####
####......####.####..####.####......####
####......####.####..####.####......####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
####.####.####.####..####.####.####.####
##############.####..####.##############
##############.####..####.##############
.############..##########..############.
.####....####...########...####....####.
EOF

# the icon at 48 pixels
burst48=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 24; ++i) {
        r = i % 2 == 0 ? 24 : 16.5
        a = pi * i / 12 - pi / 2
        printf "%.1f,%.1f ", 24 + r * cos(a), 20 + r * sin(a) * 0.85
    }
}')
magick -size 48x48 xc:none \
    -fill '#c9c1a6' -stroke '#4a4636' -strokewidth 1 \
    -draw 'roundrectangle 0.5,0.5 47.5,39.5 4,4' \
    -fill '#8f8872' -stroke none -draw 'polygon 18,40 30,40 33,45 15,45' \
    -fill '#b5ad92' -stroke '#4a4636' -strokewidth 1 \
    -draw 'rectangle 11.5,44.5 36.5,47.5' \
    -fill '#020a02' -stroke none -draw 'rectangle 3,3 44,36' \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 1 \
    -draw "polygon $burst48" \
    powwow-icon-48.png
letters_on powwow-icon-48.png 48 8 9 powwow-icon-48.png <<'EOF'
..#######...######..###.....###.
..########.########.###.....###.
..###..###.###..###.###.....###.
..###..###.###..###.###.###.###.
..###..###.###..###.###.###.###.
..########.###..###.###.###.###.
..#######..###..###.###.###.###.
..###......###..###.###.###.###.
..###......###..###.###########.
..###......########..#########..
..###.......######...###...###..
................................
###.....###..######..###.....###
###.....###.########.###.....###
###.....###.###..###.###.....###
###.###.###.###..###.###.###.###
###.###.###.###..###.###.###.###
###.###.###.###..###.###.###.###
###.###.###.###..###.###.###.###
###.###.###.###..###.###.###.###
###########.###..###.###########
.#########..########..#########.
.###...###...######...###...###.
EOF

# the icon at 32 pixels
small_burst=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 20; ++i) {
        r = i % 2 == 0 ? 16 : 11
        a = pi * i / 10 - pi / 2
        printf "%.1f,%.1f ", 16 + r * cos(a) * 1.2, 13.5 + r * sin(a) * 0.85
    }
}')
magick -size 32x32 xc:none \
    -fill '#c9c1a6' -stroke '#4a4636' -strokewidth 1 \
    -draw 'roundrectangle 0.5,0.5 31.5,26.5 3,3' \
    -fill '#8f8872' -stroke none -draw 'polygon 12,27 20,27 22,30 10,30' \
    -fill '#b5ad92' -stroke '#4a4636' -strokewidth 1 \
    -draw 'rectangle 7.5,29.5 24.5,31.5' \
    -fill '#020a02' -stroke none -draw 'rectangle 2,2 29,24' \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 1 \
    -draw "polygon $small_burst" \
    powwow-icon-32.png
letters_on powwow-icon-32.png 32 4 3 powwow-icon-32.png <<'EOF'
.#####...####..##....##.
.######.######.##....##.
.##..##.##..##.##....##.
.##..##.##..##.##.##.##.
.##..##.##..##.##.##.##.
.######.##..##.##.##.##.
.#####..##..##.##.##.##.
.##.....##..##.##.##.##.
.##.....######.########.
.##......####...##..##..
........................
##....##..####..##....##
##....##.######.##....##
##....##.##..##.##....##
##.##.##.##..##.##.##.##
##.##.##.##..##.##.##.##
##.##.##.##..##.##.##.##
##.##.##.##..##.##.##.##
##.##.##.##..##.##.##.##
########.######.########
.##..##...####...##..##.
EOF

# the icon at 24 pixels: two lines do not fit, so only POW, on the screen
burst24=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 16; ++i) {
        r = i % 2 == 0 ? 12 : 8.5
        a = pi * i / 8 - pi / 2
        printf "%.1f,%.1f ", 12 + r * cos(a), 11 + r * sin(a) * 0.85
    }
}')
magick -size 24x24 xc:none \
    -fill '#c9c1a6' -stroke '#4a4636' -strokewidth 1 \
    -draw 'roundrectangle 0.5,0.5 23.5,21.5 2,2' \
    -fill '#020a02' -stroke none -draw 'rectangle 2,2 21,19' \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 1 \
    -draw "polygon $burst24" \
    -fill '#8f8872' -stroke none -draw 'rectangle 8,22 15,23' \
    powwow-icon-24.png
letters_on powwow-icon-24.png 24 2 8 powwow-icon-24.png <<'EOF'
####...###..##...##
##.##.##.##.##...##
##.##.##.##.##.#.##
####..##.##.##.#.##
##....##.##.##.#.##
##....##.##.#######
##.....###...##.##.
EOF

# the icon at 16 pixels: only the burst, with a P
burst16=$(awk 'BEGIN {
    pi = atan2(0, -1)
    for (i = 0; i < 16; ++i) {
        r = i % 2 == 0 ? 8 : 5.5
        a = pi * i / 8 - pi / 2
        printf "%.1f,%.1f ", 8 + r * cos(a), 8 + r * sin(a)
    }
}')
magick -size 16x16 xc:none \
    -fill '#ffe11a' -stroke '#111111' -strokewidth 1 \
    -draw "polygon $burst16" \
    powwow-icon-16.png
letters_on powwow-icon-16.png 16 6 4 powwow-icon-16.png <<'EOF'
#####.
######
##..##
##..##
######
#####.
##....
##....
##....
EOF

# the sizes that Windows uses, each scaled from one of them, or drawn at
# it: from 48 pixels up as PNG, which Windows takes since Vista, where
# ImageMagick would write them uncompressed, over 300 KB, and the smaller
# ones as it writes them, as a bitmap without the 22 bytes of its header
for size in 256 128; do
    magick powwow-icon.png -resize ${size}x$size -strip \
        -define png:compression-level=9 png32:powwow-icon-$size.png
done
for size in 256 128 64 48; do
    magick powwow-icon-$size.png -strip -define png:compression-level=9 \
        png32:powwow-icon-$size.dat
done
magick powwow-icon-32.png powwow-icon-32.ico
magick powwow-icon-24.png powwow-icon-24.ico
magick powwow-icon-16.png powwow-icon-16.ico
for size in 32 24 16; do
    tail -c +23 powwow-icon-$size.ico > powwow-icon-$size.dat
    rm powwow-icon-$size.ico
done

# a number in 1, 2 or 4 bytes, the least significant first, as ICO has them
byte() {
    printf "$(printf '\\%03o' "$1")"
}
word() {
    byte $(($1 & 255))
    byte $(($1 >> 8 & 255))
}
dword() {
    word $(($1 & 65535))
    word $(($1 >> 16))
}

# the header, the directory of the images, and the images
sizes="256 128 64 48 32 24 16"
{
    word 0
    word 1
    word 7
    offset=$((6 + 16 * 7))
    for size in $sizes; do
        bytes=$(wc -c < powwow-icon-$size.dat)
        # the width and the height, 0 for 256; no palette; 1 plane of
        # 32 bits per pixel
        byte $((size % 256))
        byte $((size % 256))
        word 0
        word 1
        word 32
        dword $bytes
        dword $offset
        offset=$((offset + bytes))
    done
    for size in $sizes; do
        cat powwow-icon-$size.dat
    done
} > powwow.ico
echo "created powwow.ico"
