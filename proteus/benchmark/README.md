# The comparison

Both versions are built with the same compiler, options, ffmpeg 7.1.3 and libplacebo 7.387. They draw the same films into a 1920 × 1080 picture, the way an app with an OpenGL window does it.

| Median (range) | mpv 0.42 | Proteus libmpv |
|---|---|---|
| First picture, 1080p H.264 | 176 ms (171 ms to 195 ms) | 95 ms (94 ms to 105 ms) |
| Graphics chip for each picture, 1080p H.264 | 9.1 ms (8.9 ms to 9.2 ms) | 6.5 ms (6.4 ms to 6.6 ms) |
| Processor, 1080p H.264 | 4.8 % (4.5 % to 4.8 %) | 4.3 % (4.1 % to 4.3 %) |
| Memory, 1080p H.264 | 162 MB (162 MB to 165 MB) | 162 MB (162 MB to 165 MB) |
| First picture, 1080p HEVC, 10 bit | 239 ms (233 ms to 247 ms) | 149 ms (143 ms to 190 ms) |
| Graphics chip for each picture, 1080p HEVC, 10 bit | 9.8 ms (9.7 ms to 9.9 ms) | 6.6 ms (6.6 ms to 6.6 ms) |
| Processor, 1080p HEVC, 10 bit | 75.3 % (74.3 % to 77.7 %) | 68.7 % (66.0 % to 70.6 %) |
| Memory, 1080p HEVC, 10 bit | 222 MB (221 MB to 223 MB) | 222 MB (221 MB to 223 MB) |
| First picture, 4K HEVC | 395 ms (382 ms to 406 ms) | 265 ms (251 ms to 272 ms) |
| Graphics chip for each picture, 4K HEVC | 27.8 ms (26.9 ms to 28.2 ms) | 14.2 ms (13.9 ms to 14.3 ms) |
| Processor, 4K HEVC | 7.0 % (6.9 % to 7.1 %) | 6.7 % (6.5 % to 6.8 %) |
| Memory, 4K HEVC | 254 MB (253 MB to 256 MB) | 254 MB (253 MB to 254 MB) |
| Seek, 1080p H.264 | 45 ms (44 ms to 49 ms) | 45 ms (40 ms to 47 ms) |

- **First picture** is the time from opening the file until the first picture is drawn. It includes everything: finding the tracks, starting the decoder and preparing the graphics chip.
- **Graphics chip for each picture** is measured with OpenGL time stamps. The chip clocks down when it has little to do, so these numbers show how much work there is, not how fast it could be.
- **Processor**: 100 % is one core. Films with 10 bit colours are decoded on the processor on this laptop, and that's the job of ffmpeg, not of libmpv.

Measured in December on a ThinkPad X260 (Core i7-6500U, HD Graphics 520) with Mesa 26.2, in turns, so that both versions get the same conditions.

## Is the picture the same?

`renderbench --hash` and a comparison of the drawn pictures, against mpv 0.42:

| Film | Values that differ | Largest difference |
|---|---|---|
| 1080p on 1920 × 1080 | 6.3 % | 1 of 255 |
| 1080p on 1366 × 768 | 6.4 % | 1 of 255 |
| 1080p on 2560 × 1440 | 6.8 % | 1 of 255, and 2 for 1 value in 300,000 |
| 4K on 1920 × 1080 | 25 % | 1 of 255 for almost all, up to 27 at hard edges between strong colours (49 dB) |

The small differences come from one rounding step that is gone. The larger ones for 4K come from the simpler way to scale the colours, which are shown smaller than they are stored anyway. Set `cscale=lanczos` to get mpv's way back.

## Stability

- All 45 tests of mpv pass, one of them is new.
- `libmpv-lifetime`, the test that loads, starts, stops and unloads libmpv, crashed in 4 of 48 runs with mpv 0.42, and in 0 of 128 runs with this version.
- Playing and seeking with the address and undefined behaviour sanitizers finds nothing.

## Repeat it

```sh
git clone https://github.com/ZeysMockingjay/proteus-libmpv.git && cd proteus-libmpv
O="-Dlibmpv=true -Dcplayer=false --buildtype=release --libdir=lib"
meson setup build-new $O --prefix=$PWD/new && ninja -C build-new install
git worktree add ../mpv-0.42 v0.42.0
meson setup build-old ../mpv-0.42 $O --prefix=$PWD/old && ninja -C build-old install

proteus/benchmark/clips.sh /tmp/films
proteus/benchmark/run.sh $PWD/old $PWD/new /tmp/films
```

`clips.sh` makes the test films, so there is nothing to download. `run.sh` overwrites [`results.jsonl`](results.jsonl), and [`graph.py`](graph.py) prints the table and draws the graph. [`race.py`](race.py) draws the animation of the main page from the same results.
