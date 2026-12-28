#!/bin/bash
# Compares two builds of libmpv in turns, so that both get the same conditions.
#   run.sh <prefix of mpv> <prefix of this version> <folder with the films> [rounds]
# A prefix is what "meson install" filled: it contains include/ and lib/libmpv.so.
# Adds one line for each measurement to results.jsonl. One round takes about 85 seconds.
set -e
OLD=$1; NEW=$2; FILMS=$3; ROUNDS=${4:-5}
cd "$(dirname "$0")"
BENCH=$(mktemp -d)
./far.py 8797 "$FILMS" & FAR=$!
trap 'kill $FAR; rm -r "$BENCH"' EXIT
gcc -O2 -I"$OLD/include" renderbench.c -o "$BENCH/renderbench" -L"$OLD/lib" -lmpv -lEGL -lGL -lgbm -lpthread -lm \
    -Wl,--unresolved-symbols=ignore-in-shared-libs

measure() { # version prefix test options...
    local version=$1 prefix=$2 test=$3; shift 3
    # Every version keeps its own finished shaders, as an app does from its second film on
    MESA_SHADER_CACHE_DIR="$BENCH/$version" LD_LIBRARY_PATH=$prefix/lib:$LD_LIBRARY_PATH \
        "$BENCH/renderbench" "$@" 2>/dev/null |
        sed "s/^{/{\"version\":\"$version\",\"test\":\"$test\",/" >> "$RESULTS"
}
both() { measure mpv "$OLD" "$@"; measure proteus "$NEW" "$@"; }
far() { # test options...
    local test=$1; shift
    measure mpv "$OLD" "$test" "$@" curl-enabled=yes
    measure proteus "$NEW" "$test" "$@" curl-enabled=yes curl-second-connection=yes
}

RESULTS=/dev/null
for film in film-h264 film-hevc10 film-hdr film-4k-hevc8; do both - --seconds 0.5 "$FILMS/$film.mkv" hwdec=auto; done
RESULTS=results.jsonl
rm -f "$RESULTS"
for round in $(seq "$ROUNDS"); do
    echo "round $round of $ROUNDS"
    both 1080p --seconds 4 "$FILMS/film-h264.mkv" hwdec=vaapi
    both 1080p-10bit --seconds 4 "$FILMS/film-hevc10.mkv" hwdec=no
    both hdr --seconds 4 "$FILMS/film-hdr.mkv" hwdec=no
    both 4k --seconds 4 "$FILMS/film-4k-hevc8.mkv" hwdec=vaapi
    both seek --seeks 10 "$FILMS/film-h264.mkv" hwdec=vaapi hr-seek=no
    both seek-10bit --seeks 10 "$FILMS/film-hevc10.mkv" hwdec=no hr-seek=no
    far far --seeks 10 http://127.0.0.1:8797/film-long.mkv hwdec=vaapi hr-seek=no
    far far-resume --seconds 0.5 http://127.0.0.1:8797/film-long.mkv hwdec=vaapi hr-seek=no start=100
done
./graph.py
