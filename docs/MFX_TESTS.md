# MFX coverage tests

`mfx_coverage_test` is a headless, deterministic test executable for the effects factory, individual `FxProcessor` implementations, and `FxEngine` routing. It uses the same standalone assertion style as the other DSP tests and requires no additional test framework.

Build and run it from the repository root:

```sh
cmake --build build --config Release --target mfx_coverage_test
./build/mfx_coverage_test
```

On multi-configuration generators, run `./build/Release/mfx_coverage_test.exe` on Windows. The test is also registered with CTest as `mfx_coverage_test` and runs in CI after the FX test suite.

Random input uses a fixed seed. Each test case prints one pass/fail line; failures identify the individual assertion, and the final summary reports case and assertion counts. Any failed assertion makes the process exit nonzero.

## Silence allow-list

The allow-list will be documented here with the reason for each exception as coverage is added. Effects not listed must return digital silence for digital silence after their declared warm-up/tail interval.
