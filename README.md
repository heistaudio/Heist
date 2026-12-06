# Heist

Heist is a drum sampler and step sequencer. You load sounds onto pads, program a beat,
and shape it with mixers, effects and modulation. It runs inside your DAW as a VST3 or
CLAP instrument on Windows and Linux.

I built it for my own beats and kept adding to it until it did everything I needed, so
now I share it. Download it from Buy Me a Coffee, or build it from the full source code here.

## What it does

- **8 engines in one plug-in** — eight kits, 64 pads each, running at once
- **Slice a loop** — it finds the hits and sorts kicks, snares and hats onto pads, pattern included
- **Generate** — a beat in the genre you pick, roll the dice until you like it
- **Sequence it** — 24 patterns per engine, scenes to trigger live, a song to arrange
- **Mix it** — mixers, sends, 47 effects, modulation, per-pad outputs to your DAW
- **Export it** — song, patterns, stems or one-shots, straight to WAV
- **Your packs, sorted** — Heist listens to your samples and groups them by type

## Download

Grab the ready-to-use build from **[buymeacoffee.com/heistaudio](https://buymeacoffee.com/heistaudio)**.
64-bit, Windows and Linux.

## Install

Unzip, then copy the files for your system. If your DAW is open, restart it or rescan
your plug-ins.

**Windows**

| File | Goes in |
|---|---|
| `Windows\Heist.vst3` | `C:\Program Files\Common Files\VST3\` |
| `Windows\Heist.clap` | `C:\Program Files\Common Files\CLAP\` |

**Linux**

| File | Goes in |
|---|---|
| `Linux/Heist.vst3` | `~/.vst3/` |
| `Linux/Heist.clap` | `~/.clap/` |

For everyone on the machine instead of just you, use `/usr/lib/vst3/` and `/usr/lib/clap/`.

Your presets, kits and engines are saved in `Documents/Heist`.

## Build it yourself

```
bash build_linux.sh                          # Linux: clang and X11
WINE_DIR=/path/to/wine bash build_win.sh     # Windows: cross-compiled with clang + lld and Wine's Windows headers
```

The plug-ins land in `build/lin` and `build/win`.

## License

Heist is free software under the GNU General Public License v3 — see [LICENSE](LICENSE).
Use it, change it, share it. Anything you release built on it has to stay free the same way.

The code in `third_party/` isn't mine: the CLAP headers (MIT) and Steinberg's VST3 C API
header (BSD). The fonts are LGPL 2.1+ — see [FONT_LICENSE.txt](FONT_LICENSE.txt).

[CHANGELOG.txt](CHANGELOG.txt) has what changed in each version.
