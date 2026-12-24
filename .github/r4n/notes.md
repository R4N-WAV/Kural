Kural 2.0.0-beta.1 for Windows (VST3, 64-bit). **A beta:** it has passed its automated tests on Windows, but has not yet been checked in a DAW, by ear, or against other tuners.

- Opens as a tuner: tune on, harmonies off.
- New **Input Type** beside Key and Scale, from Soprano to Bass Instrument.
- Stereo and opposite-polarity vocals keep their image; held bass notes are tuned from 31 Hz.
- Follows note changes sooner, and uses about a fifth of the CPU of 1.0 for tuning alone.
- Projects and presets saved with 1.0 keep the 1.0 engine and their sound until you upgrade them.

Close your DAW, run the setup, then rescan plug-ins. Windows may say *Windows protected your PC*: click *More info* > *Run anyway* (the installer is not code-signed). The zip is the portable version. `r4n-manifest.json` is what the launcher uses to verify the files.

Full list: CHANGELOG.md. Measurements and open points: docs/2.0.0-beta.1.md.
