# Kural by R4N · குரல்

A vocal tuner and harmonizer for Windows (VST3, 64-bit). Put it on one voice, choose input type, key and scale, and
the lead is in tune; harmonies, a duet voice and effects are one click away. *Kural* (குரல்) is Tamil for "voice".

## Status: 2.0.0-beta.1

| Works | Not built yet |
|---|---|
| Stereo lead tuning: natural or hard, retune speed, vibrato kept, humanize, flex, transpose, formant | Voices 5–16 in the interface (the engine already runs 16) |
| Input types from Soprano to Bass Instrument; tunes from 31 Hz up | MIDI-controlled harmony |
| 4 harmony voices: scale-aware intervals in 8 scale types, octave, fine, formant, level, pan; duet | Sample-accurate automation inside a block |
| EQ, compressor, tube, Mutate, delay, reverb, width; 31 factory presets, user presets, A/B | |
| Projects from 1.0 keep their sound (the 1.0 engine is on board) | |

What was measured, what failed and what is still unproven: [docs/2.0.0-beta.1.md](docs/2.0.0-beta.1.md) ·
[CHANGELOG.md](CHANGELOG.md)

Details: [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md) · [ARCHITECTURE.md](ARCHITECTURE.md) ·
[DSP_DESIGN.md](DSP_DESIGN.md) · [VALIDATION.md](VALIDATION.md) · [TODO.md](TODO.md) ·
install guide: [INSTALL.md](INSTALL.md)

## Download

Releases: [github.com/R4N-WAV/Kural/releases](https://github.com/R4N-WAV/Kural/releases). Builds of a branch are attached to its
run under Actions as `Kural-v<version>-Setup-Windows.exe` (installer) and `Kural-v<version>-VST3-Windows.zip` (portable).

## Build from source

Requirements: CMake ≥ 3.22, a C++17 compiler (Visual Studio 2022 on Windows). JUCE 8.0.8 is fetched
automatically (or pass `-DKURAL_JUCE_DIR=<path>`).

```bash
# Windows (what CI does)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target Kural_VST3 KuralDspTests KuralStress KuralSnapshot
build\Release\KuralDspTests.exe
build\KuralStress_artefacts\Release\KuralStress.exe
# plugin: build\Kural_artefacts\Release\VST3\Kural.vst3

# DSP core and its tests only (any OS, no JUCE download)
cmake -S . -B build-dsp -DKURAL_DSP_ONLY=ON && cmake --build build-dsp && build-dsp/KuralDspTests
```

Linux is used only for development test builds. If the X11 extension headers are missing, configure
with `CXXFLAGS="-DJUCE_USE_XRANDR=0 -DJUCE_USE_XINERAMA=0 -DJUCE_USE_XCURSOR=0 -DJUCE_USE_XRENDER=0 -DJUCE_USE_XSHM=0"`.

Installer artwork: `python3 packaging/windows/make_images.py` (Pillow with libraqm, for Tamil shaping).

## Credits

Fonts: Catamaran (The Catamaran Authors) and Barlow Semi Condensed (The Barlow Project Authors), SIL Open Font
License 1.1 – see `Resources/FONT_LICENSE_*.txt`. Built with JUCE.
