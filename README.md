# Heist

A free drum sampler and pattern sequencer, as a VST3 and CLAP instrument for Windows and Linux (64-bit).

- 8 drum engines, 64 pads each, 8 layers per pad
- Step sequencer with per-step graphs, song and scene modes
- Mixers, effects and modulation (TransMod)
- Generate: new drum patterns by genre at the press of a button
- Slicer that sorts a loop's slices onto the pads by drum type
- Built-in sampler, and a sample library that sorts your packs by sound type

## Download

Ready-to-use builds: **[payhip.com/heistaudio](https://payhip.com/heistaudio)** - free, VST3 and CLAP, Windows and Linux.

## Install

- **Windows** (Windows 10 / 11): copy `Windows\Heist.vst3` into `C:\Program Files\Common Files\VST3\`
  and `Windows\Heist.clap` into `C:\Program Files\Common Files\CLAP\`, then rescan in your DAW.
- **Linux:** copy `Linux/Heist.vst3` into `~/.vst3/` and `Linux/Heist.clap` into `~/.clap/`, then rescan.

Presets, kits and engines are saved in `Documents/Heist`.

## Build

```
bash build_linux.sh   # Linux (clang, X11)
bash build_win.sh     # Windows (cross-compile)
```

## Docs

- [CHANGELOG.txt](CHANGELOG.txt): what changed in each version
- [FONT_LICENSE.txt](FONT_LICENSE.txt): the fonts' licence (LGPL 2.1+)

## Licence

Heist is free software under the GNU General Public License v3 (see [LICENSE](LICENSE)).
You may use, study, change and share it; anything you release built on it must stay free under the same licence.

Third-party code in `third_party/`: the CLAP headers (MIT) and Steinberg's VST3 C API header (BSD),
each with its own licence file. The fonts are LGPL 2.1+ (see [FONT_LICENSE.txt](FONT_LICENSE.txt)).
