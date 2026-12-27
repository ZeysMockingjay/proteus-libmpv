<div align="center">

<img src="../proteus/page/icon.png" alt="" width="96" />

# Proteus libmpv

**The engine of [Proteus](https://github.com/ZeysMockingjay/Proteus): mpv for apps, tuned.**<br />
Films start and jump much sooner, and the graphics chip has less to do.

<sub>Based on <a href="https://github.com/mpv-player/mpv">mpv</a> 0.42 by the mpv developers</sub>

<img src="../proteus/page/first-picture.webp" alt="Two players open the same film, slowed down ten times. The first picture appears after 63 milliseconds with this version, and after 175 milliseconds with mpv 0.42" width="760" />

<sub>Drawn from the measured times, with a test film.</sub>

<br />

<picture><source media="(prefers-color-scheme: dark)" srcset="../proteus/page/comparison-dark.svg" /><img src="../proteus/page/comparison-light.svg" alt="Compared with mpv 0.42: the first picture of a film appears after 63 instead of 175 milliseconds, and after 405 instead of 788 if the film is on a distant server. A jump takes 16 instead of 26 milliseconds, and 109 instead of 205 on a distant server. For each picture, the graphics chip works 6.4 instead of 8.9 milliseconds with a 1080p film, and 14.4 instead of 28.4 milliseconds with a 4K film." width="1000" /></picture>

<sub>Measured on a laptop from 2016 (Core i7-6500U, HD Graphics 520), with the second connection for the distant server. [All numbers, and how to repeat the test](../proteus/benchmark/README.md)</sub>

<br />

<a href="https://buymeacoffee.com/MaximilianRosenbaum"><picture><source media="(prefers-color-scheme: dark)" srcset="../proteus/page/coffee-dark.svg" /><img src="../proteus/page/coffee-light.svg" alt="Buy me a coffee" height="48" /></picture></a>

<sub>I build this in my free time. If it makes your film night a little nicer, a coffee keeps me going.</sub>

</div>

## What is it?

[mpv](https://mpv.io) is a video player, and libmpv is the same player as a library, for apps that want to show films in their own window. ffmpeg decodes the picture and the sound, libmpv does the rest: timing, subtitles, colours, scaling and drawing.

This version is a drop-in replacement for libmpv 0.42. It has the same functions and options, a few new ones, and nothing was removed.

It was made for [Proteus](https://github.com/ZeysMockingjay/Proteus), a clean, glassy desktop player for Jellyfin, which plays every film with it. You can use it in any other app with libmpv as well.

## What is different?

**Faster**

- While a film is still being opened, the graphics chip already gets ready for it: shaders, scaling tables and memory for the pictures. mpv only starts with that once the first picture is decoded.
- The first picture is shown as soon as it is decoded. mpv waits until the decoder has a few more in reserve. The same goes for the first picture after a jump.
- The first picture no longer waits for a noise pattern that mpv computes at every start. It is always the same, so it is a table now. The app's window also doesn't freeze for that time.
- Subtitles and fonts are only looked up when there is something to show.
- With hardware decoding, one thread is enough for the decoder. Four of them, as before, only keep pictures waiting and need 47 MB more memory with a 4K film.
- A film that fits the screen exactly is drawn directly, without a copy in between.
- Colours are scaled with fewer and smaller steps in between. If a film is shown smaller than it is, like 4K on a 1080p screen, they are scaled the simple way.
- After a jump, the first pictures skip the queue of the hardware decoder.

**Faster over the internet**

- The new option `curl-second-connection=yes` opens a second connection to the server. It fetches the index at the end of a film while the first one already loads the beginning, and is ready for the next jump. It is off by default, because a few servers only allow one connection.
- A part of what was just played stays in memory, so jumping back a little needs no new request.

**More stable**

- Fixed a crash when an app closes libmpv and unloads it right away. A script could still be running at that moment.
- Fixes from newer versions of mpv: no stalls when the graphics chip is still busy with a picture, and less copying for compressed MKV tracks.

**What stays the same:** decoding takes as long as before, because that is the job of ffmpeg. The picture differs by at most 1 of 255 brightness steps in almost every pixel. [More about that](../proteus/benchmark/README.md#is-the-picture-the-same)

## Use it

```sh
git clone https://github.com/ZeysMockingjay/proteus-libmpv.git
cd proteus-libmpv
meson setup build --buildtype=release -Dlibmpv=true -Dcplayer=false
ninja -C build
sudo ninja -C build install
```

You need the same tools and libraries as for mpv. They are listed in [its README](../README.md#compilation).

The changes are one commit each, so you can also pick the ones you like:

```sh
git log v0.42.0..proteus
```

## Credits

All of this stands on **[mpv](https://github.com/mpv-player/mpv)** and [its contributors](https://github.com/mpv-player/mpv/graphs/contributors), who built it over many years. If you like the player, they deserve your thanks first. The changes here are by Maximilian Rosenbaum.

This version is not made or supported by the mpv project. Found a bug? Please [report it here](https://github.com/ZeysMockingjay/proteus-libmpv/issues), not to mpv.

[GPL-2.0 or later](../LICENSE.GPL), with parts under [LGPL-2.1 or later](../LICENSE.LGPL), like mpv. The details are in [Copyright](../Copyright).
