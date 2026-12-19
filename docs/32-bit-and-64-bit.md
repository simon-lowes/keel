# 32-bit and 64-bit

Keel comes in 64-bit and 32-bit versions on Windows and Linux, so it runs in
older hosts and on 32-bit installs as well as current ones. Every feature is in
both. Sessions open in either: a mix saved in a 32-bit host sounds the same in
a 64-bit one, on any operating system.

## Which download

| System | Download | What's in it |
|---|---|---|
| macOS 11 or later | `Keel-macOS.tar.gz` or `.dmg` installer | VST3, AU, CLAP and app, each universal (Apple Silicon and Intel) |
| Windows 10 or 11, 32 or 64-bit | `Keel-Windows` or `-Windows-Setup.exe` installer | One VST3 holding both versions, a CLAP for each, and both apps |
| Linux, 64-bit | `Keel-Linux-x64.tar.gz` | VST3, CLAP and app |
| Linux, 32-bit | `Keel-Linux-i686.tar.gz` | VST3, CLAP and app |

Unpack a `.tar.gz` by double-clicking it on macOS, or with `tar xzf` on Linux;
it keeps the app runnable.

On Windows, the installer puts both versions in place on 64-bit Windows and the
32-bit version on 32-bit Windows. If you install manually from `Keel-Windows`:

- 64-bit hosts: copy `Keel.vst3` to `C:\Program Files\Common Files\VST3` and
  `CLAP\64-bit\Keel.clap` to `C:\Program Files\Common Files\CLAP`.
- 32-bit hosts: copy `Keel.vst3` (without `Contents\x86_64-win`) to
  `C:\Program Files (x86)\Common Files\VST3`, and `CLAP\32-bit\Keel.clap` to
  `C:\Program Files (x86)\Common Files\CLAP`.

The bottom-right build label says **32-bit** when the 32-bit version is loaded.
Please say which one you used when you report a bug.

## What you need

- A processor with SSE2: any x86 processor from the last twenty years
  (Pentium 4, Athlon 64 or later).
- On Linux: Ubuntu 22.04, Debian 12, Fedora 36, Mint 21 or anything newer
  (glibc 2.35 or later).
- Windows 10 or 11 (32-bit or 64-bit).
- A host that loads VST3, AU or CLAP plug-ins.

## What 32-bit does not include

- **No 32-bit Mac version.** macOS has not run 32-bit software since
  Catalina (2019). The universal Mac build covers every Mac running macOS 11 or
  later.
- **No AAX (Pro Tools) in 32-bit.** Pro Tools has been 64-bit only since
  version 11.
- **No VST2.** Steinberg stopped licensing VST2 in 2018, so no new plug-in can
  offer it. Check that your host loads VST3 or CLAP.

## Bridging

Use the version that matches your host whenever possible — it is faster and
simpler than a bridge. Bridge only when needed, for example to open an older
32-bit session inside a 64-bit host. Keel stores all settings inside the host
session with no shared external state, so bridged and native instances behave
identically.
