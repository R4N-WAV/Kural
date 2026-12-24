# Kural – TODO

## 2.0 beta: open before a release
- [ ] Owner: blind listening sets (tools/qa/blind.py), then a DAW check in FL Studio and Reaper (fresh insert, 1.0 project, upgrade, resize, mixed DPI)
- [ ] Head-to-head with Auto-Tune Pro Modern on the reference machine: V02 clips, callback times at 48 kHz/64 and /512, preference
- [ ] New takes from more singers, labelled by a musician, for note-choice scoring
- [ ] Headroom of the harmony, choir and doubler presets: up to +5.7 dBTP on a voice peaking at −3. Needs an owner decision, since a trim changes factory sounds
- [ ] Sample-accurate automation: needs a wrapper that passes on every point of a VST3 parameter queue

## Completed
- [x] Inspect R4N repositories (Anbu, Isai, isai-reference, ATELIER in Sonic-Lab) – findings in ARCHITECTURE.md
- [x] Project documents (this file, DEVELOPMENT_PLAN, ARCHITECTURE, DSP_DESIGN, VALIDATION)
- [x] CMake/JUCE 8.0.8 project, framework-free `KuralDsp` library
- [x] VST3 foundation: buses (mono/stereo → stereo, mono → mono), MIDI input declared, output gain, click-free bypass, zero latency, versioned state
- [x] Pitch detector (YIN + decimation + confidence + voicing + octave guards + time stamps)
- [x] 30 DSP accuracy/robustness tests (all pass); four detector weaknesses found by them and fixed (one only visible on Windows CI)
- [x] Stress test: 6 sample rates × 4 block patterns × 3 layouts, hostile signals, automation, bypass, state, re-prepare, editor lifecycle, no allocation on the audio thread (90 checks, all pass on Linux)
- [x] Editor: Tamil logo குரல் (shaping checked in a headless render), live pitch display from real frames, input meter, output knob, bypass, scalable
- [x] Installer (Inno Setup, dark wizard, artwork with correctly shaped Tamil), CI install/validate/uninstall test
- [x] GitHub Actions: Windows build, tests, snapshots, pluginval strictness 10, installer install/validate/uninstall, release publishing – all green on Windows (run 3)

- [x] Workflow that builds the real-vocal test set (vocadito, Dagstuhl ChoirSet, VocalSet; CC BY 4.0) into branch `test-vocals`
- [x] `KuralLab` (analyse / shift / bench / harmonize) + `eval_pitch.py`, `eval_shift.py`, `make_listening_page.py`
- [x] Harmony planner + 16 checks; TD-PSOLA and phase vocoder + 8 checks; ATELIER tap baseline
- [x] Shifter comparison on synthetic and stand-in material; TD-PSOLA used in the plugin
- [x] HarmonyEngine (16 voices), plugin with 4 voices, harmony panel, voice lines on the screen, v2 parameters
- [x] Stress test with harmonies: no allocation, bypass/harmonies-off bit-exact delayed, correct harmony notes

## Current
- [x] Real-vocal test set (244 tracks), detector baseline and shifter comparison on it; two PSOLA flaws found and fixed
- [x] Listening page (A/B, blind option) published
- [ ] Owner: listening verdict on the page, and DAW check in FL Studio, Cubase, Reaper (VALIDATION.md)

## New scope (owner, 1 Nov 2026): universal vocal FX
- [x] PSOLA de-roboticising: grain blending (ghost −31.9 → −36.4 dB); downward shifts investigated with a fair measure (close to the method's floor; three ideas measured worse and dropped, DSP_DESIGN §2)
- [x] Pitch correction (natural and hard), lead transpose and formant, harmonies follow the corrected lead (v3 parameters)
- [x] Three ocean interface directions as mockups (Design canvas "Kural Interface Directions")
- [x] Owner picked direction A (Shallows): build it as a plugin window, no green/orange, logo = குரல் + "by R4N" only (round 2 board A2 on the canvas)
- [x] Owner confirmed A2; feedback round 3 (stutter at 0:02, robotic artefacts, keep building the whole product)
- [x] Stutter/pops at 0:02 (vocadito 2): cause found (grain-centre cancellation), fixed per voice; dropout and click measures added
- [x] LP-PSOLA tried for downward shifts: worse on real singers, dropped (DSP_DESIGN §2)
- [x] A2 interface in the plugin: presets, A/B, key/scale, meters, pitch well (lead as heard / as sung / voices), Tune, Harmony and Effects pages, Pitch & Throat pad, Duet, status bar
- [x] Effects: EQ, compressor, tube, Mutate, delay (sync), reverb, width; Duet; Naturalness (drift + timing)
- [x] Presets: 31 factory, user presets (versioned files), A/B
- [ ] Owner: listen to round 3 (listening page) and try the build in a DAW
- [ ] Downward shifts: the buzzy gap between pulses (clicks measure 56/min at −7 st vs 14 for a resampler) — next candidates: adaptive grain width with ghost control, pulse-shaped fill
- [ ] Naturalisation: breath re-injection on upward shifts, formant/gain variation
- [ ] Vocoder; per-voice effects; voices 5–16 in the interface; MIDI-controlled harmony (Phase 7)
- [ ] Pitch-tracking sensitivity and quality (latency) modes as controls
- [ ] Tune on fast runs: the first frames of a note reached by a slide can pick the neighbouring note

## Remaining (Phase 3 wrap-up, then Phase 4)
- [ ] Fixes from the listening review
- [ ] Test that exercises the sub-multiple octave guard directly (it is covered only indirectly)
- [ ] Transition labelling in the detector (frames straddling a note change)
- [ ] Unison/near-unison voices comb against the dry vocal (offset ≤ 1 period): handle with naturalisation (Phase 5)
- [ ] Voices 5–16 in the interface and parameters (Phase 4)
- [ ] Preset system (format with version field, factory protection, import/export)
- [ ] Phases 4–10 per DEVELOPMENT_PLAN.md

## Known issues / limitations
- Real recorded vocals not tested yet; all accuracy figures come from synthetic signals.
- Very breathy singing (aspiration within ~10 dB of the voice): ~3–4 % of voiced frames still have octave errors on synthetic tests (real breathy singing in VocalSet: 0.03 %).
- Vocal fry: 3.1 % isolated octave outliers (female 5.9 %) on VocalSet.
- Choir close mics with other singers audible: ~4 % octave-down errors (the common period of two voices).
- Pitch reported ~18 ms after the fact (half the analysis window); fine for display, handled by look-ahead in the harmony engine.
- Linux test builds need `CXXFLAGS="-DJUCE_USE_XRANDR=0 -DJUCE_USE_XINERAMA=0 -DJUCE_USE_XCURSOR=0 -DJUCE_USE_XRENDER=0 -DJUCE_USE_XSHM=0"` at configure time when the X11 extension headers are missing (JUCE's helper tool is built without the project's definitions).
- Installer is not code-signed (SmartScreen warning on first run).
- MIDI input is accepted and ignored until Phase 7.
- Latency is 31 ms at 48 kHz (2 periods of 65 Hz); no low-latency mode yet.
- Notes below ~65 Hz are shifted with clamped grains (artifacts on very low bass notes).
