#!/usr/bin/env python3
"""Moves the tags of a Matroska file behind its index, as mkvmerge does it: manysubs.py <in from ffmpeg> <out>

The index of a film with 43 subtitle tracks is more than 1 MB, and the tags come right after it.
"""
import shutil, sys

def vint(f):
    a = f.read(1)[0]; n = 1
    while not a & (0x80 >> (n - 1)): n += 1
    v = a & (0x7f >> (n - 1)) if n < 8 else 0
    for b in f.read(n - 1): v = v << 8 | b
    return v, n
def ident(f):
    a = f.read(1)
    if not a: return b''
    n = 1
    while not a[0] & (0x80 >> (n - 1)): n += 1
    return a + f.read(n - 1)
def size8(n): return (n | 1 << 56).to_bytes(8, 'big')
def el(i, d): return i + (bytes([0x80 | len(d)]) if len(d) < 127 else size8(len(d))) + d

src, out = sys.argv[1:]
shutil.copyfile(src, out)
with open(out, 'r+b') as f:
    ident(f); n, _ = vint(f); f.seek(n, 1)                       # EBML header
    assert ident(f) == b'\x18\x53\x80\x67'; sz_at = f.tell(); seg, k = vint(f); assert k == 8; base = f.tell()
    end = f.seek(0, 2); f.seek(base); parts = {}
    while f.tell() < end:
        at = f.tell(); i = ident(f); n, _ = vint(f); parts.setdefault(i, []).append((at, f.tell() + n)); f.seek(n, 1)
    names = {b'\x15\x49\xa9\x66': 'info', b'\x16\x54\xae\x6b': 'tracks', b'\x12\x54\xc3\x67': 'tags', b'\x1c\x53\xbb\x6b': 'cues', b'\x1f\x43\xb6\x75': 'clusters', b'\x11\x4d\x9b\x74': 'seekhead', b'\xec': 'void', b'\x19\x41\xa4\x69': 'attachments', b'\x10\x43\xa7\x70': 'chapters'}
    t0, t1 = parts[b'\x12\x54\xc3\x67'][0]; f.seek(t0); tags = f.read(t1 - t0)
    c0, c1 = parts[b'\x1c\x53\xbb\x6b'][0]; assert c1 == end
    f.seek(t0); f.write(b'\xec' + size8(t1 - t0 - 9) + bytes(t1 - t0 - 9))   # a gap where they were
    f.seek(end); f.write(tags); f.seek(sz_at); f.write(size8(end + len(tags) - base))
    # a new table of contents, in the place of the old one and the gap behind it
    s0, s1 = parts[b'\x11\x4d\x9b\x74'][0]; v0, v1 = parts[b'\xec'][0]; assert v0 == s1
    where = {b'\x15\x49\xa9\x66': 0, b'\x16\x54\xae\x6b': 0, b'\x1c\x53\xbb\x6b': 0, b'\x12\x54\xc3\x67': end}
    body = b''.join(el(b'\x4d\xbb', el(b'\x53\xab', i) + el(b'\x53\xac', ((p or parts[i][0][0]) - base).to_bytes(5, 'big'))) for i, p in where.items())
    new = el(b'\x11\x4d\x9b\x74', body); rest = v1 - s0 - len(new); print('gap left', rest); assert rest >= 9
    f.seek(s0); f.write(new + b'\xec' + size8(rest - 9) + bytes(rest - 9))
    print({names.get(k, k.hex()): (len(v), sum(b - a for a, b in v)) for k, v in parts.items()})
