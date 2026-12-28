#!/bin/bash
# Makes the test films: moving detail, film grain, surround sound and styled subtitles.
# clips.sh <folder>    takes a few minutes, needs ffmpeg with libx264 and libx265
set -e; D=$1; mkdir -p "$D"; cd "$D"
cat > subs.ass <<'S'
[Script Info]
ScriptType: v4.00+
PlayResX: 1920
PlayResY: 1080
ScaledBorderAndShadow: yes
[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Main,sans-serif,64,&H00FFFFFF,&H000000FF,&H00101010,&H80000000,0,0,0,0,100,100,0,0,1,3,2,2,60,60,50,1
Style: Sign,serif,90,&H0040C0FF,&H000000FF,&H00202060,&H80000000,1,0,0,0,100,100,2,0,1,4,3,8,60,60,60,1
[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
S
for i in $(seq 0 9); do printf 'Dialogue: 0,0:00:%02d.00,0:00:%02d.00,Main,,0,0,0,,Line %d: a normal subtitle\\Nwith a second line\nDialogue: 1,0:00:%02d.00,0:00:%02d.00,Sign,,0,0,0,,{\\fad(300,300)\\move(300,200,1600,200)\\blur3\\t(\\frz20)}A sign that moves\n' $((i*2)) $((i*2+2)) $i $((i*2)) $((i*2+2)); done >> subs.ass
# The format is set twice, because the grain can change it
film() { echo "mandelbrot=s=$1:r=24:end_scale=0.02:end_pts=700:maxiter=900,format=yuv420p$2,noise=alls=${3:-7}:allf=t,format=yuv420p$2"; }
sound="sine=f=220:r=48000,volume=0.2,aformat=channel_layouts=5.1"
make() { # name size pixels codec-options...
    local out=$1 size=$2 bits=$3 grain=$4; shift 4
    [ -f $out ] && return; echo "$out"
    nice ffmpeg -hide_banner -loglevel error -y -f lavfi -i "$(film $size "$bits" $grain)" -f lavfi -i "$sound" -i subs.ass -map 0 -map 1 -map 2 \
        -t ${LENGTH:-16} -g 120 "$@" -color_primaries bt709 -color_trc bt709 -colorspace bt709 -c:a ac3 -b:a 640k -c:s copy part-$out && mv part-$out $out
}
# Normal bit rates: a good 1080p web release, a compact one with 10 bit colours, and a 4K one
make film-h264.mkv 1920x1080 "" 5 -c:v libx264 -preset fast -profile:v high -b:v 15M
make film-hevc10.mkv 1920x1080 10le 5 -c:v libx265 -preset fast -b:v 10M -x265-params log-level=error
make film-4k-hevc8.mkv 3840x2160 "" 5 -c:v libx265 -preset superfast -b:v 25M -x265-params log-level=error
# The one with 10 bit colours as HDR10. The colours are not meant to be beautiful, but need the same work
[ -f film-hdr.mkv ] || ffmpeg -loglevel error -i film-hevc10.mkv -map 0 -c copy -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc \
    -bsf:v hevc_metadata=colour_primaries=9:transfer_characteristics=16:matrix_coefficients=9 film-hdr.mkv
# The first one 20 times in a row, for jumps in a film that is not completely loaded yet
[ -f film-long.mkv ] || ffmpeg -loglevel error -stream_loop 19 -i film-h264.mkv -map 0 -c copy film-long.mkv
