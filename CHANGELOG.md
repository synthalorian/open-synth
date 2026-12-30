# Changelog

All notable changes to Open Synth are documented here.

## [Unreleased]

### Added
- **Split and Dual with two full sounds.** Choose any preset as Sound 2 in the Performance panel. Split plays it below the split point, Dual plays both together. Each sound has its own engine, effects, samples and arpeggiator, its own level, and Sound 2 its own octave. Swap exchanges them, so the panels can edit either one. Projects and user presets keep both. Without a Sound 2, Split and Layer (now called Dual) work as before.
- **Recording.** The Rec button records what you hear to a 24-bit WAV file, and the keys to a MIDI file next to it, in the `Open Synth` folder of your music folder. Right-click the button to open the folder.
- **A rhythm section**: 42 rhythms in nine styles, each with variations A and B and two fills, on 18 drum kits, with its own tempo and level and an automatic fill every 2 to 16 bars. It follows the host while the host plays and runs on its own otherwise. While it runs, the arpeggiator uses its tempo. Changing sounds does not interrupt it.
- **A full computer keyboard map.** Two rows play C3 to E5 with all black keys, with octave and velocity keys; the arpeggiator, rhythm, fill, recording, presets, split, dual and mute each have a key. Press `?` for the map.
- New automatable parameters at the end of the list, so existing parameter indices do not change: `perfUpperLevel`, `perfLowerLevel`, `perfLowerOctave`, `rhythmOn`, `rhythmPattern`, `rhythmVariation`, `rhythmKit`, `rhythmLevel`, `rhythmTempo` and `rhythmFillEvery`.
- `two_sounds_test`, `recording_test`, `rhythm_test`, `audio_thread_test`, `stuck_notes_test` and `preset_repeats_test`.

### Changed
- Computer keyboard: favorites moved from 1 to 8 to F1 to F8, the preset browser from P to Shift+P, mute from M to Shift+M, and the arpeggiator from Space to A. The old keys were in the way of notes.
- The preset browser shows presets that load exactly the same once: 2,904 of the 5,600. Every preset is still there: a search finds it by its own name, and projects, favorites and setlists load it as before.
- The sustain pedal also holds the samples of a preset. It used to hold only its oscillators.

### Fixed
- The computer keyboard plays as soon as the app opens, works with Caps Lock on, and no longer leaves a note hanging when the window loses the keyboard or closes. Clicking a menu or button no longer takes the arrow keys away.
- The on-screen piano shows every held key, not only the last one.
- Messages such as "Preset Saved" and "Undo" are visible. They were drawn behind the panels.
- The help texts of buttons are shown when the mouse rests on them.
- The Ping Pong arpeggiator patterns no longer crash the app or the host when one key is held on one octave.
- Notes that never ended: a key held while the arpeggiator is switched on, a key of the piano on the screen while the window closes, a key held while Sound 2 is chosen, swapped or removed, and the lower half of a split or dual after "all notes off". Keys and pedal changes that arrive while a sound is being exchanged are played instead of lost.
- The app passes the sustain pedal, the mod wheel, pressure and "all notes off" of a MIDI keyboard on. It used to keep them to itself. "Reset all controllers" also releases the pedal.
- The current engine no longer takes memory or waits for another thread while it plays. The wavetables are made when the plugin is prepared, not at its first note.
- A preset that cannot be written to the disk is no longer reported as saved, and a damaged presets file is set aside instead of overwritten.
- After "Save Preset" the project remembers the new name.
- Setlist slots load user presets too.
- The drum kit plays every tom, the open high conga and the shaker, uses the level each kit sets per drum, and closes an open hi-hat without a click.

## [2.4.0] — 2026-12-26

### Added
- **The 2.2.0 sound for presets made with it**: user presets and projects without an engine mark, such as the Neon Noir, Deep Space Drift and Sunrise Drive packs, play on a frozen copy of the 2.2.0 engine and sound like their previews at every buffer size. Factory presets and new patches use the current engine; the header shows which one is playing. Presets with a sample layer always use the current engine. See `docs/PACK_SOUND_LOCK.md`.
- The window can be resized, and its size is kept with the project. There is a master volume control, and the Performance panel is visible.
- An LFO panel: target (pitch, filter, volume or off), waveform, rate and depth. New automatable parameters `lfo1Target` and `lfo1Waveform` at the end of the list, so existing parameter indices do not change.
- Changes made in the zone editor are saved with projects and user presets.
- `modulation_test`, `pack_sound_lock`, `engine_mode_test`, `patch_state_test`, `window_test` and `tests/linux_installer_test.sh`.
- `mfx_coverage_test`: deterministic factory, parameter, signal-safety, reset/state, stereo, sample-rate, chunking, and routing coverage for every MFX type, registered with CTest and CI. See `docs/MFX_TESTS.md`.

### Fixed
- **The VST3 and AU plugins receive notes.** They were built as audio effects without MIDI input, so the VST3 stayed silent in a host. Hosts now list them as instruments; the AU type changes from effect to instrument, so AU hosts treat it as a new plugin.
- **The LFO works.** It was advanced once per audio block instead of once per sample, and a preset's LFO target never reached the engine. 225 factory presets ask for vibrato, filter movement or tremolo and now have it; the other 5,375 have no LFO target and are not changed by this.
- Loading a factory preset resets the instrument realism controls. Settings from the patch before used to colour it.
- High notes on the wavetable waveforms no longer alias: each octave plays a version of the table without the harmonics that would fold back.
- The filter is more accurate: low-pass and band-pass no longer brighten towards the top of the range, notch and shelf work as intended, cutoff, resonance and drive move without steps, and the filter no longer goes silent at low sample rates.
- The Phaser no longer gets several times louder above half Mix.
- Changing an effect type from the window or by automation no longer builds the effect on the audio thread (current engine).
- Loading a file in the phrase sampler while a phrase plays no longer reads freed memory.
- Clicking the first hit after a search in the preset browser loads it. Before, the browser only closed.
- Opening the plugin window no longer changes the sound of a saved project, and the project remembers its preset and samples.
- The effect menus select the effect they name, and the arpeggiator menu lists all 20 patterns.
- The basic effects (Chorus, Delay, Reverb, Phaser, Flanger, Compressor, Drive) follow their ON box and knobs.
- After loading a project the plugin tells the host to read all values again, so the host's own controls no longer show old ones (CLAP).
- Changing only the samples or their zones marks the project as changed, so the host asks to save it.
- Notes start at their exact position instead of at the start of the audio block, and changing the sample rate no longer detunes the synth.
- Black keys are drawn and can be played with the mouse. Knobs show their position in their range, and labels are no longer cut off.
- Closing the window while audio is running no longer risks a crash.
- Closing the plugin window while "Save Preset" is open, then pressing Save, no longer crashes.
- "Save Preset" asks before it replaces a preset with the same name, and the name can be typed as soon as the dialog opens.
- The Detune knobs show 0 in the middle instead of a value such as 1.49012e-06.
- The window no longer leaks memory with every preset it loads.
- The Linux uninstaller removes only the files it installed. It used to delete all of `~/.clap/samples`, and the Windows one all of `Common Files\CLAP\samples`, including other products' files.
- Completed FX factory creation and descriptor/normalized-parameter contracts, implemented full-parallel routing and master mix, and corrected EQ/Resonant Filter/Parametric EQ instability.
- Corrected Rotary mix/dry-stereo handling, removed Overdrive/Octaver DC and unbounded state, prevented the legacy Compressor's 0 dB threshold singularity, and flushed denormal FX tails.

### Changed
- The Linux and Windows installers install the sample library once instead of three times (about 860 MB less).
- **License changed from Apache-2.0 to AGPL-3.0-only** as of this release, because JUCE is used under its AGPLv3 option. Releases up to and including 2.3.0 remain under Apache-2.0. Third-party licenses are listed in the new NOTICE file.

### Known limitations
- A project that has the 2.3.0 VST3 on a track can stay silent after the update, because the host saved the plugin as an effect without notes. Save the sound as a user preset, add the plugin to the track again and load it.
- Presets on the 2.2.0 engine keep that engine's behaviour, including an effect type change that is built on the audio thread.
- The instrument realism values in the factory presets are not used yet.
- Automated tests run on Linux, Windows and macOS; the plugins have not been tested by hand in a DAW on Windows or macOS.
- Many factory presets were generated with old waveform numbers and use a different waveform than their names suggest.

### Downloads are unsigned
Windows SmartScreen: click **More info**, then **Run anyway**. macOS Gatekeeper: right-click the .pkg and choose **Open**, or run `xattr -dr com.apple.quarantine` on the installed bundles. See the README for details. Check downloads with `sha256sum -c SHA256SUMS --ignore-missing`.

## [2.3.0] — 2026-10-23

### Added
- **Per-oscillator pulse width** (#14): new automatable parameters `osc1PulseWidth` and `osc2PulseWidth` (0.05–0.95, default 0.5), with a PW knob in each oscillator panel that is enabled when the waveform is Pulse. The new parameters are appended to the end of the parameter layout, so existing host parameter indices do not change. User presets, plugin state and engine presets store the value; presets saved without it load at 0.5, which sounds the same as before.
- **Preset render gate in CI** (#13): `preset_render_gate` renders all 5,600 factory presets on Linux, Windows and macOS and fails on silence, NaN/Inf, clipping, or an RMS change of more than 1 dB against `tests/baselines/preset_levels.tsv`. Release tag builds also fetch the sample libraries, run with `--require-samples` and compare against `tests/baselines/preset_levels_samples.tsv`. See `docs/PRESET_RENDER_GATE.md`.
- `pulse_width_test`, and the existing test executables are now registered with CTest.

### Fixed
- **Clicks** (#11): note-off now releases from the envelope's current level, a stolen voice fades out over 3 ms before the new note starts, oldest-note stealing picks the voice that actually started first, and retriggering a note that is still sounding no longer restarts it from zero. Velocity changes on retrigger are ramped.
- **Aliasing** (#11): saw, square and pulse use PolyBLEP and triangle uses PolyBLAMP, which cuts alias energy by roughly 12 dB on saw, square and pulse at high pitches. A one-sample spike at narrow pulse widths is gone, the square sub-oscillator modes are now true bipolar waves (they used to produce DC), and brown-noise state is per voice.
- **Waveform menu** (#14): the oscillator waveform menu now lists all 24 waveforms in parameter order. Before, choosing "Pulse" selected Noise.
- **PWM Lead presets** (#15): juno-2575 PWM Lead, juno-2576 PWM Lead Bright and juno-2577 PWM Lead Dark played noise instead of a pulse wave. They now use the pulse wave, so they sound different from 2.2.0. The waveform mapping comment in `preset_data.h` now matches the engine.
- **More PWM Lead presets** (#16): juno-2578 to juno-2583 (PWM Lead Soft, Hard, Vintage, Modern, Layered and Solo) also played noise instead of a pulse wave. They now use the pulse wave, so they sound different from 2.2.0, and the preset render baselines were updated for those six presets.
- **Preset generator waveform numbers** (#17): `scripts/generate_preset_library.py` now uses the engine's waveform numbers (sine 0, saw 1, square 2, triangle 3, noise 4, pulse 5). Before, it wrote values that the engine played as a different waveform. Only the script changed; the factory library is not regenerated in this release.

### Known limitations
- The pulse-width knobs are not in the oscillator parameter groups, so hosts list them separately from the other oscillator controls.
- There is no pulse-width modulation: pulse width cannot be an LFO or envelope destination yet.
- The macOS Audio Unit has not been tested in a host.
- The sample-level preset baseline (`preset_levels_samples.tsv`) was rendered on Linux only.
- Many factory presets were generated with the old waveform numbers and still use a different waveform than their names suggest. The generator is fixed (#17), but regenerating the library is a separate change.

### Downloads are unsigned
Windows SmartScreen: click **More info**, then **Run anyway**. macOS Gatekeeper: right-click the .pkg and choose **Open**, or run `xattr -dr com.apple.quarantine` on the installed bundles. See the README for details. Check downloads with `sha256sum -c SHA256SUMS --ignore-missing`.

## [2.2.0] — 2026-10-12

### Fixed
- **User presets are keyed by parameter ID.** `user_presets.json` used to key values by display name, and 68 parameters share only 45 names, so one value drove several parameters (`On` toggled all three FX slots and the arpeggiator; osc waveforms/volumes and the amp/filter envelopes were coupled). Saving now writes stable parameter IDs. Old display-name presets still load.

### Added
- **Import presets** button in the preset browser: pick a JSON file (an array of presets, one preset, or `{"presets": [...]}`) and it is merged into your user presets. Presets with the same name are replaced.
- `user_preset_test`: ID round trip, legacy loading, and import merge.

### Downloads are unsigned
Windows SmartScreen: click **More info**, then **Run anyway**. macOS Gatekeeper: right-click the .pkg and choose **Open**, or run `xattr -dr com.apple.quarantine` on the installed bundles. See the README for details. Check downloads with `sha256sum -c SHA256SUMS --ignore-missing`.

## [2.1.0] — 2026-10-12

Installers, signing hooks, and a demo.

### Added
- **Installers built in CI for every release tag:**
  - Windows: an Inno Setup `setup.exe`. VST3 goes to `Common Files\VST3`, CLAP to `Common Files\CLAP` and the standalone to `Program Files\Open Synth`, and each component is optional.
  - macOS: a universal (arm64 + x86_64) `.pkg` inside a `.dmg`, with **AU** (new), VST3, CLAP and the standalone app.
  - Linux: a `.tar.gz` with `install.sh` (`~/.vst3`, `~/.clap`, `~/.local/opt/open-synth`, launcher, desktop entry, `--uninstall`), plus an AppImage of the standalone.
  - `SHA256SUMS` for all release assets, published by a single release job.
- **Optional code signing:** Authenticode on Windows, and Developer ID with the hardened runtime, a signed pkg and notarytool notarization on macOS. These steps run only when the signing secrets are configured, and are skipped cleanly otherwise. The README lists the secrets.
- **Demo:** `demo_render`, a headless offline renderer that plays a scripted phrase through six factory presets. It produced the demo in `docs/media/open-synth-demo.{mp3,ogg}`. There is also a README screenshot of the standalone running on Linux.
- CI smoke test on Linux: installs the tarball into a temporary home and runs the standalone under Xvfb.
- **Instrument browser quick categories:** one-touch Juno-Di style buttons (All / Piano / Organ / Drums / Bass / Pads) above the preset list; the dropdown now lists the real library categories, derived from the 5,600-preset library instead of a stale hardcoded list.
- **Keyboard navigation in the preset browser:** Up/Down auditions presets live, Enter loads and closes, Escape closes, Left/Right cycles categories when the list has focus.
- **Now-playing state:** the browser header shows the currently loaded instrument, its row is highlighted in neon yellow with a ▶ marker, and opening the browser preselects and scrolls to it.
- `preset_browser_test`: headless UI-logic tests covering category switching, keyboard navigation, and loaded-instrument state.

### Changed
- Plugins now find the samples bundled inside or beside their own VST3/CLAP/AU file, as well as in a shared `ProgramData`/`/Library` location. Previously the samples had to be copied by hand into the user data folder.
- On macOS the samples live in `Contents/Resources` instead of `Contents/MacOS`, so the bundles can be code-signed.

### Fixed
- Category filter matched almost nothing: the dropdown used title-case names ("Pads", "Keys") while the library uses snake_case ("synth_pad"). Filters now match whole words against normalized categories, so "Pad" covers `synth_pad`, "Piano" covers `upright_piano`/`synth_piano`, etc.
- Filtered user-preset lists loaded the wrong preset — the selected display row was used as an index into the unfiltered user-preset array.
- Category dropdown opened with nothing selected; it now defaults to "All Categories".

## [2.0.2] — 2026-07-25

Split Personality — performance mode, new brand, and true cross-platform builds.

### Added
- **Split keyboard:** notes below the split point route to a dedicated part auto-configured as a plucked Karplus-Strong bass. Adjustable split point (slider + draggable overlay on the virtual keyboard). ROMpler samples stay on the upper zone.
- **Layer (Dual):** every note doubles on a second part mirroring the current preset with ±8 cent detune — classic Juno Dual thickness. Tracks preset and panel changes live.
- **Transpose:** ±12 semitones at the engine input.
- Per-note routing records: flipping split/layer/transpose mid-chord never leaves stuck notes.
- New brand identity: synthwave key art as the app icon on all platforms, README banner, and social preview.
- `scripts/install_local.sh`: freedesktop install (binary + samples + icon + desktop entry).
- GitHub Actions CI: Linux, Windows, and macOS builds + test suite on every push; tag builds bundle samples and attach artifacts to the release automatically.

### Fixed
- MSVC portability: `_USE_MATH_DEFINES` / `NOMINMAX`; `std::tanh` instead of non-standard `std::tanhf`; namespace forward-declaration bug that broke the Windows link.

## [2.0.1] — 2026-07-25

The "static" hotfix. Three compounding audio bugs that produced noise/drone under presets — most audibly a harsh static behind the Grand Piano.

### Fixed
- **Filter explosion (the static):** the Chamberlin SVF went unstable above sr/6 (8kHz @ 48kHz). Any preset with cutoff > 8kHz (piano @ 12kHz) drove the filter into runaway feedback, railing the mix into square-wave noise. Replaced with a TPT (Zavalishin) SVF — stable up to Nyquist.
- **Voice envelopes ignored presets:** `noteOn` never copied the part's envelope into the voice, so every voice used default sustain 0.8 and droned under the decaying samples. Envelopes (amp/filter/pitch + curves) now sync from each voice's part every block — covers direct, arpeggiator, and queue-triggered notes, plus live parameter edits.
- **Mix clipping:** raw voice accumulation (up to ±8 at full polyphony) slammed the tanh limiter. Added 1/√N polyphonic headroom scaling and a 0.85 sample-layer trim.
- **Acoustic preset envelopes:** piano, upright, guitars, and basses had pad-style envelopes (sustain 0.6–0.7) that droned beneath the samples. Now sustain 0–0.15 with instrument-natural decays (piano 2400ms). All 5,600 presets regenerated.

### Added
- `engine_render_test`: headless full-engine render harness (layer isolation modes, RMS/peak profiling, WAV dump) — the tool that found all of the above.

## [2.0.0] — 2026-07-25

**The C++ Rewrite.** The engine was rebuilt from the Flutter/Dart prototype (v1.1.0 and earlier) into a native JUCE 8 + C++20 application: sub-10ms latency, 16-part multitimbrality, full MFX chain, and a streaming sample ROMpler. Standalone + VST3 + CLAP.

### Sound Engine
- Dual oscillators per part — sine, saw, square, triangle, pulse, noise, wavetable
- Wavetable synthesis with 100+ built-in tables and morphing
- Physical modeling mode (body resonance, key click, sympathetic strings)
- Unison voices with detune and stereo spread; FM on both oscillators; sub-oscillator
- Multi-mode filter (lowpass, highpass, bandpass, notch, comb)
- 3 envelopes (amp with delay/hold, filter with key tracking, pitch) with per-stage curves
- 2 LFOs per part — tempo-syncable, fade-in, routable to pitch/filter/amp/pan
- Arpeggiator with 8 patterns, octave range, swing, gate, hold
- 16-part multitimbrality with full MIDI channel separation
- Drum kit with 8 preset kits and a rhythm pattern player (29 patterns across 9 categories, including Afrobeat and Reggae)

### Sample Engine (ROMpler)
- Streaming sample player with cubic interpolation, per-voice anti-aliasing, ADSR, pitch bend
- Multi-zone multisample manifests with velocity layers, round-robin, release samples, loop crossfades
- Supports both multi-layer and flat manifest formats with robust sample path resolution
- 8 CC0 sample libraries wired in as git submodules (1,419 zones): 2 pianos, 2 drum kits, 2 basses, 2 guitars

### Effects
- 5-slot FX engine (3 MFX + Reverb + Chorus, Juno-Di parity) with 60+ processor types

### Presets
- 5,600 factory presets across 20+ categories (generated library with per-category synthesis profiles)
- User preset manager with categories; setlist mode for live performance

### App
- Standalone, VST3, and CLAP builds (desktop); synthwave '84 UI
- Real-time stereo oscilloscope, zone editor overlay, phrase sampler, audio recording
- MIDI learn on all parameters, app state persistence, CPU load meter

### Fixed for 1.0.0
- **Sample manifests silently failed to load** — loader only understood the multi-layer format; all 8 shipped manifests use the flat format. The entire ROMpler layer is now functional and test-verified.
- **MIDI CC 123 (All Notes Off) left sample voices hanging** — sample player now releases; added CC 120 (All Sound Off) instant kill wired through the engine and MIDI wrapper
- ADSR attack test contaminated by prior voices' release tails — new `allSoundOff()` gives clean scenario isolation
- `native/oboe` stale gitlink broke `git submodule update --init` (and fresh `--recurse-submodules` clones)
- Cabinet simulator potential uninitialized values on out-of-range/NaN parameters
- Member initialization order mismatch in the plugin editor (`-Wreorder`, UB-class)
- Constructor parameter shadowing JUCE `AudioProcessorEditor::processor`
- Afrobeat and Reggae rhythm patterns implemented but unreachable — now in the library

### Build & Tooling
- JUCE located via `-DJUCE_DIR`, `JUCE_DIR` env var, `libs/JUCE` submodule, or `~/.juce` — no more hardcoded absolute paths
- Wired `fx_tests` (1,021 assertions) and `sample_static_test` into CMake; all test targets get FLAC support
- Generated preset library header silences expected conversion warnings via diagnostic pragmas (122k → ~800 warnings)
- Removed legacy Flutter/FFI-era dead code (`lib/`, `native/`, PortAudio/Oboe FFI sources)
- Tests: 83/83 sample decode, block processing + ADSR + pitch bend, 8/8 manifest renders, 1,021 FX assertions

---

