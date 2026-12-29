#!/usr/bin/env python3
"""Prints the results of run.sh and draws them as the graph on the main page."""
import json
import pathlib
import statistics

HERE = pathlib.Path(__file__).parent
FONT = "-apple-system,'Segoe UI',Ubuntu,Cantarell,'Noto Sans',Helvetica,Arial,sans-serif"
THEMES = {
    'light': {'card': '#f6f7f8', 'track': '#e6e8eb', 'other': '#b9bdc4', 'text': '#1f2328', 'dim': '#656c76', 'own': '#4b515b'},
    'dark': {'card': '#15181d', 'track': '#23272e', 'other': '#4d535d', 'text': '#f0f2f5', 'dim': '#9198a1', 'own': '#d5d9e0'},
}
WIDTH, HEIGHT, GAP, PADDING = 1000, 196, 16, 26
CARD = (WIDTH - 2 * GAP) / 3
NAMES = ('mpv 0.42', 'Proteus libmpv')
COLUMNS = 3
CARDS = (
    ('1080p', 'first_ms', 'From opening a film to a picture', 'faster', lambda v: f'{v:.0f} ms'),
    ('seek', 'seek_ms', 'Jumping in a film', 'faster', lambda v: f'{v:.0f} ms'),
    ('far', 'seek_ms', 'Jumping, film on a distant server', 'faster', lambda v: f'{v:.0f} ms'),
    ('1080p', 'gpu_ms', 'Graphics work, 1080p film', 'less', lambda v: f'{v:.1f} ms'),
    ('4k', 'gpu_ms', 'Graphics work, 4K film', 'less', lambda v: f'{v:.1f} ms'),
    ('far', 'first_ms', 'First picture from a distant server', 'faster', lambda v: f'{v:.0f} ms'),
    ('1080p-10bit', 'cpu_percent', 'Playing HEVC with 10 bit', 'less', lambda v: f'{v:.0f} % CPU'),
    ('1080p-10bit', 'draw_thread_ms', 'Drawing each picture of it', 'less', lambda v: f'{v:.1f} ms'),
    ('hdr', 'gpu_ms', 'Graphics work, 1080p HDR film', 'less', lambda v: f'{v:.1f} ms'),
)
ROWS = [(test, key, f'{what}, {film}', show)
        for test, film in (('1080p', '1080p H.264'), ('1080p-10bit', '1080p HEVC, 10 bit'), ('hdr', '1080p HDR'), ('4k', '4K HEVC'))
        for key, what, show in (
            ('first_ms', 'First picture', lambda v: f'{v:.0f} ms'),
            ('gpu_ms', 'Graphics chip for each picture', lambda v: f'{v:.1f} ms'),
            ('cpu_percent', 'Processor', lambda v: f'{v:.1f} %'),
            ('memory_mb', 'Memory', lambda v: f'{v:.0f} MB'))]
ROWS += [(test, key, label, lambda v: f'{v:.0f} ms') for test, key, label in (
    ('seek', 'seek_ms', 'Jump, 1080p H.264'),
    ('seek-10bit', 'seek_ms', 'Jump, 1080p HEVC, 10 bit'),
    ('far', 'first_ms', 'First picture, distant server'),
    ('far-resume', 'first_ms', 'First picture in the middle of the film, distant server'),
    ('far', 'seek_ms', 'Jump, distant server'))]
ROWS += [('1080p-10bit', 'draw_thread_ms', 'Drawing thread for each picture, 1080p HEVC, 10 bit', lambda v: f'{v:.1f} ms')]


def claim(old, new, word):
    ratio = old / new
    if 0.96 < ratio < 1.04:
        return 'The same'
    if ratio < 1:
        return f'{(new / old - 1) * 100:.0f} % more'
    return f'{ratio:.1f}× {word}' if ratio >= 1.5 else f'{(1 - new / old) * 100:.0f} % {word}'


def card(theme, index, label, head, rows):
    row, column = divmod(index, COLUMNS)
    x, top = column * (CARD + GAP), row * (HEIGHT + GAP)
    left, right = x + PADDING, x + CARD - PADDING
    longest = max(value for _, value, _ in rows)
    parts = [
        f'<rect x="{x:.1f}" y="{top}" width="{CARD:.1f}" height="{HEIGHT}" rx="8" fill="{theme["card"]}"/>',
        f'<text x="{left:.1f}" y="{top + 36}" font-size="15" fill="{theme["dim"]}">{label}</text>',
        f'<text x="{left:.1f}" y="{top + 74}" font-size="32" font-weight="500" letter-spacing="-0.6" fill="{theme["own"]}">{head}</text>',
    ]
    for place, (name, value, text) in enumerate(rows):
        own, line = place == 1, top + 116 + place * 38
        look = f'font-size="15" fill="{theme["text" if own else "dim"]}"' + (' font-weight="600"' if own else '')
        parts += [
            f'<text x="{left:.1f}" y="{line}" {look}>{name}</text>',
            f'<text x="{right:.1f}" y="{line}" {look} text-anchor="end">{text}</text>',
            f'<rect x="{left:.1f}" y="{line + 10}" width="{right - left:.1f}" height="4" rx="2" fill="{theme["track"]}"/>',
            f'<rect x="{left:.1f}" y="{line + 10}" width="{(right - left) * value / longest:.1f}" height="4" rx="2" fill="{theme["own" if own else "other"]}"/>',
        ]
    return '\n'.join(parts)


def compare(test, key):
    values = [[r[key] for r in results if r['version'] == v and r['test'] == test] for v in ('mpv', 'proteus')]
    return values, [statistics.median(v) for v in values]


results = [json.loads(line) for line in (HERE / 'results.jsonl').read_text().splitlines()]
print(f'| Median (range) | {NAMES[0]} | {NAMES[1]} |\n|---|---|---|')
for test, key, label, show in ROWS:
    values, middle = compare(test, key)
    print(f'| {label} | ' + ' | '.join(f'{show(m)} ({show(min(v))} to {show(max(v))})' for m, v in zip(middle, values)) + ' |')
content = []
for test, key, label, word, show in CARDS:
    _, (old, new) = compare(test, key)
    content.append((label, claim(old, new, word), ((NAMES[0], old, show(old)), (NAMES[1], new, show(new)))))
lines = -(-len(CARDS) // COLUMNS)
total = lines * HEIGHT + (lines - 1) * GAP
for name, theme in THEMES.items():
    body = '\n'.join(card(theme, i, *c) for i, c in enumerate(content))
    (HERE.parent / 'page' / f'comparison-{name}.svg').write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{WIDTH}" height="{total}" viewBox="0 0 {WIDTH} {total}" font-family="{FONT}">\n{body}\n</svg>\n')
