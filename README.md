# Gongbox

Replacement firmware for the **M-VAVE FM-1**, which turns a 25-key MIDI
controller into an instrument that makes its own sound: eleven metallic voices,
a sequencer, two "hocket" players that answer what you play, a reverb, and 44
presets. No computer in the signal path — it plays out of its own headphone
socket.

**[Install it from the web page](https://gongbox.jack.glass)** — Chrome or Edge,
with the FM-1 plugged in. Nothing to download, nothing to type. The same page
puts M-VAVE's own firmware back.

It is **not an M-VAVE product**. M-VAVE did not make it and does not support it.
Installing it replaces the software in your unit, and you do that at your own
risk.

## Building it

You need Docker (the JieLi toolchain is Linux-only), a checkout of the AC79
SDK, and a Mac or Linux box.

```sh
./build.sh pool                 # pool/build/gongbox-pool.fwsc
GB_RELEASE=1.2 ./build.sh pool  # a release: pool/build/gongbox-1.2.fwsc
./build.sh pool --host          # the simulator, which needs no toolchain at all
sh tools/run_pool_tests.sh      # and its own tests, in that simulator
```

The simulator is the one to start with: it needs no Docker, no SDK and no FM-1,
it draws the real screens, and `tools/run_pool_tests.sh` runs the instrument's
own test scripts in it.

`tools/publish_site.py 1.2` builds the release, makes the site and can push it
to GitHub Pages. `firmware/README.md` in the project's own tree is the full
build note; `BUILDING.md` under `base/` covers the platform.

The JieLi SDK is **not** in this repository and never will be — see
`base/LICENSING.md`. Neither is M-VAVE's firmware: the install page links to
M-VAVE's own download.

## Where the code is

| | |
| --- | --- |
| `pool/` | Gongbox: the instrument, the UI, and the device side of the engine (`pool_dev.c`) |
| `ref/` | the engine itself: the voices, the sequencer, the hockets, the reverb. `build.sh` stages it into `pool/gen/ref/`, which is generated and not in this repository — **edit it here** |
| `pool/site/`, `pool/docs/` | the web page and the manual |
| `app/` | an earlier, larger version of the voice. Not what is released |
| `base/` | [fm1-base](https://github.com/charlesvestal/fm1-base) and [felucca-bsp](https://github.com/hugelton/felucca-bsp), vendored |
| `tools/` | Gongbox's own build, test and publish tools |

## Licences

**Gongbox's own code is GPL-3.0-only** (`LICENSE`) — `pool/`, `app/`, `tools/`
and `build.sh`, each file carrying its SPDX header.

**`base/` is MPL-2.0**, file by file (`base/LICENSE`, and `base/LICENSING.md`
for where every part of it came from). Twelve files under `base/` are changed or
added by this project and stay MPL-2.0, as that licence requires:

    base/bsp/chip/usb.c           base/include/plat.h
    base/bsp/tests/usb_host_test.c   base/tests/run_tests.sh
    base/device/main_fm1.c        base/tools/make_site.py
    base/device/plat_fm1.c        base/tools/manual_html.py
    base/host/plat_host.c         base/web/installer.html
    base/device/fm1_flash_ok.h    (added)
    base/tests/flash_ok_test.c    (added)

(That list is `git log` over `base/` since it was vendored, not a list kept by
hand: it said seven for as long as the three site tools had been changed, which
is the sort of thing a hand-kept list does.)

The fonts are **SIL OFL 1.1**, each with its licence beside it: Archivo
(`app/fonts/Archivo-OFL.txt`), Barlow Semi Condensed and Terminus
(`base/assets/fonts/`). `base/web/m-bootloader/` is **MIT**, by Julius
Vitkauskas.

`CREDITS.md` names the people this is built on.

## Who made it

Made by Jack Glass, with Claude (Anthropic).

M-VAVE and FM-1 are trademarks of their owners. Gongbox is not affiliated with
M-VAVE.
