#!/usr/bin/env python3
"""Compares where jumps end up: seekcheck.py <libmpv.so> <reference file> <other file or address> [name=value]...

Each start position is opened anew, so that the index isn't loaded yet. With PLAY=<seconds>, it plays
up to that long before each jump, so that jumps happen while the index is on its way.
"""
import ctypes as C, os, random, sys, time
lib = C.CDLL(sys.argv[1]); refname, other = sys.argv[2:4]
class Ev(C.Structure): _fields_ = [('id', C.c_int), ('err', C.c_int), ('ud', C.c_uint64), ('data', C.c_void_p)]
class Msg(C.Structure): _fields_ = [('p', C.c_char_p), ('l', C.c_char_p), ('t', C.c_char_p), ('n', C.c_int)]
lib.mpv_create.restype = C.c_void_p; lib.mpv_wait_event.restype = C.POINTER(Ev); lib.mpv_get_property_string.restype = C.c_void_p
lib.mpv_wait_event.argtypes = [C.c_void_p, C.c_double]
h = C.c_void_p(lib.mpv_create())
for k, v in [('vo', 'null'), ('ao', 'null'), ('idle', 'yes'), ('pause', 'yes'), ('vd-lavc-threads', '1'), ('curl-enabled', 'yes'), ('curl-second-connection', 'yes'), ('sub-visibility', 'yes')] + [a.split('=', 1) for a in sys.argv[4:]]:
    r = lib.mpv_set_option_string(h, k.encode(), v.encode()); assert r >= 0, (k, r)
assert lib.mpv_initialize(h) >= 0
lib.mpv_request_log_messages(h, b'v'); used = {}
def get(n):
    p = lib.mpv_get_property_string(h, n.encode())
    if not p: return None
    s = C.string_at(p).decode(); lib.mpv_free(C.c_void_p(p)); return s
def cmd(*a): return lib.mpv_command(h, (C.c_char_p * (len(a) + 1))(*[x.encode() for x in a], None))
def wait(what, seconds=15):
    for _ in range(int(seconds * 20)):
        while True:
            e = lib.mpv_wait_event(h, 0.05).contents
            if e.id == 2:
                t = C.cast(e.data, C.POINTER(Msg)).contents.t.decode()
                for w in ('bytes of the cues', 'Parsing cues', 'in the background', 'Generating'):
                    if w in t: used[w] = used.get(w, 0) + 1
            if e.id == what: return True
            if e.id == 7 and what != 7: return False
            if e.id == 0: break
    return False
def look(f, start, jumps):
    out = []
    assert cmd('loadfile', f, 'replace', '-1', f'start={start}') >= 0
    ok = wait(21); out.append((ok, get('time-pos'), get('sub-text')))
    for j, how in jumps:
        if play:
            cmd('set', 'pause', 'no'); time.sleep(random.uniform(.05, play)); cmd('set', 'pause', 'yes')
        cmd('seek', str(j), how); ok = wait(21); out.append((ok, get('time-pos'), get('sub-text')))
    cmd('stop'); wait(7, 1); return out
play = float(os.environ.get('PLAY', 0))
random.seed(int(os.environ.get('SEED', 1))); bad = 0; n = int(os.environ.get('RUNS', 12)); dur = float(os.environ.get('DUR', 190))
for i in range(n):
    start = round(random.uniform(0, dur), 3) if i else 0
    jumps = [(round(random.uniform(0, dur), 3), random.choice(['absolute+keyframes', 'absolute+exact', 'absolute-percent+keyframes'])) for _ in range(3)]
    jumps = [(round(j / dur * 100, 2), w) if 'percent' in w else (j, w) for j, w in jumps]
    a, b = look(refname, start, jumps), look(other, start, jumps)
    if play: a[0] = b[0] = (True,)  # it plays on from here
    if a != b or not all(x[0] for x in a): bad += 1; print('DIFFERENT', start, jumps, a, b, sep='\n   ')
print(f'{n * 4} positions, {bad} runs differ, used: {used}')
