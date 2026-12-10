#!/usr/bin/env python3
"""Build the Homebrew Menu Installer: the payload from menu (its tools/mkinstaller.py: the early hook, the kernel and
the Homebrew Menu, all from that checkout), then the app with devkitPro's wut in Docker (Dockerfile, the image DRXUtil
builds with) -> homebrew_menu_installer.wuhb

    python3 build.py                     (menu: $WUPMENU, else ../menu; it builds with ../libwup)

Needs Docker (on macOS: colima start). The image is x86-64: on Apple silicon it runs emulated, and the emulated
compiler crashes now and then: make is run again, it goes on where it stopped."""
import os, subprocess, sys

ROOT = os.path.dirname(os.path.abspath(__file__))
WUPMENU = os.environ.get('WUPMENU') or os.path.join(os.path.dirname(ROOT), 'menu')
IMAGE = 'wup-menu-installer-build'


def payload(out):
    """the payload from menu (tools/mkinstaller.py)"""
    tool = os.path.join(WUPMENU, 'tools', 'mkinstaller.py')
    if not os.path.isfile(tool): sys.exit('menu not found at %s (set WUPMENU)' % WUPMENU)
    subprocess.run([sys.executable, tool, out], check=True)


def menu_version():                                  # (the Homebrew Menu this installs: what its corner shows, #39)
    import re
    cfg = open(os.path.join(WUPMENU, 'app', 'app.cfg')).read()
    return re.search(r'MENU_VERSION="([^"]+)"', cfg).group(1)


def main():
    os.makedirs(os.path.join(ROOT, 'payload'), exist_ok=True)
    payload(os.path.join(ROOT, 'payload', 'payload.bin'))
    plat = ['--platform', 'linux/amd64']
    subprocess.run(['docker', 'build', '-q'] + plat + ['-t', IMAGE, ROOT], check=True, stdout=subprocess.DEVNULL)
    for attempt in range(4):
        if subprocess.run(['docker', 'run', '--rm'] + plat + ['-v', ROOT + ':/project', IMAGE, 'make', 'APP_VERSION=' + menu_version()]).returncode == 0: break
    else: sys.exit('the build failed')
    print(os.path.join(ROOT, 'homebrew_menu_installer.wuhb'))


if __name__ == '__main__':
    main()
