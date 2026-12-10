#!/usr/bin/env python3
"""libwupstream's two files into a program's repository, as they are here: tools/vendor.py FOLDER ... (--check: only say
whether they are the same). The programs keep copies so that they build on their own; this folder is the source."""
import os, shutil, sys
HOST = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
check, bad = '--check' in sys.argv, 0
for d in [a for a in sys.argv[1:] if a[:2] != '--']:
    for f in ('wupstream.c', 'wupstream.h'):
        a, b = os.path.join(HOST, f), os.path.join(d, f)
        same = os.path.exists(b) and open(a, 'rb').read() == open(b, 'rb').read()
        if not same and not check: shutil.copyfile(a, b)
        bad += check and not same
        print('same' if same else 'DIFFERENT' if check else 'copied', b)
sys.exit(bool(bad))
