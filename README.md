<div align="center">

<img src="docs/logo.svg" alt="VitaSnap logo" width="96">

# VitaSnap

**Your PS Vita photos and videos, on your phone or computer. Over your own Wi-Fi.**

No phone app, no cable, no account, and nothing goes through the internet.

### [⬇ Download for PS Vita](../../releases/latest/download/vitasnap.vpk)

[Watch the demo](#watch-it-work) · [Install](#install) · [Security](SECURITY.md)

</div>

## Watch it work

<div align="center">

<a href="../../releases/latest/download/VitaSnap-demo.mp4"><img src="docs/video.png" alt="Play the 47-second demo video" width="760"></a>

<sub>47 seconds, with sound</sub>

</div>

## Screenshots

<div align="center">

<img src="docs/phone.png" alt="VitaSnap on a phone: the gallery, and one photo opened" width="480">

<img src="docs/computer.png" alt="VitaSnap on a computer" width="760">

</div>

## What you get
- A gallery sorted by date, with **All**, **Photos** and **Videos** tabs.
- Video previews with their length.
- A full view you can swipe through, double-tap to zoom, with a **Save** button.
- On a computer: **← →** to move between photos, **Esc** to close.
- A QR code on the Vita screen, so your phone does not need the address typed.
- A PIN on every sign-in. The page can look, but never change or delete anything.

## You need
- A PS Vita with homebrew (HENkaku) and VitaShell.
- **Unsafe homebrew** turned on in HENkaku Settings (see [why](SECURITY.md#extended-permissions-unsafe-app)).
- The Vita and your phone or computer on the same home Wi-Fi.

## Install
1. [Download `vitasnap.vpk`](../../releases/latest/download/vitasnap.vpk) and copy it to the Vita, for example with VitaShell's FTP or USB mode.
2. In VitaShell, open the file and install it.

## Use
1. Open VitaSnap on the Vita.
2. Scan the QR code with your phone, or type the address shown into a browser.
3. Type the PIN shown on the Vita.

On the Vita, **TRIANGLE** signs everyone out and **CIRCLE** closes the app.

## Good to know
- The Vita does not go into standby while VitaSnap is open. The screen can still dim.
  Close the app when you are done, to save battery.
- It reads `ux0:picture` only. With more than 400 files, the newest 400 are shown.
- The first time, it makes a small preview of every file, which takes a little while.
- The connection is not encrypted (HTTP). Use it on your home Wi-Fi only, not on
  public or shared networks. See [SECURITY.md](SECURITY.md).

## Build it yourself
You need [VitaSDK](https://vitasdk.org) with its `libpng`, `zlib` and `libjpeg-turbo` packages.

```bash
cmake -S . -B build -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build build
```

The result is `build/vitasnap.vpk`.

## Credits and licence
VitaSnap is released under the GPL-3.0 licence (see [LICENSE](LICENSE)).

The photos and the demo video are mine, please don't reuse them.

The on-screen text code in `third_party/` comes from the
[VitaSDK samples](https://github.com/vitasdk/samples) (CC0), and its font from
PSPSDK (BSD). This software is based in part on the work of the Independent JPEG
Group. Full notices are in [third_party/NOTICES.md](third_party/NOTICES.md).
