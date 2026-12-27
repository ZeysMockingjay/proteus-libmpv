#!/usr/bin/env python3
"""A film server that is far away: far.py <port> <folder>

Every answer takes 75 ms, a new connection 70 ms more, and each one gets at most 100 Mbit/s.
"""
import asyncio
import pathlib
import re
import sys

ANSWER, CONNECT, SPEED, STEP = 0.075, 0.070, 100e6 / 8, 0.005
FOLDER = pathlib.Path(sys.argv[2])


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
                    part = data.read(min(left, int(SPEED * STEP)))
                    writer.write(part)
                    await writer.drain()
                    left -= len(part)
                    due = max(due + STEP, clock() - 0.05)
                    await asyncio.sleep(max(0, due - clock()))
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    finally:
        writer.close()


async def main():
    server = await asyncio.start_server(serve, '127.0.0.1', int(sys.argv[1]))
    async with server:
        await server.serve_forever()

asyncio.run(main())
