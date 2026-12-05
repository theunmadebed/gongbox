# Credits

Made by Jack Glass, with Claude (Anthropic).

Gongbox is a small thing standing on a lot of other people's work.

**[Leo Kuroshita](https://github.com/kurogedelic) / [Hügelton Instruments](https://hugelton.com)**
— [Felucca](https://github.com/hugelton/Felucca) and
[felucca-bsp](https://github.com/hugelton/felucca-bsp): the chip layer that
makes an FM-1 programmable at all, and his permission to use the Felucca code
he owns under MPL-2.0.

**[Charles Vestal](https://github.com/charlesvestal)** —
[fm1-base](https://github.com/charlesvestal/fm1-base): the platform Gongbox is
an app on, and the browser installer this project's page uses unchanged. Also
fm1-ctl, fm1-fomni, fm1-x0x and fm1-reader, which fm1-base came out of.

**[Chris Farrell](https://github.com/seajaysec)** —
[fm-static](https://github.com/seajaysec/fm-static): the firmware-update code
in `base/web/fm1ota.js` and `base/web/fm1pkg.js`, and his permission to use it
under MPL-2.0.

**[Julius Vitkauskas](https://github.com/jvitkauskas)** —
[m-bootloader](https://github.com/jvitkauskas/m-bootloader) (MIT), which the
install page offers after the firmware.

**[Henri David](https://github.com/w0ts)** —
[Optimist](https://github.com/w0ts/optimist), the Bluetooth stack in `base/bt/`.
Gongbox builds with the radio switched off, so none of it is in the released
image, but it is in this repository and it is his.

**[profikid](https://github.com/profikid)** — fm1-base PR #35, which taught the
platform about the UC25HQ80 flash part that newer FM-1s carry. Without it, those
units would take Gongbox and then refuse every update afterwards.

**The Barlow Project Authors**, and **Dimitar Toshkov Zhekov** (Terminus) —
the faces in `base/assets/fonts/`, SIL OFL 1.1. **Omnibus-Type** — Archivo,
which Gongbox draws with.

M-VAVE made the FM-1, which is a nice piece of hardware sold cheaply, and none
of this would exist without it. They did not ask for any of this and are not
responsible for it.
