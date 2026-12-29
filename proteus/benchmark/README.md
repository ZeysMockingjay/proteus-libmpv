# The comparison

Both versions are built with the same compiler, options, ffmpeg 7.1.3 and libplacebo 7.387. They draw the same films into a 1920 × 1080 picture, the way an app with an OpenGL window does it.

| Median (range) | mpv 0.42 | Proteus libmpv |
|---|---|---|
| First picture, 1080p H.264 | 161 ms (160 ms to 170 ms) | 55 ms (48 ms to 55 ms) |
| Graphics chip for each picture, 1080p H.264 | 8.0 ms (7.9 ms to 8.7 ms) | 6.5 ms (6.4 ms to 6.5 ms) |
| Processor, 1080p H.264 | 4.6 % (4.6 % to 4.8 %) | 4.0 % (3.9 % to 4.2 %) |
| Memory, 1080p H.264 | 151 MB (151 MB to 151 MB) | 127 MB (127 MB to 127 MB) |
| First picture, 1080p HEVC, 10 bit | 208 ms (207 ms to 214 ms) | 88 ms (84 ms to 94 ms) |
| Graphics chip for each picture, 1080p HEVC, 10 bit | 9.3 ms (9.2 ms to 9.3 ms) | 6.9 ms (6.9 ms to 7.0 ms) |
| Processor, 1080p HEVC, 10 bit | 71.5 % (70.4 % to 73.2 %) | 59.1 % (58.8 % to 63.2 %) |
| Memory, 1080p HEVC, 10 bit | 211 MB (211 MB to 211 MB) | 209 MB (208 MB to 209 MB) |
| First picture, 1080p HDR | 243 ms (236 ms to 249 ms) | 89 ms (84 ms to 160 ms) |
| Graphics chip for each picture, 1080p HDR | 26.1 ms (26.1 ms to 26.2 ms) | 10.3 ms (9.3 ms to 12.0 ms) |
| Processor, 1080p HDR | 73.3 % (72.1 % to 96.0 %) | 60.6 % (59.9 % to 68.4 %) |
| Memory, 1080p HDR | 212 MB (212 MB to 218 MB) | 210 MB (210 MB to 211 MB) |
| First picture, 4K HEVC | 363 ms (357 ms to 452 ms) | 119 ms (107 ms to 137 ms) |
| Graphics chip for each picture, 4K HEVC | 26.5 ms (25.4 ms to 27.8 ms) | 7.8 ms (7.7 ms to 10.1 ms) |
| Processor, 4K HEVC | 7.3 % (6.2 % to 7.4 %) | 5.5 % (4.9 % to 5.8 %) |
| Memory, 4K HEVC | 243 MB (243 MB to 243 MB) | 178 MB (178 MB to 178 MB) |
| Jump, 1080p H.264 | 22 ms (22 ms to 23 ms) | 16 ms (15 ms to 17 ms) |
| Jump, 1080p HEVC, 10 bit | 108 ms (104 ms to 112 ms) | 58 ms (58 ms to 59 ms) |
| First picture, distant server | 783 ms (782 ms to 793 ms) | 403 ms (399 ms to 405 ms) |
| First picture in the middle of the film, distant server | 1188 ms (1188 ms to 1188 ms) | 494 ms (492 ms to 500 ms) |
| Jump, distant server | 210 ms (209 ms to 211 ms) | 110 ms (106 ms to 111 ms) |
| Drawing thread for each picture, 1080p HEVC, 10 bit | 2.5 ms (2.4 ms to 2.5 ms) | 0.9 ms (0.9 ms to 0.9 ms) |

- **First picture** is the time from opening the file until the first picture is drawn. It includes everything: finding the tracks, starting the decoder and preparing the graphics chip.
- **Jump** is the time from the command until the new picture is drawn, to the keyframe before the chosen moment (`hr-seek=no`). The film is held shortly before, so that no older picture is mistaken for the new one. The numbers of earlier versions of this page were measured without that, and can't be compared.
- **Distant server:** [`far.py`](far.py) answers after 75 ms, needs 70 ms more for a new connection, and sends at most 100 Mbit/s over each one. The film is 4 minutes long, so most jumps go to places that are not loaded yet. Both versions use `curl-enabled=yes`, and this one also its new option `curl-second-connection=yes`, which is off by default.
- Every version keeps its finished shaders from one start to the next, as an app does.
- **Graphics chip for each picture** is measured with OpenGL time stamps. The chip clocks down when it has little to do, so these numbers show how much work there is, not how fast it could be.
- **Processor**: 100 % is one core. Films with 10 bit colours are decoded on the processor on this laptop, and that's the job of ffmpeg, not of libmpv.

Measured on 29 December 2026 on a ThinkPad X260 (Core i7-6500U, HD Graphics 520) with Mesa 26.2, in turns, so that both versions get the same conditions.

## Without a copy

A software decoder of ffmpeg usually gets its memory from ffmpeg. mpv then copies each picture into a buffer of the graphics driver, and the graphics chip copies it again into a texture. For a 10 bit film in 1080p, that is 150 MB a second, twice.

Now the decoder writes into memory that the graphics chip can sample directly: a linear buffer from GBM, which is used as a texture through dma-buf and EGL.

- **It never waits.** Only the drawing thread can make such buffers. It does that when it has nothing else to do, and until then, the decoder uses normal memory.
- **Nothing is overwritten too early.** The decoder reads its last pictures again for the next ones, but only writes into one again after a fence says that the graphics chip is done with it. `renderbench --race` draws as fast as it can while the chip is 220 ms behind: all 100 pictures were right. With the fence taken out as a test, 76 to 79 of 100 were damaged.
- **It is measured, not guessed.** On some graphics cards, such memory is very slow to read for the processor. mpv decides that by the name of the vendor. Here, the first buffer is read for a moment, and if it is slow, the next way is tried: a buffer that is uploaded, then normal memory.
- **The picture is the same.** 20 films and clips gave the same pictures as before, with 8 to 12 bits, 4:2:0 to 4:4:4, odd sizes, interlaced and gray, from H.264, HEVC, VP9, AV1, MPEG-2, MPEG-4, ProRes, FFV1 and MJPEG, and also with every way of falling back forced.

With the ordinary ffmpeg, the 10 bit film needs 17 % less of the processor than with mpv 0.42. The drawing thread, which an app usually shares with its window, works 0.8 instead of 2.5 ms for each picture. In return, the graphics chip needs 0.3 ms more for each picture than in the version before, and 1.7 ms more with HDR, because it reads the picture in rows instead of tiles. AV1 is not part of it, because dav1d brings its own memory.

This works on Linux with EGL. Direct3D and macOS use the way from before.

## Without a copy

A software decoder of ffmpeg usually gets its memory from ffmpeg. mpv then copies each picture into a buffer of the graphics driver, and the graphics chip copies it again into a texture. For a 10 bit film in 1080p, that is 150 MB a second, twice.

Now the decoder writes into memory that the graphics chip can sample directly: a linear buffer from GBM, which is used as a texture through dma-buf and EGL.

- **It never waits.** Only the drawing thread can make such buffers. It does that when it has nothing else to do, and until then, the decoder uses normal memory.
- **Nothing is overwritten too early.** The decoder reads its last pictures again for the next ones, but only writes into one again after a fence says that the graphics chip is done with it. `renderbench --race` draws as fast as it can while the chip is 220 ms behind: all 100 pictures were right. With the fence taken out as a test, 76 to 79 of 100 were damaged.
- **It is measured, not guessed.** On some graphics cards, such memory is very slow to read for the processor. mpv decides that by the name of the vendor. Here, the first buffer is read for a moment, and if it is slow, the next way is tried: a buffer that is uploaded, then normal memory.
- **The picture is the same.** 20 films and clips gave the same pictures as before, with 8 to 12 bits, 4:2:0 to 4:4:4, odd sizes, interlaced and gray, from H.264, HEVC, VP9, AV1, MPEG-2, MPEG-4, ProRes, FFV1 and MJPEG, and also with every way of falling back forced.

With the ordinary ffmpeg, the 10 bit film needs 17 % less of the processor than with mpv 0.42. The drawing thread, which an app usually shares with its window, works 0.9 instead of 2.5 ms for each picture. In return, the graphics chip needs 0.2 ms more for each picture than in the version before, and -0.1 ms more with HDR, because it reads the picture in rows instead of tiles. AV1 is not part of it, because dav1d brings its own memory.

This works on Linux with EGL. Direct3D and macOS use the way from before.

## 4K in one step less

To scale a film, mpv first converts all of its pixels to RGB and writes them to a texture. For 4K, that is 66 MB for each picture, which the scaler then reads again. But if the film gets smaller, each line of the result only needs a few lines of the source.

Now the first pass of the scaler calculates the colours of these lines itself, right from the decoded picture. The large texture is gone, and so is the work of writing and reading it. On a 1080p screen, the graphics chip needs about 40 % less time for a 4K picture than in the version before.

It is used when the film gets smaller by enough that its colours don't need a scaler of their own, and when a line of the source is needed no more than three times. Everything else is drawn as before.

The result is closer to the exact one, because the colours are rounded once less. Compared with 32 bit textures, no value of a normal 4K film is off by more than 1 of 255, before and now. With HDR, 255 instead of 684 of 8 million values are off by more than 1.

## Is the picture the same?

`renderbench --hash` and a comparison of the drawn pictures, against mpv 0.42:

| Film | Values that differ | Largest difference |
|---|---|---|
| 1080p on 1920 × 1080 | 25 % | 1 of 255 |
| 1080p on 1366 × 768 | 25 % | 1 of 255 |
| 1080p on 2560 × 1440 | 25 % | 1 of 255, and up to 5 for 1 value in 40,000 |
| 4K on 1920 × 1080 | 41 % | 1 of 255 for 97 % of all values, up to 30 at hard edges between strong colours (47 dB) |

The small differences are on purpose: mpv 0.42 rounds down a little, and this version doesn't (see below). The larger ones for 4K come from the simpler way to scale the colours, which are shown smaller than they are stored anyway. Set `cscale=lanczos` to get mpv's way back.

## Are the colours right?

[`colour.py`](colour.py) makes films with 576 fields of known colours, and compares what is drawn with the exact values. The numbers are steps of 255, on average over all fields, drawn with dithering as in Proteus (`dither=fruit`, which `--hash` turns off otherwise):

| Film | mpv 0.42 (`gpu`) | mpv's newest renderer (`gpu-next`) | Proteus libmpv |
|---|---|---|---|
| 8 bit, HD | 0.33 | 0.09 | **0.11** |
| 10 bit, HD | 0.33 | 0.04 | **0.11** |
| DVD (SMPTE 170M) | 5.49 | 1.35 | **0.13** |
| Dolby Vision, profile 5 | 74 | reference | **0.5** |

- **HD:** half floats round down, which tints greys a little. 16 bit integers don't.
- **DVD:** mpv 0.42 shows these colours as if they were those of HD. Now they are converted if the film says what it uses. If it doesn't, mpv only guesses from the size, and nothing is changed.
- **Dolby Vision:** profile 5 has no picture that other players could show, and turned out green and purple. [`dolbyvision.c`](dolbyvision.c) makes such a film. 90 % of its fields are within 0.2 of libplacebo's result, before tone mapping. Films with an HDR10 base (profile 7 and 8) use that, as before.
- **HDR:** the brightest spot of each picture is now measured in a small pass of its own, before the picture is drawn. For each picture in 1080p, the graphics chip needs 12 ms, and 26 with mpv 0.42, and the first picture of a new scene already has the right brightness. The result differs by 0.1 to 0.3 of 255 on average.

`gpu-next` needs 1.4 to 2 times as long for the same films on this laptop. It can still be chosen with `MPV_RENDER_PARAM_RENDERER`.

## Lost frames

With PipeWire, the position of the sound only moves once per cycle, which can be 43 ms. mpv 0.42 times the video with it. The frames wait for the next cycle, and one is dropped whenever that adds up to a whole frame: every 1.8 seconds with 23.976 fps and cycles of 2048 samples. This version adds the time since the last cycle. In tests of 13 to 21 seconds in Proteus, 4 to 10 frames were lost before, and none now.

## Stability

- All 43 tests of mpv pass, one of them is new. The previous version also passed them with the address and undefined behaviour sanitizers.
- `libmpv-lifetime`, the test that loads, starts, stops and unloads libmpv, crashed in 4 of 48 runs with mpv 0.42, and in 0 of 176 runs with this version.
- Playing and jumping with the address, undefined behaviour and thread sanitizers finds nothing in libmpv. It did find one harmless mistake in mpv 0.42, which is fixed here.
- The memory that the decoder shares with the graphics chip was tested with both kinds of sanitizers as well: while playing, jumping, changing films and closing in the middle of a screenshot. 240 quick film changes in Proteus end with no more memory than the version before.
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

With a film of two hours and the same number of subtitle tracks, the first picture comes after 485 ms (mpv 0.42: 1596), and a jump 0.3 seconds later takes 476 ms (mpv 0.42: 325, because it has loaded the whole index by then). The version before needed 742 ms for that jump.

- `manysubs.py` gives a film the layout of mkvmerge, with the index and the tags at the end.
- `seekcheck.py` compares where jumps end up, from a file and from the network. `bad.py` is a server that behaves badly in different ways.
- `prefetchcheck.py` tests the `prefetch` command.
