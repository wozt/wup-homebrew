#!/usr/bin/env python3
"""The time zone table for the menu's automatic time zone (menu/tzdb.c), from this computer's tz database:

    python3 tools/mktzdb.py [/usr/share/zoneinfo]

Every zone in zone.tab and zone1970.tab, and the backward links with a region (Asia/Calcutta...), by its IANA name,
with its POSIX TZ rule: the last line of its TZif file, the rule the C library applies from now on. The service the
menu asks (clock.c) answers with an IANA name; the pad has no tz database of its own. Run it again for a newer tzdata
(it names its version in the file)."""
import os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), 'app', 'tzdb.c')
Z = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/zoneinfo'


def rule(name):
    data = open(os.path.join(Z, name), 'rb').read()
    assert data[:4] == b'TZif' and data[4:5] >= b'2', name           # (v2+: the footer holds the rule)
    return data.rstrip(b'\n').rsplit(b'\n', 1)[1].decode()


names, target_of = set(), {}
for tab in ('zone.tab', 'zone1970.tab'):
    for line in open(os.path.join(Z, tab)):
        if not line.startswith('#'): names.add(line.split('\t')[2].strip())
version = '?'
for line in open(os.path.join(Z, 'tzdata.zi')):
    if line.startswith('# version'): version = line.split()[2]
    if line.startswith('L '):
        _, target, link = line.split()
        if '/' in link and not link.startswith(('Etc/', 'SystemV/', 'US/')) and target in names: target_of[link] = target
zones = sorted((n, rule(target_of.get(n, n))) for n in names | set(target_of))   # (a link: its zone's rule; some systems
                                                                                  #  install no file for it)
rules = sorted({r for _, r in zones})
assert max(len(r) for r in rules) < 48                                # (libwup keeps a zone in 48 bytes: time.c, handoff.h)
idx = {r: i for i, r in enumerate(rules)}

out = ['/* The tz database (%s) as the menu needs it: an IANA zone name -> its POSIX TZ rule. tools/mktzdb.py made it. */' % version,
       '#include <string.h>', '#include "menu.h"', '',
       'static const char *const rules[%d] = {' % len(rules)]
out += ['    "%s",' % r for r in rules]
out += ['};', 'static const struct { const char *name; unsigned char rule; } zones[%d] = {' % len(zones)]
out += ['    { "%s", %d },' % (n, idx[r]) for n, r in zones]
out += ['};', '',
        'const char *tzdb_rule(const char *name) {             /* -> the rule, or NULL: not a zone we know */',
        '    int lo = 0, hi = (int)(sizeof zones / sizeof zones[0]) - 1;',
        '    while (lo <= hi) {                                  /* (the names are sorted) */',
        '        int m = (lo + hi) / 2, c = strcmp(name, zones[m].name);',
        '        if (!c) return rules[zones[m].rule];',
        '        if (c < 0) hi = m - 1; else lo = m + 1;',
        '    }',
        '    return 0;',
        '}']
open(OUT, 'w').write('\n'.join(out) + '\n')
print('%s: tzdata %s, %d zones, %d rules' % (os.path.relpath(OUT), version, len(zones), len(rules)))
