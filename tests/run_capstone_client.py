#!/usr/bin/env python3
"""Capstone A client smoke test on a real GL context (CTest label "gl").

1. geserver hosts a short bot match on a free port and records it.
2. gefps joins with --autoplay (the bot brain plays the local player),
   renders the cooked map, and writes a screenshot.
3. gefps replays the recording in the demo viewer and writes a screenshot.
Both runs must exit cleanly and both screenshots must contain a real scene:
many distinct colours, not a cleared or single-colour frame.
"""
import argparse
import os
from pathlib import Path
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib


def png_colours(path):
    data = Path(path).read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise RuntimeError(f'{path} is not a PNG')
    pos, idat, width, height = 8, b'', 0, 0
    while pos < len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos+8])
        body = data[pos+8:pos+8+length]
        if kind == b'IHDR':
            width, height, depth, colour = struct.unpack('>IIBB', body[:10])
            if depth != 8 or colour not in (2, 6):
                raise RuntimeError('unexpected PNG format')
            bpp = 4 if colour == 6 else 3
        elif kind == b'IDAT':
            idat += body
        pos += 12+length
    raw = zlib.decompress(idat)
    stride = width*bpp
    previous = bytearray(stride)
    colours = set()
    for y in range(height):
        row = bytearray(raw[y*(stride+1)+1:(y+1)*(stride+1)])
        f = raw[y*(stride+1)]
        for x in range(stride):
            a = row[x-bpp] if x >= bpp else 0
            b = previous[x]
            c = previous[x-bpp] if x >= bpp else 0
            if f == 1:
                row[x] = (row[x]+a) & 255
            elif f == 2:
                row[x] = (row[x]+b) & 255
            elif f == 3:
                row[x] = (row[x]+(a+b)//2) & 255
            elif f == 4:
                p = a+b-c
                pa, pb, pc = abs(p-a), abs(p-b), abs(p-c)
                row[x] = (row[x]+(a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        previous = row
        if y % 8 == 0:
            for x in range(0, stride, bpp*8):
                colours.add(bytes(row[x:x+3]))
    return width, height, len(colours)


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--bin', required=True, help='directory holding geserver and gefps')
    args = ap.parse_args()
    bin_dir = Path(args.bin)
    with tempfile.TemporaryDirectory(prefix='ge-client-smoke-') as temp:
        temp = Path(temp)
        accounts = temp/'accounts.txt'
        accounts.write_text(''.join(f'{i} {secrets.token_hex(32)}\n' for i in range(1, 11)))
        port = free_port()
        server = subprocess.Popen(
            [str(bin_dir/'geserver'), '--accounts', str(accounts), '--port', str(port), '--bots',
             '--rounds', '1', '--round-seconds', '20', '--buy-seconds', '1', '--exit-after-match',
             '--record', str(temp/'smoke')],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            time.sleep(1)
            play = subprocess.run(
                [str(bin_dir/'gefps'), '--connect', f'127.0.0.1:{port}', '--accounts', str(accounts),
                 '--account', '1', '--autoplay', '--size', '960x540', '--screenshot',
                 str(temp/'play.png'), '--screenshot-at', '4', '--timeout', '8'],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
            print(play.stdout[-1500:])
            if play.returncode != 0 or not (temp/'play.png').exists():
                raise RuntimeError(f'gefps play run failed ({play.returncode})')
            out, _ = server.communicate(timeout=120)
            print(out[-800:])
            if server.returncode != 0:
                raise RuntimeError(f'geserver failed ({server.returncode})')
        finally:
            if server.poll() is None:
                server.kill()
                server.wait()
        demo = temp/'smoke.0.gedemo'
        replay = subprocess.run(
            [str(bin_dir/'gefps'), '--demo', str(demo), '--size', '960x540', '--screenshot',
             str(temp/'demo.png'), '--screenshot-at', '3', '--timeout', '6'],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
        print(replay.stdout[-1500:])
        if replay.returncode != 0 or not (temp/'demo.png').exists():
            raise RuntimeError(f'gefps demo run failed ({replay.returncode})')
        # A hidden client stays connected: act minimized for longer than the
        # server's 15 s idle timeout, then check that the session survived.
        port = free_port()
        server = subprocess.Popen(
            [str(bin_dir/'geserver'), '--accounts', str(accounts), '--port', str(port), '--bots',
             '--rounds', '1', '--round-seconds', '60', '--buy-seconds', '1'],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            time.sleep(1)
            hidden = subprocess.run(
                [str(bin_dir/'gefps'), '--connect', f'127.0.0.1:{port}', '--accounts', str(accounts),
                 '--account', '2', '--autoplay', '--size', '640x360', '--suspend-for', '17',
                 '--timeout', '21'],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
            print(hidden.stdout[-1500:])
            if hidden.returncode != 0:
                raise RuntimeError(f'gefps lost its connection while hidden ({hidden.returncode})')
        finally:
            if server.poll() is None:
                server.kill()
                server.wait()
        for shot in ('play.png', 'demo.png'):
            w, h, colours = png_colours(temp/shot)
            print(f'{shot}: {w}x{h}, {colours} sampled colours')
            if colours < 40:
                raise RuntimeError(f'{shot} does not show a rendered scene ({colours} colours)')
    print('capstone client smoke OK')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as error:
        print(f'FAILED: {error}')
        sys.exit(1)
