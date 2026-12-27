#!/usr/bin/env python3
"""Tests the prefetch command: prefetchcheck.py <libmpv.so> <film on disk> <address of the same film> [name=value]..."""
import ctypes as C, sys, time
lib = C.CDLL(sys.argv[1]); disk, url = sys.argv[2:4]
class Ev(C.Structure): _fields_ = [('id', C.c_int), ('err', C.c_int), ('ud', C.c_uint64), ('data', C.c_void_p)]
class Msg(C.Structure): _fields_ = [('p', C.c_char_p), ('l', C.c_char_p), ('t', C.c_char_p), ('n', C.c_int)]
class Prop(C.Structure): _fields_ = [('name', C.c_char_p), ('fmt', C.c_int), ('data', C.c_void_p)]
lib.mpv_create.restype = C.c_void_p; lib.mpv_wait_event.restype = C.POINTER(Ev); lib.mpv_wait_event.argtypes = [C.c_void_p, C.c_double]; lib.mpv_get_property_string.restype = C.c_void_p
WATCH = ['idle-active', 'path', 'filename', 'duration', 'track-list/count', 'cache-speed', 'demuxer-cache-duration', 'demuxer-cache-idle', 'core-idle', 'pause', 'time-pos', 'playlist-count', 'seekable', 'media-title', 'stream-open-filename', 'file-size', 'demuxer-via-network']
class Player:
    def __init__(self):
        self.h = C.c_void_p(lib.mpv_create()); self.log = []; self.events = []
        for k, v in [('vo', 'null'), ('ao', 'null'), ('idle', 'yes'), ('curl-enabled', 'yes'), ('curl-second-connection', 'yes'), ('hr-seek', 'no')] + [a.split('=', 1) for a in sys.argv[4:]]:
            assert lib.mpv_set_option_string(self.h, k.encode(), v.encode()) >= 0, k
        assert lib.mpv_initialize(self.h) >= 0; lib.mpv_request_log_messages(self.h, b'v')
        for n in WATCH: lib.mpv_observe_property(self.h, 0, n.encode(), 1)
        self.run(0.3); self.clear()
    def clear(self): self.log.clear(); self.events.clear()
    def run(self, seconds, until=None):
        end = time.time() + seconds
        while time.time() < end:
            e = lib.mpv_wait_event(self.h, max(0, min(.05, end - time.time()))).contents
            if not e.id: continue
            if e.id == 2: m = C.cast(e.data, C.POINTER(Msg)).contents; self.log.append((m.p.decode(), m.l.decode(), m.t.decode().strip()))
            elif e.id == 22: self.events.append('property ' + C.cast(e.data, C.POINTER(Prop)).contents.name.decode())
            else: self.events.append(lib_name(e.id))
            if until and self.events and self.events[-1] == until: return True
        return not until
    def cmd(self, *a):
        t = time.time(); r = lib.mpv_command(self.h, (C.c_char_p * (len(a) + 1))(*[x.encode() for x in a], None)); self.took = (time.time() - t) * 1e3; return r
    def get(self, n):
        p = lib.mpv_get_property_string(self.h, n.encode())
        if not p: return None
        s = C.string_at(p).decode(); lib.mpv_free(C.c_void_p(p)); return s
    def opened(self): return sum(l[0] == 'curl' and l[2].startswith('Opening http') for l in self.log)
    def has(self, text): return any(text in l[2] for l in self.log)
    def quit(self): t = time.time(); lib.mpv_terminate_destroy(self.h); return (time.time() - t) * 1e3
lib.mpv_event_name.restype = C.c_char_p
def lib_name(i): return lib.mpv_event_name(i).decode()
bad = 0
def check(what, ok, more=''):
    global bad; bad += not ok; print('ok  ' if ok else 'FAIL', what, more, flush=True)
def pos(p): return round(float(p.get('time-pos') or -1), 2)
OPT = 'start=+61.3,aid=no,sid=2,pause=yes,user-agent=Test,ad=,vd='
def load(p, u, opt='pause=yes', wait=12):
    p.clear(); t = time.time(); assert p.cmd('loadfile', u, 'replace', '-1', opt) >= 0; ok = p.run(wait, 'playback-restart'); return ok, (time.time() - t) * 1e3

ref = Player(); load(ref, disk, OPT); want = [pos(ref), ref.get('aid'), ref.get('sid'), ref.get('sub-text'), ref.get('pause'), ref.get('duration'), ref.get('track-list/count')]; load(ref, disk); zero = [pos(ref), ref.get('aid'), ref.get('duration')]
print('expected', want, zero)
state = lambda p: [pos(p), p.get('aid'), p.get('sid'), p.get('sub-text'), p.get('pause'), p.get('duration'), p.get('track-list/count')]

p = Player(); r = p.cmd('prefetch', url); check('command returns at once', r >= 0 and p.took < 30, f'{p.took:.1f} ms'); p.run(2.5)
check('no events, no changed properties', not p.events, str(set(p.events))); check('opened in the background', p.has('Opening done'))
check('nothing is playing', p.get('idle-active') == 'yes' and p.get('path') is None and p.get('duration') is None)
ok, ms = load(p, url); check('taken over', ok and p.has('Using prefetched') and not p.has('Opening http') and [pos(p), p.get('aid'), p.get('duration')] == zero, f'{ms:.0f} ms')
a = float(p.get('demuxer-cache-duration') or 0); p.run(4); b = float(p.get('demuxer-cache-duration') or 0); check('limit is gone', b > a + 2, f'{a} s, {b} s')
p.cmd('stop'); p.run(1); ok, ms = load(p, url); check('second time without prefetch', ok and p.has('Opening http'), f'{ms:.0f} ms')

p.cmd('stop'); p.run(1); p.cmd('prefetch', url); p.run(2); ok, ms = load(p, url, OPT); check('options and start with a prefetch from 0', ok and p.has('Using prefetched') and state(p) == want, f'{ms:.0f} ms {state(p) if state(p) != want else ""}')
p.cmd('stop'); p.run(1); p.cmd('prefetch', url, '4MiB', '61.3'); p.run(2); ok, ms = load(p, url, OPT); check('prefetch with the same start', ok and p.has('Using prefetched') and state(p) == want, f'{ms:.0f} ms {state(p) if state(p) != want else ""}')
p.cmd('stop'); p.run(1); p.cmd('prefetch', url, '4MiB', '61.3'); p.run(2); ok, ms = load(p, url); check('prefetch in the middle, played from 0', ok and p.has('Using prefetched') and [pos(p), p.get('aid'), p.get('duration')] == zero, f'{ms:.0f} ms at {pos(p)}')
p.cmd('stop'); p.run(1); p.cmd('prefetch', url, '4MiB', '30'); p.run(2); ok, ms = load(p, url, OPT); check('prefetch at another start', ok and p.has('Using prefetched') and state(p) == want, f'{ms:.0f} ms')
for wait in (0, .05, .2):
    p.cmd('stop'); p.run(1); p.clear(); p.cmd('prefetch', url); p.run(wait); n = p.opened(); ok, ms = load(p, url, OPT); check(f'still connecting after {wait} s', ok and p.has('Using prefetched') and n + p.opened() == 1 and state(p) == want, f'{ms:.0f} ms' + ('' if n + p.opened() == 1 and state(p) == want else f' opened {n} {p.opened()} {state(p)}'))
p.cmd('stop'); p.run(1); p.clear(); p.cmd('prefetch', url); p.run(1); p.cmd('prefetch', ''); check('dropped with an empty address', p.took < 100, f'{p.took:.1f} ms'); p.run(.2); ok, ms = load(p, url); check('opened again after that', ok and p.has('Opening http'), f'{ms:.0f} ms')
p.cmd('stop'); p.run(1); p.cmd('prefetch', url); p.run(.05); p.cmd('prefetch', ''); check('dropped while connecting', p.took < 200, f'{p.took:.1f} ms')
p.cmd('prefetch', url); p.run(1); ok, ms = load(p, disk); check('another file is played', ok and p.has('wrong URL'), f'{ms:.0f} ms')
p.clear(); r = p.cmd('prefetch', url); p.run(2); check('while something plays', r >= 0 and p.has('Opening done') and p.get('path') == disk and not any(e in ('end-file', 'start-file', 'seek') for e in p.events)); ok, ms = load(p, url); check('and then taken over', ok and p.has('Using prefetched'), f'{ms:.0f} ms')
# The order in Proteus
lib.mpv_hook_add(p.h, C.c_uint64(0), b'on_preloaded', 50)
def proteus(start, opened, wait=6):
    """stop, loadfile append-play, and select the tracks in the on_preloaded hook"""
    p.clear(); t = time.time(); p.cmd('stop'); p.cmd('loadfile', url, 'append-play', '-1', (f'start=+{start},' if start else '') + 'aid=no,sid=no,pause=yes,ad=,vd=')
    end = time.time() + wait; ok = False
    while time.time() < end and not ok:
        e = lib.mpv_wait_event(p.h, .05).contents
        if e.id == 2: m = C.cast(e.data, C.POINTER(Msg)).contents; p.log.append((m.p.decode(), m.l.decode(), m.t.decode().strip()))
        if e.id == 25:
            hook = C.cast(e.data, C.POINTER(C.c_char_p * 1)); hid = C.cast(e.data + 8, C.POINTER(C.c_uint64)).contents.value
            lib.mpv_set_property_string(p.h, b'aid', b'1'); lib.mpv_set_property_string(p.h, b'sid', b'2'); lib.mpv_hook_continue(p.h, C.c_uint64(hid))
        ok = e.id == 21
    ms = (time.time() - t) * 1e3; p.run(.3); return ok and p.has('Using prefetched') == opened, ms
lib.mpv_set_property_string(p.h, b'user-agent', b'Test')
for start in (0, 61.3):
    p.cmd('stop'); p.run(1); p.cmd('prefetch', ''); p.run(.1); ok, ms = proteus(start, False, 12); check(f'like Proteus, start {start}, not prefetched', ok, f'{ms:.0f} ms')
for start, at, ahead in ((0, None, 3), (61.3, '61.3', 7), (61.3, None, 3), (0, None, .1), (61.3, '61.3', .1)):
    p.cmd('stop'); p.run(1); p.cmd('prefetch', url, *(('4MiB', at) if at else ())); p.run(ahead); ok, ms = proteus(start, True, 12)
    check(f'like Proteus, start {start}, prefetched {ahead} s ahead at {at}', ok and state(p) == [want[0] if start else 0.0, '1', '2', want[3] if start else p.get('sub-text'), 'yes', want[5], want[6]], f'{ms:.0f} ms {state(p)[:4]}')
p.cmd('stop'); p.run(1); p.cmd('prefetch', url); p.run(1); p.cmd('prefetch', url + '?other'); p.run(.2); ok, ms = proteus(0, False); check('another prefetch replaces the first', ok, f'{ms:.0f} ms')
lib.mpv_set_property_string(p.h, b'aid', b'auto'); lib.mpv_set_property_string(p.h, b'sid', b'auto')
p.cmd('stop'); p.run(1); p.quit(); p = Player()
p.cmd('stop'); p.run(1); p.clear(); p.cmd('prefetch', url + '.missing'); p.run(2); check('missing file: no events', not p.events, str(set(p.events))); p.clear(); p.cmd('loadfile', url + '.missing'); p.run(4, 'end-file'); check('missing file: the usual error later', 'end-file' in p.events)
p.run(.5); p.clear(); a = p.cmd('loadfile', url); p.run(.08); r = p.cmd('prefetch', url + '2'); ok = p.run(12, 'playback-restart'); check('refused while another file is opened', ok and r < 0, str(r))
p.cmd('stop'); p.run(1); p.cmd('prefetch', url); p.cmd('prefetch', url); check('same address twice', p.took < 30, f'{p.took:.1f} ms'); p.run(.1)
check('quit while connecting', p.quit() < 500)
p = Player(); p.cmd('prefetch', url); p.run(2); ms = p.quit(); check('quit with a prefetched film', ms < 500, f'{ms:.0f} ms'); ref.quit()
print('all good' if not bad else f'{bad} failed'); sys.exit(bad > 0)
