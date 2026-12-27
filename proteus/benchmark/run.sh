#!/bin/bash
# Compares two builds of libmpv in turns, so that both get the same conditions.
#   run.sh <prefix of mpv> <prefix of this version> <folder with the films> [rounds]
# A prefix is what "meson install" filled: it contains include/ and lib/libmpv.so.
# Adds one line for each measurement to results.jsonl. One round takes about 40 seconds.
set -e
OLD=$1; NEW=$2; FILMS=$3; ROUNDS=${4:-5}
cd "$(dirname "$0")"
BENCH=$(mktemp -d); trap 'rm -r "$BENCH"' EXIT
gcc -O2 -I"$OLD/include" renderbench.c -o "$BENCH/renderbench" -L"$OLD/lib" -lmpv -lEGL -lGL -lgbm -lpthread -lm \
    -Wl,--unresolved-symbols=ignore-in-shared-libs

measure() { # version prefix test options...
    local version=$1 prefix=$2 test=$3; shift 3
    LD_LIBRARY_PATH=$prefix/lib:$LD_LIBRARY_PATH "$BENCH/renderbench" "$@" 2>/dev/null |
        sed "s/^{/{\"version\":\"$version\",\"test\":\"$test\",/" >> results.jsonl
}
both() { measure mpv "$OLD" "$@"; measure proteus "$NEW" "$@"; }

rm -f results.jsonl
for round in $(seq "$ROUNDS"); do
    echo "round $round of $ROUNDS"
    both 1080p --seconds 4 "$FILMS/film-h264.mkv" hwdec=vaapi
    both 1080p-10bit --seconds 4 "$FILMS/film-hevc10.mkv" hwdec=no
    both 4k --seconds 4 "$FILMS/film-4k-hevc8.mkv" hwdec=vaapi
    both seek --seeks 12 "$FILMS/film-h264.mkv" hwdec=vaapi
done
./graph.py
