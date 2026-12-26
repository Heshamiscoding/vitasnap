# VitaSnap security notes

VitaSnap shows your Vita's screenshots, camera photos and videos on a web page,
for devices on the same Wi-Fi. This file says what it protects and what it does not.

## What it does to protect you
- **Never goes online.** It only answers requests. It never connects out, so it
  cannot send your address or files anywhere. (Check: the code has no connect call.)
- **Home network only.** A device whose address is not on the Vita's own Wi-Fi
  network is hung up on without an answer.
- **PIN.** A random 6-digit PIN is shown on the Vita screen. Without it you only
  see the PIN page. The PIN works once, then a new one is made.
- **Saved previews.** Small grid pictures (for videos, one frame read with the Vita's own video player) and
  lighter viewing copies are saved in `ux0:data/vitasnap/thumbs`, so each is made only once. They are pictures
  of your content: other homebrew on the Vita can read them, as it can read the originals. A preview is removed
  the next time VitaSnap opens after you delete its photo or video. You can delete the folder at any time.
  Pictures are decoded with libpng and libjpeg-turbo, with size limits; a damaged
  picture is skipped instead of crashing the app.
- **QR code.** The code on the Vita screen holds only the address, so scanning it opens the
  sign-in page and you still type the PIN. Blur the PIN and address in photos and videos.
- **Guessing is stopped.** 5 wrong tries lock the page for 60 seconds, then twice as long
  each time, up to 16 minutes. After 10 wrong tries the PIN changes. TRIANGLE on the Vita
  clears the lock.
- **Only its own address.** A request must be addressed to the Vita's address. This stops a
  website from reaching it under another name through your browser (DNS rebinding).
- **Network change.** If the Vita gets a different address, everyone is signed out.
- **Slow or oversized requests** are dropped after a few seconds, or at 3 KB.
- **Signed-in phones.** After the PIN, the phone gets a random 128-bit key in a
  cookie (HttpOnly, SameSite=Strict). TRIANGLE on the Vita signs everyone out. Sign out on the
  phone ends that phone only, and quitting the app forgets all of them.
- **Read-only.** Only GET requests are answered. Nothing can be changed or deleted from the web page.
  The app writes only its own saved previews, never your photos or videos.
- **No file paths from the browser.** The app lists the files itself and the browser
  asks for "file number 3". It cannot ask for any other file.
- **Only pictures and videos** (png, jpg, mp4) from `ux0:picture`.
- **No log is kept.** The saved previews are the only files the app writes.
- Safe web headers on every answer (no caching, no sniffing, no framing, strict content rules).
- **Two tiny scripts**: one runs the gallery (hides the top bar while
  you scroll and animates the photo view), one runs the sign-in page (loading dots, and the
  lens waking up or going to sleep).
  The browser is told to run exactly those two texts and no other script.

## Extended permissions ("unsafe" app)
A normal Vita app only sees a private copy of the picture folders. To show your real
screenshots and camera files, VitaSnap is built as an "unsafe" app (extended permissions),
like VitaShell. That means it could technically read more of the Vita. The code only lists and
serves png, jpg and mp4 files from `ux0:/picture`, by number, and never takes a path from the
browser. You can read all of it in `src/main.c`.

## What it does not protect against
- **No encryption (HTTP, not HTTPS).** Someone already on your Wi-Fi who can watch
  traffic could see the PIN or pictures as they pass. A WPA2/WPA3 home Wi-Fi password
  protects against outsiders. Do not use it on public or shared Wi-Fi.
- Someone on your Wi-Fi can be a nuisance: by typing wrong PINs, or through a web page you
  visit that does it for them, they can keep the sign-in page locked or busy. They cannot get in
  this way. TRIANGLE clears a lock.
- Other homebrew on the Vita has its own rules. VitaShell's FTP server, for example, has no
  password: close it when you are done.
- While the app is open, someone on your Wi-Fi who learns the PIN can sign in.
  Close the app when you are done (CIRCLE).
- It runs on a hacked (HENkaku) Vita. VitaSnap does not change that.

## Reporting a problem
Open a private security note on the GitHub repository.
