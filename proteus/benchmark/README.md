# The comparison

Both versions are built with the same compiler, options, ffmpeg 7.1.3 and libplacebo 7.387. They draw the same films into a 1920 × 1080 picture, the way an app with an OpenGL window does it.

| Median (range) | mpv 0.42 | Proteus libmpv |
|---|---|---|
| First picture, 1080p H.264 | 175 ms (171 ms to 185 ms) | 63 ms (56 ms to 76 ms) |
| Graphics chip for each picture, 1080p H.264 | 8.9 ms (8.8 ms to 9.1 ms) | 6.4 ms (6.3 ms to 6.4 ms) |
| Processor, 1080p H.264 | 4.9 % (4.8 % to 5.0 %) | 4.5 % (4.2 % to 4.8 %) |
| Memory, 1080p H.264 | 161 MB (161 MB to 161 MB) | 136 MB (136 MB to 136 MB) |
| First picture, 1080p HEVC, 10 bit | 225 ms (222 ms to 236 ms) | 81 ms (80 ms to 97 ms) |
| Graphics chip for each picture, 1080p HEVC, 10 bit | 9.9 ms (9.5 ms to 10.6 ms) | 6.7 ms (6.6 ms to 6.8 ms) |
| Processor, 1080p HEVC, 10 bit | 77.2 % (75.7 % to 78.3 %) | 69.4 % (68.5 % to 70.1 %) |
| Memory, 1080p HEVC, 10 bit | 221 MB (220 MB to 221 MB) | 212 MB (212 MB to 212 MB) |
| First picture, 4K HEVC | 416 ms (403 ms to 448 ms) | 216 ms (206 ms to 219 ms) |
| Graphics chip for each picture, 4K HEVC | 28.4 ms (28.0 ms to 28.8 ms) | 14.4 ms (14.0 ms to 14.6 ms) |
| Processor, 4K HEVC | 7.1 % (6.9 % to 7.4 %) | 6.4 % (6.1 % to 7.1 %) |
| Memory, 4K HEVC | 253 MB (252 MB to 253 MB) | 188 MB (188 MB to 188 MB) |
| Jump, 1080p H.264 | 26 ms (24 ms to 31 ms) | 16 ms (12 ms to 20 ms) |
| Jump, 1080p HEVC, 10 bit | 100 ms (97 ms to 108 ms) | 67 ms (64 ms to 67 ms) |
| First picture, distant server | 788 ms (784 ms to 792 ms) | 405 ms (401 ms to 407 ms) |
| First picture in the middle of the film, distant server | 1190 ms (1190 ms to 1193 ms) | 655 ms (649 ms to 656 ms) |
| Jump, distant server | 205 ms (204 ms to 210 ms) | 109 ms (108 ms to 113 ms) |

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

## Stability

- All 45 tests of mpv pass, one of them is new. They also pass with the address and undefined behaviour sanitizers.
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
