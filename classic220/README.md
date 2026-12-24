# classic220: the frozen 2.2.0 sound engine

These files are the sound engine exactly as released in open-synth 2.2.0
(`dsp/`, `include/`, `src/synth_engine_wrapper.cpp` and
`src/instrument_realism.cpp` at tag `v2.2.0`). The only changes are
mechanical:

- the namespace is `opensynth_classic220` instead of `opensynth`, so it links
  next to the current engine;
- the unused `synth_ffi` include and file are left out.

The preset packs sold for open-synth (Neon Noir, Deep Space Drift, Sunrise
Drive) were voiced and previewed on 2.2.0. The current engine sounds different
for most of them, so presets and host states without an `engine` stamp are
played here. `tests/pack_sound_lock.cpp` checks the result against the shipped
previews.

Do not fix, tidy or optimise anything in this directory. Any change to how it
sounds breaks the packs. Improvements belong in the current engine (`dsp/`).
