#!/usr/bin/env python3
"""Checks the colours of finished pictures against the mathematically correct ones.

    colour.py make FOLDER              makes the test films (needs ffmpeg)
    colour.py check FOLDER NAME FILE   compares a picture that renderbench saved (BENCH_DUMP)

Each film is a wall of 32 x 18 flat fields of 60 pixels with known values. The middle 32 x 32
pixels of a field are averaged, so dithering doesn't count as an error. All errors are in steps of
a screen with 8 bit (0 to 255).
"""
import math
import pathlib
import random
import struct
import subprocess
import sys

COLUMNS, ROWS, FIELD = 32, 18, 60
W, H = COLUMNS * FIELD, ROWS * FIELD
MATRIX = {'bt709': (.2126, .0722), 'bt601': (.299, .114), 'bt2020': (.2627, .0593)}
#        name        bits, matrix, tags for ffmpeg: matrix, primaries, curve, range
FILMS = {
    'sdr8': (8, 'bt709', 'bt709', 'bt709', 'bt709', 'tv'),
    'sdr10': (10, 'bt709', 'bt709', 'bt709', 'bt709', 'tv'),
    'full8': (8, 'bt709', 'bt709', 'bt709', 'bt709', 'pc'),
    'sd8': (8, 'bt601', 'smpte170m', 'smpte170m', 'smpte170m', 'tv'),
    'pq': (10, 'bt2020', 'bt2020nc', 'bt2020', 'smpte2084', 'tv'),
    'hlg': (10, 'bt2020', 'bt2020nc', 'bt2020', 'arib-std-b67', 'tv'),
}


def rgb_of(name):
    """The colours of the fields as R'G'B' between 0 and 1: greys, pure colours, and random ones"""
    r = random.Random(7)
    grey = [(i / 63,) * 3 for i in range(64)]
    ramps = [tuple(v if m >> k & 1 else 0 for k in range(3)) for m in range(1, 7) for v in (i / 16 for i in range(1, 17))]
    rest = COLUMNS * ROWS - len(grey) - len(ramps)
    return grey + ramps + [tuple(r.random() for _ in range(3)) for _ in range(rest)]


def codes(name):
    """The same as whole numbers for Y, Cb and Cr. Rounding them is part of the film, not an error."""
    bits, matrix, *_, span = FILMS[name]
    kr, kb = MATRIX[matrix]
    s = 1 << (bits - 8)
    out = []
    for r, g, b in rgb_of(name):
        y = kr * r + (1 - kr - kb) * g + kb * b
        u, v = (b - y) / (2 - 2 * kb), (r - y) / (2 - 2 * kr)
        if span == 'tv':
            out.append((round(y * 219 * s + 16 * s), round(u * 224 * s + 128 * s), round(v * 224 * s + 128 * s)))
        else:
            top = (1 << bits) - 1
            out.append((round(y * top), min(round(u * top + 128 * s), top), min(round(v * top + 128 * s), top)))
    return out


def exact(name):
    """What a screen with the colours of the film has to get, without rounding"""
    bits, matrix, *_, span = FILMS[name]
    kr, kb = MATRIX[matrix]
    s, out = 1 << (bits - 8), []
    for y, u, v in codes(name):
        if span == 'tv':
            y, u, v = (y - 16 * s) / (219 * s), (u - 128 * s) / (224 * s), (v - 128 * s) / (224 * s)
        else:
            top = (1 << bits) - 1
            y, u, v = y / top, (u - 128 * s) / top, (v - 128 * s) / top
        r, b = y + (2 - 2 * kr) * v, y + (2 - 2 * kb) * u
        g = (y - kr * r - kb * b) / (1 - kr - kb)
        out.append(tuple(min(max(c, 0), 1) * 255 for c in (r, g, b)))
    return out


def on_screen(name):
    """The same for a normal screen (BT.709). Old films were made for other red, green and blue."""
    if FILMS[name][3] != 'smpte170m':
        return exact(name)
    out = []
    for field in exact(name):
        r, g, b = ((c / 255) ** 2.4 for c in field)
        light = (.939542 * r + .050181 * g + .010277 * b, .017772 * r + .965793 * g + .016435 * b, -.001622 * r - .004370 * g + 1.005991 * b)
        out.append(tuple(min(max(c, 0), 1) ** (1 / 2.4) * 255 for c in light))
    return out


def fields(path):
    data = pathlib.Path(path).read_bytes()
    out = []
    for i in range(COLUMNS * ROWS):
        x0, y0 = i % COLUMNS * FIELD + 14, i // COLUMNS * FIELD + 14
        total = [0, 0, 0]
        for y in range(y0, y0 + 32):
            row = data[(y * W + x0) * 4:(y * W + x0 + 32) * 4]
            for c in range(3):
                total[c] += sum(row[c::4])
        out.append(tuple(t / 1024 for t in total))
    return out


def make(folder):
    for name, (bits, _, matrix, primaries, curve, span) in FILMS.items():
        planes = [b'', b'', b'']
        all_codes = codes(name)
        for plane in range(3):
            size = FIELD if plane == 0 else FIELD // 2
            for row in range(ROWS):
                line = b''.join((struct.pack('<H', c[plane]) if bits > 8 else bytes([c[plane]])) * size
                                for c in all_codes[row * COLUMNS:(row + 1) * COLUMNS])
                planes[plane] += line * size
        film = pathlib.Path(folder) / f'colour-{name}.mkv'
        kind = 'yuv420p10le' if bits > 8 else 'yuv420p' if span == 'tv' else 'yuvj420p'
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', kind, '-s', f'{W}x{H}', '-r', '24', '-i', '-',
                        # Only names the colours. The options for the output would convert them.
                        '-vf', f'setparams=colorspace={matrix}:color_primaries={primaries}:color_trc={curve}:range={span}',
                        '-c:v', 'ffv1',
                        str(film)], input=b''.join(planes) * 24, check=True)
        print(film)


def check(name, path):
    got, want = fields(path), on_screen(name)
    errors = [abs(g - w) for a, b in zip(got, want) for g, w in zip(a, b)]
    worst = max(range(len(errors)), key=errors.__getitem__)
    i, c = divmod(worst, 3)
    tint = max(max(got[k]) - min(got[k]) for k in range(64))
    return {'average': round(sum(errors) / len(errors), 3), 'worst': round(errors[worst], 2), 'tint of greys': round(tint, 2),
            'worst field': f'{"RGB"[c]} of {tuple(round(v) for v in want[i])}: {got[i][c]:.1f}'}


def light(name, field):
    """Light of an HDR film in cd/m2, as BT.2020. HLG is shown as on a screen with 1000 cd/m2."""
    if name == 'pq':
        def curve(v):
            p = max(v, 0) ** (1 / 78.84375)
            return 10000 * (max(p - .8359375, 0) / (18.8515625 - 18.6875 * p)) ** (1 / .1593017578125)
        return [curve(c / 255) for c in field]
    scene = [v * v / 3 if v <= .5 else (math.exp((v - .55991073) / .17883277) + .28466892) / 12 for v in (c / 255 for c in field)]
    y = .2627 * scene[0] + .6780 * scene[1] + .0593 * scene[2]
    return [1000 * c * y ** .2 if y else 0 for c in scene]


def oklab(xyz):
    x, y, z = xyz
    l, m, s = (math.copysign(abs(v) ** (1 / 3), v) for v in (
        .8189330101 * x + .3618667424 * y - .1288597137 * z,
        .0329845436 * x + .9293118715 * y + .0361456387 * z,
        .0482003018 * x + .2643662691 * y + .6338517070 * z))
    return (.2104542553 * l + .7936177850 * m - .0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + .4505937099 * s,
            .0259040371 * l + .7827717662 * m - .8086757660 * s)


def check_hdr(name, path):
    """HDR on a normal screen has no single right answer. But hues and greys have to stay what they are."""
    got, film = fields(path), [light(name, f) for f in exact(name)]
    hue, greys = [], []
    for i, (out, src) in enumerate(zip(got, film)):
        r, g, b = (c / 203 for c in src)
        a = oklab((.636958 * r + .144617 * g + .168881 * b, .262700 * r + .677998 * g + .059302 * b, .028073 * g + 1.060985 * b))
        r, g, b = ((c / 255) ** 2.2 for c in out)
        o = oklab((.412391 * r + .357584 * g + .180481 * b, .212639 * r + .715169 * g + .072192 * b, .019331 * r + .119195 * g + .950532 * b))
        if i < 64:
            greys.append((src[0], (sum(out) / 3), max(out) - min(out)))
        elif math.hypot(a[1], a[2]) > .05 and math.hypot(o[1], o[2]) > .03:
            turn = abs(math.degrees(math.atan2(o[2], o[1]) - math.atan2(a[2], a[1]))) % 360
            hue.append(min(turn, 360 - turn))
    hue.sort()
    show = {n: next(round(o, 1) for l, o, _ in greys if l >= n) for n in (1, 10, 50, 100, 203, 400, 700) if any(l >= n for l, *_ in greys)}
    # Steps between neighbouring greys that got lost, up to the brightest the film can have
    lost = sum(1 for x, y in zip(greys, greys[1:]) if x[0] < 1000 and y[1] - x[1] < .3)
    return {'hue error, middle': round(hue[len(hue) // 2], 1), 'worst tenth': round(hue[len(hue) * 9 // 10], 1),
            'tint of greys': round(max(t for *_, t in greys), 2), 'lost grey steps': lost, 'cd/m2 -> 0 to 255': show}


if __name__ == '__main__':
    if sys.argv[1] == 'make':
        make(sys.argv[2])
    else:
        print((check_hdr if sys.argv[2] in ('pq', 'hlg') else check)(sys.argv[2], sys.argv[3]))
