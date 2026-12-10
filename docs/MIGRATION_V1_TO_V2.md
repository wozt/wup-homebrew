# Migrating from the v1 fork (`feature/netfs`) to `feature/netfs-v2`

Our v1 fork ran on Nintendo's firmware through a loader; v2 is Raven's standalone
kernel (`kernel/`) with its own drivers and the WUPK ABI. **A `.wup` built for
v1 does not run on v2 and vice versa** — every app must be rebuilt from source.

## What changes on the pad

| | v1 (`feature/netfs`) | v2 (`feature/netfs-v2`) |
|---|---|---|
| Boot path | hook at `LVC_ + 0x63a0e` → loader at `0x10000` | early hook at `LVC_ + 0x40` + patches at `0x50408`/`0x50c9c` → kernel |
| Kernel/menu slots | menu header `0x30000`, image `0x31000-0x8FFFF` | kernel `0xB2000`/`0xB3000`, menu `0x10000`/`0x11000`, settings `0xB0000`/`0xB1000` |
| Memory model | firmware context, `WUP_BIGMEM` blob after the menu | flat ~1.8 MB app block; `WUP_STAGE` = screen-1 framebuffer |
| Runtime | firmware services | `kernel/` resident: scheduler, Wi-Fi, flash, camera, video decode |
| Apps | `.wup` v1 ABI | `.wup` v2 ABI (rebuild required) |

The v2 installer **restores Nintendo's instruction at `LVC_ + 0x63a0e`**
(`menu/docs/architecture.md`), so the v1 hook is undone automatically.
The old v1 menu image at `0x30000-0x8FFFF` is simply left unused — harmless,
about 380 KiB of flash wasted; erase it only if you want the space back.

## What survives

- **littlefs is the same.** Both versions keep it in the unused Lang1/Lang2
  message-screen copy (`libwup/src/fs.c`). `/apps`, app data folders and
  `/config/*` — including `/config/netfs` (Network Storage settings),
  `/config/clock`, `/config/sharing` — are read by the same paths in v2.
  Your share configuration and installed-app data carry over.
- **Stock boot is preserved.** With A released (or Autoboot off) and a whole
  kernel + menu in flash, the early hook starts stock untouched.

## What does NOT survive

- **v1 `.wup` binaries.** Rebuild every app against v2 libwup. From this
  ecosystem: `netfs_browse`, `flash_backup` (in `libwup/examples/`), and
  `wup-stream` (builds unchanged — verified). WUP Boy is archived upstream;
  its v2 port is a separate project.
- **Wi-Fi may need re-joining.** v2's kernel owns the radio and keeps its own
  join state; re-enter the network in Settings if it does not come back.
- **v1's loader/bigmem machinery** (`big.c`, `WUPB` blob, `menu_slot.c` slot
  writes) does not exist in v2 — do not copy those files back.

## Procedure

1. **Back up first** (strongly recommended before any flash change):
   ```sh
   cd wup-menu
   python3 tools/flash/gamepad_flash.py backup        # full dump, 4-byte addressing
   ```
   Copy the backup folder somewhere safe.

2. **Uninstall v1** (Raven's recommendation): power off, hold **A** and power
   on to boot stock, then either leave it stock or go straight to step 3 —
   the v2 install undoes the v1 hook itself. If you want a clean pad first,
   restore the backup with `gamepad_flash.py restore <backup>`.

3. **Install the fork** — pick one:
   - **Wi-Fi** (pad already running a v2 menu with Developer Mode on):
     ```sh
     make -C ../kernel
     python3 ../libwup/tools/wupbuild.py menu
     WUP_PORT=tcp:<pad-ip> python3 tools/install.py
     ```
   - **UART** (from stock or v1): `python3 tools/flash/gamepad_flash.py install-cfw`
   - **Wii U installer**: `cd menu && python3 tools/mkinstaller.py ../installer/payload/payload.bin`
     then `cd ../wup-menu-installer && make DEVKITPRO=$PWD/../devkitpro` → `.wuhb`.

4. **First boot**: power off, hold **A**, power on → Homebrew Menu. Check
   Settings > Network > Network Storage: the share settings should still be
   there (`/config/netfs` survived). Re-join Wi-Fi if needed, then run the
   share's "Test" row.

5. **Reinstall apps**: `/apps` survived, but any v1-built `.wup` inside will
   fail to launch — replace them with v2 builds (App Store, Netloader, or
   `wupbuild.py`).

## Updating the fork later

Software Update on the pad checks **this fork's** GitHub Releases
(`wozt/wup-homebrew-with-netfs`, `menu/common/release.h`), never Raven's — an
upstream release would flash a menu without Network Storage. Fork releases
are tagged `v2.0.1-netfs.N` and ship `wup-homebrew-update.zip` built by
`python3 menu/tools/mkrelease.py`.

## Upstream v2.3.2 merge (integration branch `integration/raven-v2.3.2`)

Fork version: **2.3.2-netfs.1**. Upstream changes integrated: NFC reader
(`wupk` v6, `libwup/src/nfc.c`, `libwup/examples/nfc`), HOME-button LED
(`wup_home_led`, `wupk` v7), LCD improvements, WUPK ABI **v8**, Wi-Fi ioctl
GET responses up to 8 KB, scan fallback by channel groups, Wi-Fi emulator
improvements, littlefs readiness checks (`wup_fs_ok()`), flash migration
for filesystems misplaced by ≤2.2.0 (EEPROM selector fix 0x1256→0x1356;
`copy_tree` preserves every file, fork config included), HTTPS/LVGL/
installer improvements, app handoff update flags (`WUP_HO_UPD_*`).

NetFS-specific decisions:

- **WUPK ABI**: upstream's v6 (NFC) and v7 (HOME LED) kept as-is;
  the fork's `wifi_country` moved to **version 8**, appended last — the
  table only grows at its end, so apps built against ≤v7 kernels (e.g.
  existing WUP ThinClient binaries using video/input/audio, all ≤v5)
  remain compatible. `wifi_hw.c` checks `version >= 8`.
- **`sys.c`**: upstream's `wup_fs_ok()` readiness checks apply to littlefs
  ops only; `/net` paths dispatch before the check so NetFS never waits
  for the flash.
- **`wupbuild.py` LIB**: both `nfc.c` (upstream) and `netfs.c` (fork).
- Flash migration copies the whole littlefs tree — `/config/netfs` and
  menu settings survive a misplaced-filesystem move.

## Upstream v2.3.4 merge (integration branch `integration/raven-v2.3.4`)

Fork version: **2.3.4-netfs.1**. Upstream changes integrated: LVGL
performance work (app icons made once via `wup_icon_rounded` and cached
by path instead of re-decoded on every home rebuild; smoother lists and
spinners), littlefs `LFS_THREADSAFE`, HTTPS breakage logging, alert
OK-click fix, no low-battery alert while an app runs, chime, blue "U"
icon, installer updates. WUPK ABI unchanged (still v8 — upstream added
no new table entries past v7).

NetFS-specific decisions:

- **`ui.c` home screen**: upstream's `const void *icon[]` + `icon_of[]`
  path-keyed cache adopted for local apps; the same scheme extended to
  network apps (`nicon[]`/`nicon_of[]`, keyed by the `/.nic_<slug>`
  icon path). Icons are now decoded once per app — this also fixes the
  menu lag seen while the Network Storage section loaded its icons on
  every rebuild. A missing network icon is probed once per listing, not
  retried every repaint; a landed probe invalidates its slot.
- **`alert.c`**: took upstream's key-leak fix verbatim (equivalent to
  the fork's earlier one).
- All other NetFS-v2 features unchanged: `/net` dispatch, network
  storage settings/browser, remote app launch/staging/deletion, NetFS
  cleanup before lwIP shutdown, Wi-Fi country (WUPK v8), fork release
  URLs.

## Upstream v2.10.1 merge (integration branch `integration/raven-v2.10.1`)

Fork version: **2.10.1-netfs.1**. Upstream restructured the tree
(`wup-menu/` → `menu/` with `app/`, `boot/`, `stream/`, `tools/`;
`wup-emu/` → `emulator/`; `wup-menu-installer/` → `installer/`), added
the integrated Streamer (`menu/stream/` + `libwupstream/`), IR/IrDA and
the sensor bar, native Wi-Fi region selection, TV remote, Storage
screen, brightness levels, timezone and many Wi-Fi fixes. WUPK ABI is
now **v9**.

NetFS-specific decisions:

- **WUPK ABI v9 adopted as upstream defines it.** The fork's v8
  `wifi_country` is gone: upstream's v8 is sensor bar + IR, v9 is
  `wifi_country`. The menu now uses upstream's Region setting
  (Automatic/Europe/US → `wifi_country()`); the old DE/US country row
  is replaced by upstream's Region screen. Old configs keep working
  (the `wifi_region` bits lived in config padding; `country` still
  records the resolved domain).
- **`wup_exec_staged` kept alongside upstream `wup_exec_mem`**: NetFS
  apps are streamed straight into WUP_HANDOFF_STAGE; upstream's
  Streamer execs from memory. Both coexist in `libwup/src/wup.c`.
- **Manage kept next to upstream Storage**: the home screen's Manage
  (L) opens per-app info with Send to Network Storage and Delete,
  plus the network apps' info/remote delete. Upstream's Storage
  screen (Settings) is untouched. `-` is upstream's Stream.
- **libwup `LIB`**: `ir.c` (upstream) and `netfs.c` (fork) both in.
- Fork files moved with the tree: `menu/app/netshare.c/.h`,
  `tools/netfs-server/`, `menu/apps/diag_*` kept under `menu/apps/`.
- `RELEASES_URL` stays the fork's (`wozt/wup-homebrew-with-netfs`).
