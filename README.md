# Heist

Heist is a drum sampler and step sequencer. You load sounds onto pads, program a beat,
and shape it with mixers, effects and modulation. It runs inside your DAW as a VST3 or
CLAP instrument on Windows and Linux. It's free.

I built it for my own beats and kept adding to it until it did everything I needed, so
now I share it.

## What it does

**Eight engines in one plug-in.** Each one is a full kit with 64 pads and its own patterns,
mixer and effects. Think of them as eight drum machines you can run at once, each on its
own DAW track if you want.

**Chop a loop and play it.** Drop a break or a melody loop on the slicer and it finds the
hits. With Classify on, it works out what each hit is and puts the kicks, snares, hats and
percussion on their own pads, with the pattern already programmed. REX files work too.

**Make a beat without starting from a blank grid.** Generate writes a pattern in a genre
you pick. The dice rolls a new one, or just one track of it. Keep what you like, roll the
rest again.

**Patterns, scenes and a song.** 24 patterns per engine. Patterns go into scenes you can
trigger live, and scenes go into a song. Swing templates move the timing, and you can pull
the groove out of a loop you like and use it on your own patterns.

**Mix and process.** A mixer per pad, per layer and per engine, with sends, 47 effects and
TransMod for modulation. Route any pad to its own output in your DAW.

**Export what you make.** Song, pattern, stems or one-shots of every pad, straight to WAV.

**Your samples, sorted.** Point Heist at your packs and it listens to each sound and sorts
them by type, so you can browse kicks or snares across every pack at once.

## Download

Grab the ready-to-use build from **[payhip.com/heistaudio](https://payhip.com/heistaudio)**.
Free, 64-bit, Windows and Linux.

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
bash build_linux.sh    # Linux: clang and X11
bash build_win.sh      # Windows: cross-compiled
```

## Licence

Heist is free software under the GNU General Public License v3 — see [LICENSE](LICENSE).
Use it, change it, share it. Anything you release built on it has to stay free the same way.

The code in `third_party/` isn't mine: the CLAP headers (MIT) and Steinberg's VST3 C API
header (BSD). The fonts are LGPL 2.1+ — see [FONT_LICENSE.txt](FONT_LICENSE.txt).

[CHANGELOG.txt](CHANGELOG.txt) has what changed in each version.
