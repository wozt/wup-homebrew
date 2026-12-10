#!/usr/bin/env python3
"""The Streamer (../stream) built and put into the menu: build/stream/stream.wup, and stream_app.S, which holds it
(menu/app.cfg's prebuild; the menu starts it with libwup's wup_exec_mem)."""
import os, sys, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import paths
sys.path.insert(0, os.path.join(paths.LIBWUP, 'tools'))
import wupbuild, wupack
out = os.path.join(paths.WUPMENU, 'build', 'stream'); os.makedirs(out, exist_ok=True)
data = wupack.pack(*wupbuild.build_app(os.path.join(paths.WUPMENU, 'stream')))
wup, s = os.path.join(out, 'stream.wup'), os.path.join(out, 'stream_app.S')
open(wup, 'wb').write(data)
text = '''/* tools/mkstream.py made it: the Streamer, %d bytes, CRC %08x */
    .section .rodata.stream_wup, "a"
    .global stream_wup, stream_wup_size
    .balign 4
stream_wup:
    .incbin "%s"
    .balign 4
stream_wup_size:
    .word %d
''' % (len(data), zlib.crc32(data), wup.replace('\\', '/'), len(data))
if not os.path.exists(s) or open(s).read() != text: open(s, 'w').write(text)
