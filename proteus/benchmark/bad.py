#!/usr/bin/env python3
"""A film server that behaves badly: bad.py <port> <folder>; http://127.0.0.1:<port>/<how>/<film>

ok, hang (a second connection never gets an answer), refuse (a second one is closed right away), one (a second one
waits until the first has ended), norange (always sends everything), drop (every connection breaks after 3 MB),
cut (requests for a part with an end break off in the middle), e503 (requests for a part with an end get an error),
wrong (such requests get other bytes than asked for)
"""
import http.server, os, re, socketserver, sys, threading, time
FOLDER = sys.argv[2]; busy = {}; lock = threading.Lock()
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def do_GET(self):
        _, how, name = self.path.split('/'); path = os.path.join(FOLDER, os.path.basename(name)); size = os.path.getsize(path)
        m = re.search(r'bytes=(\d*)-(\d*)', self.headers.get('Range', '')); a, b = 0, size - 1
        if m and m[1]: a, b = int(m[1]), min(int(m[2] or b), b)
        elif m: a = size - int(m[2])
        part = bool(m and m[2]); sem = busy.setdefault(how, [0])
        # Only connections that get data count. A closed one is noticed after a moment.
        until = time.time() + (0.3 if how in ('hang', 'refuse') else 30); mine = False
        while not mine and time.time() < until:
            with lock:
                if how not in ('hang', 'refuse', 'one') or not sem[0]: sem[0] += 1; mine = True
            if not mine: time.sleep(.01)
        if not mine:
            if how == 'hang': time.sleep(20)
            self.close_connection = True; return
        try:
            if part and how == 'e503' and b - a > 1: self.send_response(503); self.send_header('Content-Length', '0'); self.end_headers(); return
            if how == 'norange': m, a, b = None, 0, size - 1
            ra = a + 1000 if part and how == 'wrong' and b - a > 2000 else a
            self.send_response(206 if m else 200); self.send_header('Content-Type', 'video/x-matroska'); self.send_header('Content-Length', str(b - ra + 1))
            if how != 'norange': self.send_header('Accept-Ranges', 'bytes')
            if m: self.send_header('Content-Range', f'bytes {ra}-{b}/{size}')
            self.end_headers(); left = b - ra + 1; sent = 0
            with open(path, 'rb') as f:
                f.seek(ra)
                while left:
                    d = f.read(min(left, 65536))
                    self.wfile.write(d); left -= len(d); sent += len(d)
                    if how == 'drop' and sent > 3e6 or how == 'cut' and part and sent > (b - a) / 2 and b - a > 1: self.close_connection = True; self.connection.close(); return
        except (BrokenPipeError, ConnectionError, ValueError, OSError): self.close_connection = True
        finally:
            with lock: sem[0] -= 1
class S(socketserver.ThreadingMixIn, http.server.HTTPServer): daemon_threads = True; allow_reuse_address = True
S(('127.0.0.1', int(sys.argv[1])), H).serve_forever()
