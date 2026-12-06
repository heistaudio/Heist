# Heist

Heist is a drum sampler and step sequencer. You load sounds onto pads, program a beat,
and shape it with mixers, effects and modulation. It runs inside your DAW as a VST3 or
CLAP instrument on Windows and Linux.

I built it for my own beats and kept adding to it until it did everything I needed, so
now I share it. Download the ready-to-use build below, or build it from the full source code here.

## What it does

- **8 engines in one plug-in** — eight kits, 64 pads each, running at once
- **Slice a loop** — it finds the hits and sorts kicks, snares and hats onto pads, pattern included
- **Generate** — a beat in the genre you pick, roll the dice until you like it
- **Sequence it** — 24 patterns per engine, scenes to trigger live, a song to arrange
- **Mix it** — mixers, sends, 47 effects, modulation, per-pad outputs to your DAW
- **Export it** — song, patterns, stems or one-shots, straight to WAV
- **Your packs, sorted** — Heist listens to your samples and groups them by type

## Download

Grab the ready-to-use build from the **[latest release](https://github.com/heistaudio/Heist/releases/latest)**.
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

## First run — point Heist at your samples

The dice and Generate pick sounds from your Library, which starts empty. Point Heist at your
sample folders once:

1. Open the **Browser** tab on the left and find a folder of samples.
2. Right-click the folder, choose **Add this folder to the Library...**, then confirm with
   **Add … to the Library**.
3. Heist scans it and sorts what it finds by type — kick, snare, hat and so on. The count
   climbs as it goes; a big pack takes a minute.

Add as many folders as you like. Click **Library** in the tree on the left to browse
everything it found, or filter it by type.

Once the Library has sounds:

- **Dice** — rolls fresh sounds onto the pads. Open one pack under **Library** first to keep
  the roll inside that pack.
- **Generate** — builds a beat in the genre you pick. Its **Sounds** option draws from the
  Library; **Patterns** and **Swing** work without it.

A pad with a closed lock keeps its sound when you roll.

## Export

**File > Export audio...** writes WAV files. Pick what to render under **Source**:

- **All Engine Patterns** — every engine's current pattern together
- **Current Engine Pattern** — the pattern you are looking at
- **Song** — the whole arrangement
- **One-shots (pads)** — one file per pad with a sound, named after the pad

Then pick how it is written under **Files**:

- **Stereo Mixdown** — one file, everything mixed, exactly what you hear
- **Single Output** — one file holding only what you routed to the output you pick
- **All assigned outputs (multiple files)** — one file per output in use, named " - Master",
  " - Out 2" and so on. Outputs nothing plays through are skipped.

**For stems**, set each pad's **Out** in the PAD MIXER to its own sub-output, then export
with "All assigned outputs". Every file is the same length, so they line up in your DAW.

**Normalization mode** decides what happens when the mix clips. "Prompt if clipping
detected" asks you; the other two normalize for you. **Loop** renders two passes so the
tail of the last hit carries over, and **AutoCrop** trims the silence off the end.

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
