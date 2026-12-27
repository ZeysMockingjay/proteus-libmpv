#!/usr/bin/env python3
"""Draws the animation of the main page from results.jsonl: how long each version takes until the
first picture of a film, ten times slowed down.

    ffmpeg -i <folder with the films>/film-h264.mkv -map 0:v -frames:v 8 -vf scale=960:540 pictures/f%d.png
    ./race.py pictures <a font file> ../page/first-picture.webp

Needs python3-pil.
"""
import json
import pathlib
import statistics
import sys

from PIL import Image, ImageDraw, ImageFont

pictures, font, out = sys.argv[1:4]
HERE = pathlib.Path(__file__).resolve().parent
rows = [json.loads(line) for line in (HERE / 'results.jsonl').read_text().splitlines()]
first = {v: round(statistics.median(r['first_ms'] for r in rows if r['version'] == v and r['test'] == '1080p'))
         for v in ('mpv', 'proteus')}

SLOW = 10
STEP = 40                   # ms for each picture of the animation
END = 2700                  # the film goes on for a moment
SIZE = (1000, 372)
SCALE = 2                   # drawn larger first, for smooth edges
# In grey, as the colours of this film are very loud
film = [Image.open(f'{pictures}/f{i}.png').convert('L').convert('RGB').resize((464 * SCALE, 261 * SCALE), Image.LANCZOS) for i in range(1, 9)]


def text(size, weight):
    f = ImageFont.truetype(font, size * SCALE)
    try:
        f.set_variation_by_axes([weight])
    except OSError:
        pass
    return f


NAME, TIME, NOTE = text(19, 600), text(19, 600), text(13, 400)
mask = Image.new('L', film[0].size)
ImageDraw.Draw(mask).rounded_rectangle((0, 0, mask.width - 1, mask.height - 1), 12 * SCALE, fill=255)


def draw(ms):
    im = Image.new('RGBA', (SIZE[0] * SCALE, SIZE[1] * SCALE), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((0, 0, im.width - 1, im.height - 1), 18 * SCALE, fill='#15181d')
    for k, (version, name) in enumerate((('mpv', 'mpv 0.42'), ('proteus', 'Proteus libmpv'))):
        x, y = (24 + k * 488) * SCALE, 58 * SCALE
        wait = first[version] * SLOW
        shown = ms >= wait
        if shown:
            n = min(len(film) - 1, int((ms - wait) / (1000 / 24 * SLOW)))
            im.paste(film[n], (x, y), mask)
        else:
            d.rounded_rectangle((x, y, x + mask.width - 1, y + mask.height - 1), 12 * SCALE, fill='#000000')
        d.text((x, 21 * SCALE), name, font=NAME, fill='#e6edf3' if version == 'proteus' else '#9198a1')
        label = f'{min(ms / SLOW, first[version]):.0f} ms'
        d.text((x + mask.width, 21 * SCALE), label, font=TIME, anchor='ra',
               fill='#e6edf3' if shown else '#6e7681')
    d.text((im.width // 2, 336 * SCALE), 'From opening a 1080p film to its first picture, 10 times slowed down', font=NOTE, anchor='ma', fill='#9198a1')
    return im.resize(SIZE, Image.LANCZOS)


frames = [draw(ms) for ms in range(0, END, STEP)]
frames[0].save(out, save_all=True, append_images=frames[1:], duration=[STEP] * (len(frames) - 1) + [1200], loop=0, quality=84, method=4)
print(first, len(frames), 'pictures', pathlib.Path(out).stat().st_size // 1000, 'kB')
