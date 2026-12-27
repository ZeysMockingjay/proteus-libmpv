<div align="center">

<img src="../proteus/page/icon.png" alt="" width="96" />

# Proteus libmpv

**The engine of Proteus: mpv for apps, tuned.**<br />
Films appear sooner, and the graphics chip has less to do.

<sub>Based on <a href="https://github.com/mpv-player/mpv">mpv</a> 0.42 by the mpv developers</sub>

<br />

<picture><source media="(prefers-color-scheme: dark)" srcset="../proteus/page/comparison-dark.svg" /><img src="../proteus/page/comparison-light.svg" alt="Compared with mpv 0.42: the first picture of a film appears after 108 instead of 181 milliseconds. For each picture, the graphics chip works 6.6 instead of 9.3 milliseconds with a 1080p film, and 14.8 instead of 28.2 milliseconds with a 4K film." width="1000" /></picture>

<sub>Measured on a laptop from 2016 (Core i7-6500U, HD Graphics 520). [All numbers, and how to repeat the test](../proteus/benchmark/README.md)</sub>

<br />

<a href="https://buymeacoffee.com/MaximilianRosenbaum"><picture><source media="(prefers-color-scheme: dark)" srcset="../proteus/page/coffee-dark.svg" /><img src="../proteus/page/coffee-light.svg" alt="Buy me a coffee" height="48" /></picture></a>

<sub>I build this in my free time. If it makes your film night a little nicer, a coffee keeps me going.</sub>

</div>

## What is it?

[mpv](https://mpv.io) is a video player, and libmpv is the same player as a library, for apps that want to show films in their own window. ffmpeg decodes the picture and the sound, libmpv does the rest: timing, subtitles, colours, scaling and drawing.

This version is a drop-in replacement for libmpv 0.42. It has the same functions and options, and nothing was removed.

## What is different?

**Faster**

- The first picture no longer waits for a noise pattern that mpv computes at every start. It is always the same, so it is a table now. The app's window also doesn't freeze for that time.
- A film that fits the screen exactly is drawn directly, without a copy in between.
- Colours are scaled with fewer and smaller steps in between. If a film is shown smaller than it is, like 4K on a 1080p screen, they are scaled the simple way.
- After a seek, the first pictures skip the queue of the hardware decoder.

**More stable**

- Fixed a crash when an app closes libmpv and unloads it right away. A script could still be running at that moment.
- Fixes from newer versions of mpv: no stalls when the graphics chip is still busy with a picture, and less copying for compressed MKV tracks.

**What stays the same:** seeking takes as long as before, and so does decoding, because that is the job of ffmpeg. The picture differs by at most 1 of 255 brightness steps in almost every pixel. [More about that](../proteus/benchmark/README.md#is-the-picture-the-same)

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
