#!/usr/bin/env python3
"""A film server that is far away: far.py <port> <folder> [answer ms] [connection ms] [Mbit/s for all together]

Every answer takes 75 ms, a new connection 70 ms more, and each one gets at most 100 Mbit/s.
"""
import asyncio
import pathlib
import re
import sys

ANSWER, CONNECT, SPEED, STEP = 0.075, 0.070, 100e6 / 8, 0.005
FOLDER = pathlib.Path(sys.argv[2])
if len(sys.argv) > 3:
    ANSWER, CONNECT, SPEED = float(sys.argv[3]) / 1e3, float(sys.argv[4]) / 1e3, float(sys.argv[5]) * 1e6 / 8
SHARED = len(sys.argv) > 3
busy = {}


async def serve(reader, writer):
    await asyncio.sleep(CONNECT)
    try:
        while request := (await reader.readuntil(b'\r\n\r\n')).decode():
            film = FOLDER / pathlib.Path(request.split()[1]).name
            size = film.stat().st_size
            start, end = 0, size - 1
            asked = re.search(r'range: *bytes=(\d*)-(\d*)', request, re.I)
            if asked and asked[1]:
                start, end = int(asked[1]), min(int(asked[2] or end), end)
            elif asked:
                start = max(0, size - int(asked[2]))
            await asyncio.sleep(ANSWER)
            writer.write((f'HTTP/1.1 {"206 Partial Content" if asked else "200 OK"}\r\n'
                          'Content-Type: video/x-matroska\r\nAccept-Ranges: bytes\r\n'
                          f'Content-Length: {end - start + 1}\r\n'
                          + (f'Content-Range: bytes {start}-{end}/{size}\r\n' if asked else '') + '\r\n').encode())
            clock = asyncio.get_running_loop().time
            with film.open('rb') as data:
                data.seek(start)
                left, due = end - start + 1, clock()
                while left > 0:
                    # The connections that are busy right now share the line
                    now = clock()
                    busy[writer] = now
                    others = sum(1 for t in busy.values() if t > now - 0.02) if SHARED else 1
                    part = data.read(min(left, max(1, int(SPEED * STEP / others))))
                    writer.write(part)
                    await writer.drain()
                    left -= len(part)
                    due = max(due + STEP, clock() - 0.05)
                    await asyncio.sleep(max(0, due - clock()))
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    finally:
        busy.pop(writer, None)
        writer.close()


async def main():
    server = await asyncio.start_server(serve, '127.0.0.1', int(sys.argv[1]))
    async with server:
        await server.serve_forever()

asyncio.run(main())
