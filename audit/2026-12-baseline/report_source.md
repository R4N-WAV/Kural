---
title: Kural — Baseline engineering brief
subtitle: R4N · vocal pitch correction and harmony (up to 16 voices) · audited commit e7e20c2 (claude/clever-knuth-7syfzn) · source version 1.0.0 · PDF r1 · 2026-12-11
status: PARTIAL — no DAW capture, no Windows run, no listening verdict
footer: Kural_Baseline_1.0.0_e7e20c2 · R4N plugin baseline audit
---

## Producer summary (one page)

**What it is.** Kural (குரல், "voice") is a Windows VST3 vocal processor. One vocal goes in. Out comes:
- a corrected lead (**Tune**: Natural or Hard, retune speed, vibrato kept, humanize, flex-tune);
- up to 16 scale-aware **harmony** voices (key and scale, intervals in scale degrees, per-voice level, pan, formant and fine tune);
- a **Duet** double;
- an effects rack: EQ, compressor, tube, Mutate, delay, reverb, width.

**Each stage traced independently. All four are project code; JUCE only hosts.**

| Stage | Method | Verified (project DSP tests, run here) |
|---|---|---|
| Pitch detection | YIN (de Cheveigné & Kawahara 2002) on a decimated signal, plus a 4-state voicing decision and an octave-continuity check | 65 Hz–1.3 kHz sines: median error ≤ 0.24 cents at every rate 44.1–192 kHz. Vowels ≤ 0.16 c. Octave traps 0 gross errors. Noise at 12 dB SNR still 100 % voiced. |
| Target selection | `HarmonyPlanner`: key/scale model, degrees not semitones; the lead's expression is carried over | Correct thirds and fifths in major, harmonic and melodic minor, pentatonic, all 12 keys. No note flips under ±65 c vibrato. |
| Correction | `PitchCorrector`: "flatten" (hard) vs "natural" (note centre over ~0.4 s, vibrato kept), mixed by Vibrato Kept | Hard: a note 40 c flat with ±30 c vibrato lands exactly on C4. Natural keeps vibrato 0.60 st p-p. Retune 100 ms gives 0.105 st error at 100 ms. |
| Shifting and formants | **TD-PSOLA** (time-domain pitch-synchronous overlap-add), shared pitch marks, formant ratio by grain resampling | ±12 st worst median error 0.37 c. Unshifted rebuild SNR 69 dB. Formant kept within ≤3 % at ±7 st. Latency 1493 samples (31.1 ms @ 48 kHz). |

**Also verified.**
- DSP tests: 72/72.
- KuralStress: 97 ok / all passed, including bit-exact bypass, 31/31 factory presets and zero allocations.
- pluginval strictness 5: SUCCESS.
- Editor captured in the project harness.

**Main findings.**

| Area | Finding | Severity | Recommendation |
|---|---|---|---|
| Engine | Clean, measurable, per-stage-tested design with good accuracy figures. | – | **Keep.** |
| Engine | A **phase-vocoder shifter** (Laroche–Dolson, cepstral formants) is compiled into the DSP library but **not used** by the plugin; harmonies and lead use PSOLA. | Low | Remove it, or document it as a lab comparator. |
| Engine | Declared **MIDI input is ignored** ("Phase 7": MIDI-controlled harmony). | Info | Keep the bus (layout stability); it is labelled as planned. |
| UI | The engine and parameters support 16 voices; the UI shows **4 voice strips** ("2 of 16 voices on"). TODO lists "voices 5–16 in the interface". | Low | Product decision. |
| Docs | `ARCHITECTURE.md` still describes an early phase ("Registered now: output, bypass"). Source said **0.2.0** until it was renumbered to 1.0.0 on 2026-12-06. | Low | Refresh the docs. |
| Tube FX | Alias of a 9 kHz tone at −46 dB at drive 0.8 (test log). | Low | Tune (oversample the tube) if audible. |

<div class="pagebreak"></div>

## 1. Identity and version ledger

| Item | Value | Source |
|---|---|---|
| Public name | Kural (குரல்) by R4N — vocal tuner and harmonizer | manifest, `ARCHITECTURE.md` |
| Internal | CMake `Kural`; JUCE-free library `KuralDsp`; tools `KuralLab`, `KuralStress`, `KuralSnapshot`; launcher ID `r4n.kural` | `CMakeLists.txt` |
| Repo / branch / commit | R4N-WAV/Kural · `claude/clever-knuth-7syfzn` · **e7e20c2** (2026-12-06); product history 2026-11-01 | git |
| Dirty | Clean | – |
| Version | Source **1.0.0**, which was 0.2.0 until 69d56be. Plugin and DSP sources are unchanged since 0a41169, the `latest` pre-release of 2026-11-01. | `git diff 0a41169 e7e20c2` (no `Source/` change) |
| Built here / published | 1.0.0 / 1.0.0 (moduleinfo; CID `ABCDEF019182FAEB52344E784B726C31`; Fx\|Pitch Shift) | build; release zip |
| Installed / FL | **Unknown** | – |
| Engine revision | Parameter versions v1–v4 inside `ParameterID`s (v2 harmony, v3 lead, v4 effects) | `Source/Params.cpp` |
| UI design number | Interface direction **"A2 Shallows"** (cf4bbd9). Tracked by name. | git |
| Screenshot ID | KURAL-B1-panel (audit reference) | – |
| PDF revision | r1 | – |

## 2. What the musician does

**Example.**
1. Insert Kural on a lead vocal in FL Studio.
2. Set KEY = C, SCALE = Major.
3. Turn TUNE on in Natural, retune 25 ms.
4. Voice 1 = 3rd above (pan 35 L), Voice 2 = 3rd below (pan 35 R), Harmony −3 dB, Natural 30 %.
5. Play: the pitch display shows the lead and the voices.
6. Render. The 31 ms latency is reported to and compensated by the host.

**Parameters (APVTS root `KURAL`).**
- Global: bypass, key, scale, harmonies on, consonants, glide.
- Tune: on, retune speed, vibrato kept, humanize, flex-tune, Natural/Hard.
- Lead: pitch, throat (formant), lead level, output.
- Duet: on, level, spread.
- Per voice (×16): on, mode, interval, octave, level, pan, formant, fine.
- Effects: EQ, compressor, tube, Mutate (+ ratio), delay (sync, ping-pong), reverb, width.

**Presets.** 31 factory presets (natural/hard tune, harmony, choir, doubler, transform, creative) and A/B slots. User presets are `*.kuralpreset` files in `Documents/R4N/Kural/Presets`.

**MIDI.** Accepted, ignored.

## 3. What it was built on

| Layer | What | Evidence |
|---|---|---|
| Language / framework | C++17, JUCE 8.0.8 (AGPLv3 / commercial) | `CMakeLists.txt:51-52` |
| DSP | `KuralDsp` static library, no JUCE: PitchDetector, PitchCorrector, Harmony, HarmonyEngine, Psola, PhaseVocoder (unused), Fx, Decimator, Fft | `Source/DSP/` |
| Tests | 6 test files (pitch, harmony, shifter, correction, FX, DSP); stress; snapshot; KuralLab evaluation tool; CC BY 4.0 test vocals on branch `test-vocals` | `CMakeLists.txt:28-37` |
| UI | Live vector drawing (pitch display), Catamaran / Barlow fonts | `Source/UI` |

```
cmake -S src/Kural -B build/Kural -G Ninja -DCMAKE_BUILD_TYPE=Release -DKURAL_JUCE_DIR=deps/JUCE-8.0.8
cmake --build build/Kural --target Kural_VST3 KuralDspTests KuralStress KuralSnapshot   # ok
KuralDspTests     # 72 of 72 checks passed
KuralStress       # 97 ok, all checks passed
KuralSnapshot kural_panel.png 1 6     # ok
pluginval --strictness-level 5 --validate-in-process --skip-gui-tests Kural.vst3   # SUCCESS
```

## 4. Signal path and ownership

```dot
digraph G { rankdir=TB; nodesep=0.3; ranksep=0.26; node [shape=box, style="rounded,filled", fillcolor="#e6f0f3", fontname="DejaVu Sans", fontsize=11]; edge [fontname="DejaVu Sans", fontsize=9];
in [label="Host input (mono or stereo → mono analysis)", fillcolor="#e8e8e8"];
det [label="PitchDetector: decimate to ~20–24 kHz → YIN → confidence, 4-state voicing, octave continuity"];
mark [label="PitchMarker (shared): period-synchronous analysis marks + instant voicing"];
cor [label="PitchCorrector (lead): flatten/natural mix, retune speed, flex, humanize, transpose"];
plan [label="HarmonyPlanner: key/scale degrees → target per voice (+ lead correction)"];
lead [label="Lead PsolaVoice (ratio = target/detected; formant = throat)"];
voices [label="PsolaVoice × N (≤16): own spacing, formant, fine, naturalness drift ±9 c, pan"];
duet [label="Duet: loose-timed, detuned copy of the corrected lead"];
fx [label="Fx rack: EQ · compressor · tube · Mutate · delay · reverb · width"];
dry [label="Dry delayed by latency (1493 @ 48 kHz)"];
mix [label="Sum: lead + harmonies (Harmony level) + duet · output · bypass xfade"];
out [label="Host output (stereo)", fillcolor="#e8e8e8"];
pv [label="PhaseVocoder (compiled, NOT in plugin path)", fillcolor="#eeeeee", style="rounded,dashed,filled"];
in -> det; in -> mark; det -> cor -> lead; det -> plan -> voices; cor -> plan [label=" lead correction"]; mark -> lead; mark -> voices; lead -> duet; lead -> fx; voices -> fx; duet -> fx; fx -> mix -> out; in -> dry -> mix;
}
```
<p class="foot">Figure 1 — Traced from <code>KuralProcessor::processBlock</code> (PluginProcessor.cpp:137 onward) and <code>HarmonyEngine</code> (HarmonyEngine.h:1-12, 45-74). The engine output is delayed by a constant latency, and the caller delays the dry signal to match.</p>

| Stage | File / symbol | Implementation | Provenance | Confidence |
|---|---|---|---|---|
| Host wrapper | `PluginProcessor.cpp`, `Params.cpp` | JUCE APVTS; `stateVersion` + `pluginVersion` stored | Framework primitive | High |
| Pitch detection | `PitchDetector.h/.cpp` | YIN + project voicing/octave logic | Published method, project implementation | High (tests) |
| Target selection | `Harmony.h/.cpp` | scale masks, degree arithmetic | Project-specific | High |
| Correction | `PitchCorrector.h/.cpp` | flatten/natural model with running means (180 ms / 0.4 s) | Project-specific | High |
| Shifting / formant | `Psola.h/.cpp` | TD-PSOLA, cross-correlation-aligned marks, grain resampling for formant | Published method, project implementation | High |
| Harmony voices | `HarmonyEngine.cpp` | N × PsolaVoice sharing one analysis; naturalness drift | Custom composition | High |
| Effects | `Fx.h/.cpp` | RBJ EQ, compressor, tube waveshaper, ring-mod Mutate, delay, reverb | Custom compositions | High (tests) |
| Phase vocoder | `PhaseVocoder.h/.cpp` | Laroche–Dolson identity phase locking, cepstral envelope | Published method; **unused in the plugin** | High (grep) |

## 5. Actual UI

<figure><img src="../out/Kural/shots/kural_panel.png"><figcaption>Figure 2 — Main editor. Capture: <b>KuralSnapshot</b> (project harness: runs the real processor on a synthetic sung phrase for 6 s and lets the editor pull analysis frames). Linux build of e7e20c2, JUCE 8.0.8, xvfb, scale 1 (1100×700). Default preset (INIT), key C major, Tune off, voices 1–2 on (3rd above / 3rd below). The status bar shows latency 31.1 ms and CPU 0.6 % (harness measurement). Audit ID KURAL-B1-panel.</figcaption></figure>

**Missing (capture steps).** In FL Studio with a real lead vocal: the panel with Tune on (Hard), the EFFECTS tab, the preset menu, and the key/scale menus, at 100 % and 150 % scaling.

## 6. Engineering status

| Topic | Status | Evidence |
|---|---|---|
| State | APVTS XML `KURAL` plus `stateVersion` and `pluginVersion` | `PluginProcessor.cpp:314-315` |
| Identity | `R4Nx` / `Krl1`, bundle `com.r4n.kural`, MIDI input declared | `CMakeLists.txt:84-93` |
| Latency | 1493 samples @ 48 kHz (31.1 ms), constant; bypass bit-exact at that delay | stress log |
| Real-time | No allocations (counted by KuralStress, including preset loads) | stress log |
| Tests | 72 DSP + 97 stress checks pass; pluginval ok | `out/Kural/*.log` |
| Known | MIDI unused; voices 5–16 not in the UI; PV unused; tube aliasing −46 dB | TODO.md, test log |

**Rename must preserve.**
- `R4Nx`/`Krl1`.
- All parameter IDs, including the versioned ones, and the root `KURAL`.
- `.kuralpreset` and its folder.
- Launcher ID `r4n.kural` and Inno key `{5E2B9C71-4F0A-4D8E-9B3C-71A6D2E84F19}_is1`.
- The MIDI-in bus. Removing it changes the bus layout and FL would rescan.

## 7. Decision page

| Track | Finding | Severity | Next action |
|---|---|---|---|
| **Naming** | Consistent; version renumbered for release. | Low | Display-level rename only. |
| **UI** | Finished "Shallows" UI; 4 of 16 voices editable. | Low | Decide on the 16-voice UI. |
| **Engine** | Each stage independently verified with strong numbers. | – | **Keep.** Clean up the unused PV. **Insufficient evidence** for any rebuild until a listening test with real vocals. |

**FL Studio listening test (≈15 min).** Use a dry lead vocal in a known key.
1. Tune Natural at 25 ms vs Hard at 0 ms on sustained notes and on runs. Listen for warble and stutter.
2. Two harmonies (3rd above and below), Natural 30 % vs 0 %.
3. A choir preset with 8+ voices: is the result smeared?
4. Throat/formant ±3 st on the lead.
5. Consonants 30 % vs 100 %: sibilance stacking.
6. Bypass vs active at 0 shift: time alignment.

**Pending owner decisions.**
1. Expose voices 5–16?
2. Keep or remove the phase vocoder?
3. MIDI harmony (Phase 7): in or out of scope?
4. New name?

## 8. Evidence index

| Claim | Evidence (e7e20c2) | Kind |
|---|---|---|
| Per-stage accuracy figures | `work/out/Kural/dsptests.log` | Verified (Linux build) |
| Stress / bypass / presets / no allocation | `work/out/Kural/stress.log` | Verified |
| PSOLA is the shipping shifter; PV unused | `Source/DSP/HarmonyEngine.h:1-12`; grep for `PvVoice` usage | Verified (code) |
| MIDI ignored | `PluginProcessor.cpp:139`; `TODO.md:62` | Verified |
| Version renumbering | `git diff 0a41169 e7e20c2 -- CMakeLists.txt` | Verified |
| UI capture | `work/out/Kural/shots/kural_panel.png` | Verified (harness) |
| Real-vocal quality | – | Unknown (listening) |
