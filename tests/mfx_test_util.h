#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace mfx_test {

struct Stereo {
    float left = 0.0f;
    float right = 0.0f;
};

inline int checkCount = 0;
inline int failedCheckCount = 0;
inline int caseCount = 0;
inline int failedCaseCount = 0;
inline bool currentCaseFailed = false;

inline void check(bool condition, const char* expression, const char* file, int line) {
    ++checkCount;
    if (!condition) {
        ++failedCheckCount;
        currentCaseFailed = true;
        std::fprintf(stderr, "    CHECK FAILED %s:%d: %s\n", file, line, expression);
    }
}

inline void checkNear(double actual, double expected, double tolerance,
                      const char* actualExpression, const char* expectedExpression,
                      const char* file, int line) {
    ++checkCount;
    if (!(std::isfinite(actual) && std::isfinite(expected)
          && std::abs(actual - expected) <= tolerance)) {
        ++failedCheckCount;
        currentCaseFailed = true;
        std::fprintf(stderr, "    CHECK FAILED %s:%d: %s == %s (%.9g vs %.9g, tolerance %.9g)\n",
                     file, line, actualExpression, expectedExpression,
                     actual, expected, tolerance);
    }
}

template <typename Function>
inline void runCase(const char* name, Function&& function) {
    ++caseCount;
    currentCaseFailed = false;
    const int failuresBefore = failedCheckCount;
    function();
    const bool failed = currentCaseFailed || failedCheckCount != failuresBefore;
    if (failed) {
        ++failedCaseCount;
        std::fprintf(stdout, "FAIL  %s\n", name);
    } else {
        std::fprintf(stdout, "PASS  %s\n", name);
    }
    std::fflush(stdout);
}

inline int finish() {
    std::printf("\nMFX coverage summary: %d cases, %d checks, %d failed cases, %d failed checks\n",
                caseCount, checkCount, failedCaseCount, failedCheckCount);
    return failedCheckCount == 0 ? 0 : 1;
}

inline std::vector<Stereo> impulse(int count, float amplitude = 1.0f) {
    std::vector<Stereo> input(static_cast<size_t>(count));
    if (!input.empty()) {
        input[0] = {amplitude, -0.75f * amplitude};
    }
    return input;
}

inline std::vector<Stereo> sine(int count, double sampleRate, double frequency,
                                float amplitude = 1.0f) {
    std::vector<Stereo> input(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const float phase = static_cast<float>(2.0 * 3.14159265358979323846 * frequency * i / sampleRate);
        input[static_cast<size_t>(i)] = {amplitude * std::sin(phase),
                                         amplitude * std::sin(phase + 0.37f)};
    }
    return input;
}

inline std::vector<Stereo> noise(int count, float amplitude = 2.0f, uint32_t seed = 0x4d465831u) {
    std::mt19937 generator(seed);
    std::uniform_real_distribution<float> distribution(-amplitude, amplitude);
    std::vector<Stereo> input(static_cast<size_t>(count));
    for (auto& sample : input) {
        sample = {distribution(generator), distribution(generator)};
    }
    return input;
}

inline std::vector<Stereo> dc(int count, float amplitude = 0.75f) {
    return std::vector<Stereo>(static_cast<size_t>(count), {amplitude, -0.5f * amplitude});
}

} // namespace mfx_test

#define MFX_CHECK(expression) \
    ::mfx_test::check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
#define MFX_CHECK_NEAR(actual, expected, tolerance) \
    ::mfx_test::checkNear(static_cast<double>(actual), static_cast<double>(expected), \
                          static_cast<double>(tolerance), #actual, #expected, __FILE__, __LINE__)
