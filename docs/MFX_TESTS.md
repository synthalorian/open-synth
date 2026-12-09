# MFX coverage tests

`mfx_coverage_test` is a headless, deterministic test executable for the effects factory, individual `FxProcessor` implementations, and `FxEngine` routing. It uses the same standalone assertion style as the other DSP tests and requires no additional test framework.

Build and run it from the repository root:

```sh
cmake --build build --config Release --target mfx_coverage_test
./build/mfx_coverage_test
```

On multi-configuration generators, run `./build/Release/mfx_coverage_test.exe` on Windows. The test is also registered with CTest as `mfx_coverage_test` and runs in CI after the FX test suite.

Random input uses fixed seeds. Each test case prints one pass/fail line; failures identify the individual assertion, and the final summary reports case and assertion counts. Any failed assertion makes the process exit nonzero.

## Coverage matrix

Every row covers every `FxType` from 1 through `NUM_FX_TYPES - 1`, including the legacy effects created through the factory. A missing factory case or a newly added type therefore fails the suite.

| Category | Coverage |
| --- | --- |
| Factory and descriptors | Non-null construction, matching type, parameter counts, names, finite ranges, and in-range defaults |
| Parameters | Minimum, maximum, default, both out-of-range directions, clamping, round trips, normalized mapping, and engine state restoration |
| Signal safety | Silence, impulse, 30 Hz/1 kHz/12 kHz full-scale sines, +6 dBFS noise, and DC at 44.1/48/96 kHz |
| Parameter extremes | Every parameter at minimum, maximum, default, and just outside both ends with hot noise at all three rates |
| Tail safety | Non-finite output, output bounds, and subnormal output/state tails, including a one-second L-only tail |
| Sample rate | Initial setup and a mid-stream 44.1 kHz to 96 kHz change |
| Chunking | Bit-identical output with chunks of 1, 7, 64, 512, and 4096 samples |
| Reset and state | Fresh-instance equivalence after reset, tail clearing, and saved-parameter restoration |
| Gain and stereo | Dry mix where supported, flat/unity utilities, mono symmetry, and L-only isolation |
| Parameter steps | Moderate mid-stream changes for every parameter, bounded against the effect's own no-change derivative |
| Engine | Empty/disabled/bypassed slots, series order, both parallel routing formulas, bus gains, master enable/mix, reset propagation, replacement lifetime, and active slot count |

## Explicit allow-lists

An exception suppresses only the named assertion. All other checks, including finite/bounded output and denormal checks, still run.

### Output from silence

- **LoFi**: intentional independent hiss generator.
- **Vinyl Simulator**: intentional dust and scratch generator.
- **Radio Simulator**: intentional static/hiss generator.

### Base-class zero-mix check

The legacy adapters (Chorus, Delay, Reverb, Phaser, Flanger, Compressor, Drive) use their documented per-effect mix parameters. EQ, Limiter, Tremolo, Auto-Pan, Noise Gate, and Graphic EQ have dynamics/gain/modulation semantics that do not use `FxProcessor::setMix`. Engine and slot bypass remain bit-exact for every type.

### Mono symmetry

Intentional stereo decorrelation or independent channel noise excludes Chorus, legacy Reverb, Rotary, Ring Mod, Stereo Widener, Uni-Vibe, Chorus Ensemble, Dimension D, Room/Hall/Plate/Shimmer/Non-Linear Reverb, Detune, LoFi, Radio Simulator, and Grain Delay from the equal-left/right assertion. Detune is included because its Spread control pans voices.

### L-only crossfeed

The right-channel-zero assertion excludes effects whose designs intentionally mono-sum, cross-feed, or pan input: legacy Reverb, Rotary, Ping-Pong Delay, Spring/Gated Reverb, Stereo Widener, Uni-Vibe, Chorus Ensemble, Dimension D, Room/Hall/Plate/Shimmer/Non-Linear Reverb, Detune, Stereo Imager, and Grain Delay. Noise is disabled for LoFi, Vinyl Simulator, and Radio Simulator so they still undergo this check.

## Invalid indices

Slot mutators with an index outside 0–4 are no-ops. `getSlotParams` leaves the destination untouched. An invalid `setSlotProcessor` call does not take ownership, so the caller retains and must destroy that pointer. Invalid `busGain()` reads return 1 and invalid `setBusGain()` calls are no-ops. The direct `slot()` and `slotType()` accessors require an index in 0–4; they intentionally remain unchecked, and the tests do not invoke them out of range.

### Out-of-range parameter input

The plugin's FX knobs, host automation, and preset/APVTS values are normalized 0-1. `SynthEngineWrapper::setFxParam` maps that knob through `FxProcessor::mapNormalized` before `FxEngine::setSlotParam`, so processors receive physical units. Time (ms) and frequency (Hz) descriptors with a positive minimum use a log taper; other units stay linear. Knob 0 hits the descriptor minimum and knob 1 hits the maximum. Direct `FxEngine::setSlotParam` calls remain in physical units.

Factory presets store MFX slot types and parameters as zero (no MFX slot enabled), so this mapping does not change factory preset audio. Stored preset and plugin-state values stay normalized 0-1; they are not rewritten.

Processors clamp out-of-range physical inputs to the descriptor bounds, including Auto-Wah attack/release, Gated Reverb attack/hold, Multi-tap and Ping-Pong delay time, and Ring Mod frequency. The out-of-range checks require that clamp.
