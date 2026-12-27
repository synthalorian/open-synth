# Pack sound lock

`pack_sound_lock` (`tests/pack_sound_lock.cpp`) renders every preset of the paid preset
packs (Neon Noir, Deep Space Drift, Sunrise Drive) and fails if one no longer sounds like
the preview that ships with it. Run it before any change to the engine, the effects, the
parameter layout or the user-preset loader is released.

The packs are not in this repository, so the lock is not part of `ctest` or CI. It runs
on a machine that has them.

## What it needs

One folder per pack, each holding:

| File | From |
|---|---|
| `user_presets.json` | the pack zip |
| `previews/*.ogg` | the pack zip |
| `preview_manifest.json` | the pack's source folder (the note phrase of each preview) |

```bash
cmake --build build --config Release --target pack_sound_lock
./build/pack_sound_lock --expect 96 --results /tmp/packs.tsv /path/neon-noir /path/deep-space /path/sunrise-drive
# or: OPEN_SYNTH_PACKS=/path/with/one/subfolder/per/pack ./build/pack_sound_lock --expect 96
```

Exit code: `0` every preset matches, `1` at least one moved (or the count differs from
`--expect`), `2` usage error or no packs found. Every preset that is not a clean match is
printed; `--results` writes a row per preset; `--keep-renders <dir>` keeps the rendered
WAVs for listening.

## Render protocol

The same steps the previews were made with: a fresh `OpenSynthProcessor` per preset, the
preset loaded through `UserPreset::fromJSON` and `UserPresetManager::loadPreset`, then
`prepareToPlay` at 48 kHz with 512-frame blocks, the manifest's notes on MIDI channel 1,
a 50 ms fade-out and peak normalisation to -1 dBFS. `std::srand(1)` runs before each
preset.

2.2.0 started every note at the start of its audio block, so the notes of the previews
begin on multiples of 512 samples. The lock sends them there. In the plugin a note starts
exactly where the host puts it, up to 10.7 ms later than in the preview's timing.

`--block <n>` renders with another host buffer size. The result must be the same: the old
engine does part of its work once per call (arpeggiator, LFO, headroom, parameter values),
and `src/classic_grid.cpp` keeps that on a 512-sample grid. Check a few sizes, such as 64,
441 and 2048, after any change there.

## What counts as a match

The previews are Ogg Vorbis, so the comparison cannot be bit-exact. Three scores are
taken after both sides are peak-normalised:

| Score | Meaning | Limit | Same audio through Ogg q5 scores |
|---|---|---|---|
| spectrum | mean difference of the log spectrograms, bins within 60 dB of the peak | at most 2.5 dB | up to 2.3 dB |
| envelope | correlation of the 20 ms level curves | at least 0.995 | 0.999 or better |
| waveform | best waveform correlation within 10 ms, first 4 s | at least 0.97 | 0.975 or better |

## Reference version

The shipped previews match the **2.2.0** engine: 94 of 96 presets pass there. Later code
changed the sound of most presets (the click and aliasing fixes in 2.3.0, the effect
parameter mapping after it).

So the 2.2.0 engine is kept, frozen, in `classic220/` and the plugin has two engine modes
(`include/engine_mode.h`):

| A patch is played on | when |
|---|---|
| the classic 2.2.0 engine | a preset or host state has no `engine` stamp (everything written by 2.3.0 or older, including the packs), or is stamped `classic220` |
| the current engine | a fresh instance, factory presets, anything stamped `modern` |

Saving a preset or a project stamps it with the engine it was heard on. Loading a classic
preset always starts from a clean engine, so an effect left on by the preset before it
cannot colour the next one. `tests/engine_mode_test.cpp` covers these rules; this lock
covers the sound.

## Exceptions

Listed in `kExceptions` in the source. Each one is a debt, not a pass.

- `sd-radio-sun` uses the noise oscillator. Its waveform is random, so only the envelope
  is checked.
- `ds-glass-orbit` and `sd-glass-horizon` use the vibraphone model and matched their
  previews on no version tested (2.2.0, 2.3.0, master). They are printed as `KNOWN` on
  every run, and the lock fails if one starts matching, so its entry gets removed.
