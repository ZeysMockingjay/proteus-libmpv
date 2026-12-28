# The comparison

Both versions are built with the same compiler, options, ffmpeg 7.1.3 and libplacebo 7.387. They draw the same films into a 1920 × 1080 picture, the way an app with an OpenGL window does it.

| Median (range) | mpv 0.42 | Proteus libmpv |
|---|---|---|
| First picture, 1080p H.264 | 164 ms (155 ms to 170 ms) | 56 ms (52 ms to 66 ms) |
| Graphics chip for each picture, 1080p H.264 | 7.2 ms (6.9 ms to 9.0 ms) | 6.2 ms (6.0 ms to 6.5 ms) |
| Processor, 1080p H.264 | 4.7 % (4.5 % to 4.7 %) | 4.1 % (4.0 % to 4.3 %) |
| Memory, 1080p H.264 | 154 MB (154 MB to 155 MB) | 129 MB (129 MB to 130 MB) |
| First picture, 1080p HEVC, 10 bit | 207 ms (202 ms to 233 ms) | 78 ms (77 ms to 82 ms) |
| Graphics chip for each picture, 1080p HEVC, 10 bit | 8.7 ms (8.2 ms to 9.3 ms) | 6.5 ms (6.5 ms to 6.5 ms) |
| Processor, 1080p HEVC, 10 bit | 68.1 % (67.4 % to 70.3 %) | 62.8 % (62.5 % to 65.1 %) |
| Memory, 1080p HEVC, 10 bit | 214 MB (213 MB to 214 MB) | 205 MB (205 MB to 209 MB) |
| First picture, 4K HEVC | 366 ms (360 ms to 391 ms) | 193 ms (184 ms to 202 ms) |
| Graphics chip for each picture, 4K HEVC | 23.7 ms (23.6 ms to 24.9 ms) | 12.4 ms (12.2 ms to 13.8 ms) |
| Processor, 4K HEVC | 7.1 % (6.9 % to 7.3 %) | 6.4 % (6.1 % to 6.7 %) |
| Memory, 4K HEVC | 246 MB (245 MB to 246 MB) | 181 MB (181 MB to 182 MB) |
| Jump, 1080p H.264 | 21 ms (20 ms to 22 ms) | 17 ms (15 ms to 18 ms) |
| Jump, 1080p HEVC, 10 bit | 86 ms (84 ms to 92 ms) | 59 ms (58 ms to 60 ms) |
| First picture, distant server | 781 ms (779 ms to 784 ms) | 399 ms (397 ms to 408 ms) |
| First picture in the middle of the film, distant server | 1184 ms (1183 ms to 1185 ms) | 492 ms (491 ms to 497 ms) |
| Jump, distant server | 204 ms (203 ms to 205 ms) | 105 ms (104 ms to 107 ms) |

- **First picture** is the time from opening the file until the first picture is drawn. It includes everything: finding the tracks, starting the decoder and preparing the graphics chip.
- **Jump** is the time from the command until the new picture is drawn, to the keyframe before the chosen moment (`hr-seek=no`). The film is held shortly before, so that no older picture is mistaken for the new one. The numbers of earlier versions of this page were measured without that, and can't be compared.
- **Distant server:** [`far.py`](far.py) answers after 75 ms, needs 70 ms more for a new connection, and sends at most 100 Mbit/s over each one. The film is 4 minutes long, so most jumps go to places that are not loaded yet. Both versions use `curl-enabled=yes`, and this one also its new option `curl-second-connection=yes`, which is off by default.
- Every version keeps its finished shaders from one start to the next, as an app does.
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

## Are the colours right?

[`colour.py`](colour.py) makes films with 576 fields of known colours, and compares what is drawn with the exact values. The numbers are steps of 255, on average over all fields:

| Film | mpv 0.42 (`gpu`) | mpv's newest renderer (`gpu-next`) | Proteus libmpv |
|---|---|---|---|
| 8 bit, HD | 0.33 | 0.09 | **0.11** |
| 10 bit, HD | 0.33 | 0.04 | **0.11** |
| DVD (SMPTE 170M) | 5.49 | 1.35 | **0.13** |
| Dolby Vision, profile 5 | 74 | reference | **0.5** |

- **HD:** half floats round down, which tints greys a little. 16 bit integers don't.
- **DVD:** mpv 0.42 shows these colours as if they were those of HD. Now they are converted if the film says what it uses. If it doesn't, mpv only guesses from the size, and nothing is changed.
- **Dolby Vision:** profile 5 has no picture that other players could show, and turned out green and purple. [`dolbyvision.c`](dolbyvision.c) makes such a film. 90 % of its fields are within 0.2 of libplacebo's result, before tone mapping. Films with an HDR10 base (profile 7 and 8) use that, as before.
- **HDR:** the brightest spot of each picture is now measured in a small pass of its own, before the picture is drawn. That takes the graphics chip from 22 to 10 ms for each picture in 1080p, and the first picture of a new scene already has the right brightness. The result differs by 0.1 to 0.3 of 255 on average.

`gpu-next` needs 1.4 to 2 times as long for the same films on this laptop. It can still be chosen with `MPV_RENDER_PARAM_RENDERER`.

## Lost frames

With PipeWire, the position of the sound only moves once per cycle, which can be 43 ms. mpv 0.42 times the video with it. The frames wait for the next cycle, and one is dropped whenever that adds up to a whole frame: every 1.8 seconds with 23.976 fps and cycles of 2048 samples. This version adds the time since the last cycle. In tests of 13 to 21 seconds in Proteus, 4 to 10 frames were lost before, and none now.

## Stability

- All 43 tests of mpv pass, one of them is new. The previous version also passed them with the address and undefined behaviour sanitizers.
- `libmpv-lifetime`, the test that loads, starts, stops and unloads libmpv, crashed in 4 of 48 runs with mpv 0.42, and in 0 of 176 runs with this version.
- Playing and jumping with the address, undefined behaviour and thread sanitizers finds nothing in libmpv. It did find one harmless mistake in mpv 0.42, which is fixed here.
- Films from servers that hang, close the connection, allow only one, or don't know how to start in the middle show exactly the same pictures as from the disk.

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

## Slow server, film with many subtitles

A film with 43 subtitle tracks has an index of 1.3 MB at its end. Here it comes from a server which needs 100 ms for an answer, 200 ms more for a new connection, and sends 1 MB/s over all connections together (`far.py <port> <folder> 100 200 8`). Medians in ms, from [`slow-server.jsonl`](slow-server.jsonl), which also has every single value. "Round 1" is commit d35f9f2dbd.

| | Runs | mpv 0.42 | Round 1 | Now |
|---|---|---|---|---|
| First picture | 5 | 2774 | 2384 | **706** |
| First picture, start at 100 seconds | 5 | 3397 | 2806 | **1272** |
| First picture, opened 3 seconds earlier with `prefetch` | 4 | – | – | **46** |
| The same with start at 100 seconds, 8 seconds earlier | 4 | – | – | **49** |
| First jump, right after the start | 3 | – | **256** | 593 |
| First jump, 13 seconds after the start | 2 | 572 | **219** | 265 |

The index isn't loaded before the first picture any more. That's why the first jump takes longer than before if it comes right after the start. Both together are still quicker (1299 instead of 2640 ms).

- `manysubs.py` gives a film the layout of mkvmerge, with the index and the tags at the end.
- `seekcheck.py` compares where jumps end up, from a file and from the network. `bad.py` is a server that behaves badly in different ways.
- `prefetchcheck.py` tests the `prefetch` command.
