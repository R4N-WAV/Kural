# Changelog

## 2.0.0-beta.1 (24 December 2026)

Kural opens as a tuner. A new engine renders everything new; projects and user presets from 1.0 keep the old one
and sound exactly as they did.

### New
- **Input Type** beside Key and Scale: Auto, Soprano, Alto/Tenor, Low Male, Instrument, Bass Instrument. It helps
  the pitch detection choose the right octave of one musical line. It never transposes, and a wrong choice does not
  move a clean voice.
- **Stereo lead.** Left and right are tuned together and kept apart. One-sided and opposite-polarity recordings
  work (1.0 turned the first into mono and silenced the second).
- **Bass.** Held notes from 31 Hz are tuned, at the same 31 ms latency (1.0 stopped at 65 Hz).
- A new instance tunes at once: Tune on (Natural, 25 ms), harmonies and duet off.
- "Upgrade this sound to the 2.0 engine" in the preset menu of a 1.0 project, with undo.

### Better
- Notes change where the singer crosses the edge: 1.7 cents late on a slow glide instead of 13.
- A singer is put on the wrong scale note about a fifth as often, and 86 % of all sung frames end up locked to the
  right note instead of 73 % (16 singers not used while tuning the engine).
- Tuning alone costs about a fifth of 1.0; the rare 1 ms spikes that could crackle at small buffers are gone.
- Consonants, breaths and anything unpitched pass through bit for bit.
- Pure tones stay pure (−54 dB residual instead of −37), and vowels keep their level when shifted.
- Vibrato in Natural mode no longer flips wide or slow vibrato onto the next note.

### Changed
- Fresh defaults: `tuneOn` on, `harmonyOn` off. All parameter IDs, ranges, positions and factory preset values are
  those of 1.0; `inputType` is appended at the end.
- Hard tuning now follows a voice that hovers on the edge between two notes. Vibrato Kept at 100 % holds the note
  through ±8 cents of hover, as before.
- Duplicate version strings are gone: the file `VERSION` feeds the plugin, the installer and the archives.

### Known limits
- Beta: no DAW session, no Auto-Tune comparison and no blind listening result exists for this build yet.
- Parameter changes take effect at block boundaries; the JUCE 8.0.8 VST3 wrapper hands over one value per block.
- One voice at a time: chords and strong bleed are not separated.

## 1.0.0 (6 December 2026)
First release: four harmony voices, tuning, duet, effects, 31 factory presets.
