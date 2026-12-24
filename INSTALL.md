# Kural (R4N) – install and use

Kural tunes a single voice and adds harmonies to it. VST3, 64-bit, for Windows 10 and 11. Made for FL Studio,
Cubase and Reaper; it should work in any VST3 host.

**This is a beta (2.0.0-beta.1).** It replaces an installed Kural 1.0. Projects and presets made with 1.0 keep
their sound: they go on using the 1.0 engine until you choose otherwise.

## Install with the setup wizard
1. Close your music app, then run **Kural-v2.0.0-beta.1-Setup-Windows.exe**.
2. Kural isn't code-signed yet, so Windows may show *Windows protected your PC*: click **More info** → **Run anyway**. Allow the admin prompt (the VST3 folder is a system folder).
3. Click through the wizard. It installs `Kural.vst3` into `C:\Program Files\Common Files\VST3` (you can pick another VST3 folder), replaces an older version cleanly and adds an uninstaller (**Settings → Apps → Kural**).
4. Rescan plugins in your host (below) and load **Kural** (listed under **R4N**) on a vocal track.

## Install by hand (portable zip)
1. Right-click the zip → **Properties** → tick **Unblock** → **OK**. Unzip it.
2. Copy the folder **`Kural.vst3`** into `C:\Program Files\Common Files\VST3`.
3. Rescan plugins in your host.

## Rescan plugins
- **FL Studio:** Options → Manage plugins → **Find installed plugins**. Then add Kural to a mixer insert on your vocal.
- **Cubase:** Studio → VST Plug-in Manager → rescan (or restart Cubase). Kural appears under Pitch Shift / R4N.
- **Reaper:** Options → Preferences → Plug-ins → VST → **Re-scan**. Add it as a track FX.

## Using it
1. Put Kural on a vocal track (mono or stereo). Set **INPUT** to what is singing or playing (Auto is fine for most
   voices), then **KEY** and **SCALE** of the song. The lead is being tuned from the first note.
2. **Natural** puts notes in tune and keeps vibrato and scoops. **Hard** is the instant, stepped sound.
   **RETUNE SPEED** sets how quickly notes are pulled in.
3. **INPUT** only helps the pitch detection pick the right octave. If a low growl or a thin high voice jumps an octave,
   choose the matching type. Use **Bass Instrument** for bass lines below about 60 Hz.
4. For harmonies, click the light at the top right of the **HARMONY** page. Each voice has an interval along the scale (or
   fixed **Semitones**), octaves, **LEVEL**, **PAN**, **FORMANT** and **FINE**.
5. **BYPASS** passes the input through untouched (also linked to your host's bypass).

## Projects from Kural 1.0
They open with every setting as saved and the same sound; the status bar shows *1.0 engine*. To use the new engine,
open the preset menu and choose **Upgrade this sound to the 2.0 engine**; **Undo the upgrade** is in the same place. The Input
Type has no effect on a 1.0 sound.

## Going back to 1.0
Uninstall, then run the 1.0.0 installer from the releases page. Projects saved with 2.0 open in 1.0 with their settings;
the input type is ignored, and a sound made on the new engine plays through the old one. User presets are not touched
by installing, uninstalling or going back.

Kural delays its output by about 31 ms at 48 kHz (the screen shows the exact figure) and tells your
host, which compensates automatically. Settings are saved with your project.

## Troubleshooting
- **Kural doesn't appear:** check that `C:\Program Files\Common Files\VST3\Kural.vst3` exists, that your host scans that folder, then rescan. In FL Studio, make sure the VST3 folder is in the plugin search paths.
- **The installer says Kural is in use:** your music app has it loaded. Close the app and click Back, then Next.
- **Blocked by Windows:** see step 2 above; for the zip, unblock it before unzipping.
- **The display stays empty:** Kural only draws when audio is playing through it. Check the INPUT meter moves.

## Uninstall
Settings → Apps → **Kural (VST3) by R4N** → Uninstall. This removes `Kural.vst3` from the VST3 folder.
