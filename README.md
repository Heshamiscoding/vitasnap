# VitaSnap

See your PS Vita screenshots, camera photos and videos on your phone or computer.
VitaSnap runs on the Vita and shows them as a web page over your own Wi-Fi.
No phone app, no cable, no account, and nothing goes through the internet.

<img src="docs/phone.png" alt="VitaSnap on a phone: the gallery, and one photo opened" width="600">

<img src="docs/computer.png" alt="VitaSnap on a computer" width="600">

## What you get
- A gallery sorted by date, with **All**, **Photos** and **Videos** tabs.
- Video previews with their length.
- A full view you can swipe through, with a **Save** button.
- On a computer: **← →** to move between photos, **Esc** to close.
- A QR code on the Vita screen, so your phone does not need the address typed.
- A PIN on every sign-in. The page can look, but never change or delete anything.

## You need
- A PS Vita with homebrew (HENkaku) and VitaShell.
- **Unsafe homebrew** turned on in HENkaku Settings (see [why](SECURITY.md#extended-permissions-unsafe-app)).
- The Vita and your phone or computer on the same home Wi-Fi.

## Install
1. Copy `vitasnap.vpk` to the Vita, for example with VitaShell's FTP or USB mode.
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
`third_party/debugScreen` comes from the VitaSDK samples. VitaSnap is released
under the GPL-3.0 licence (see [LICENSE](LICENSE)).
