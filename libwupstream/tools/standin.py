#!/usr/bin/env python3
"""A stand-in GamePad for testing libwupstream without one: announces itself to this computer, answers as menu/stream/main.c does
(protocol 3), and says what came. tools/standin.py [seconds] [--lose N: ignore the first N infrared requests]"""
import socket, struct, sys, time
secs = float(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1][0] != '-' else 10
lose = int(sys.argv[sys.argv.index('--lose') + 1]) if '--lose' in sys.argv else 0
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 50000)); s.settimeout(0.002)
peer, t0, beacon, inp, seq = None, time.time(), 0, 0, 0
n = dict(hello=0, frames=0, bad=0, sound=0, old=0, ir=0); fr = {}; hello = None; ir_done = {}; ended = 0
while time.time() - t0 < secs and not ended:
    t = time.time()
    if not peer and t - beacon > 0.3: s.sendto(b'B\2\0\0MLDS', ('127.0.0.1', 50001)); s.sendto(b'B\3\0\0', ('127.0.0.1', 50001)); beacon = t
    if peer and t - inp > 0.008:
        r = bytearray(128); struct.pack_into('<H', r, 0, seq & 0xffff); seq += 1
        for i in range(4): struct.pack_into('<H', r, 6 + 2 * i, 0x800)
        s.sendto(bytes([ord('I'), 0]) + struct.pack('<H', int((t % 0.0166833) * 997300)) + b'\3\0\0\0' + bytes(r), peer); inp = t
    try: d, a = s.recvfrom(2048)
    except socket.timeout: continue
    if d[:1] == b'H':
        if len(d) < 32 or d[1] != 3: n['old'] += 1; continue
        n['hello'] += 1; hello = (d[2], d[3], d[4], d[8:32].rstrip(b'\0').decode()); peer = peer or a
    if a != peer: continue
    if d[:1] == b'V':
        f, off, total = struct.unpack_from('<III', d, 4); got = fr.setdefault(f, set()); got.add(off)
        if len(d) - 16 not in (1400, total - off): n['bad'] += 1
        if len(got) == (total + 1399) // 1400: n['frames'] += 1
    elif d[:1] == b'A': n['sound'] += 1
    elif d[:1] == b'X':
        n['ir'] += 1
        if n['ir'] <= lose: continue
        arg, c = struct.unpack_from('<IH', d, 4); us = struct.unpack_from('<%dI' % c, d, 12)
        if d[1] not in ir_done: ir_done[d[1]] = (d[2], arg, us); print('infrared', d[2], arg, us)
        back = us if d[2] == 1 else (9000, 4500, 560)
        s.sendto(b'Y' + d[1:3] + b'\0' + struct.pack('<iHH', 0 if d[2] == 1 else 3, 0 if d[2] == 1 else 3, 0) + (b'' if d[2] == 1 else struct.pack('<3I', *back)), peer)
    elif d[:1] == b'Q': ended = 1
print('hello (flags, light, led, name):', hello, n, 'ended by the program' if ended else '')
