// Runs the JUCE message loop inside a test program.
#pragma once
#include <juce_events/juce_events.h>
#include <functional>
#include <memory>
#include <vector>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#endif

// Let timers and messages run until `done` holds or the time is up; returns
// whether it holds. Use it once per program: JUCE's loop cannot be entered
// again after it was left.
//
// On macOS JUCE's loop needs an NSApp, which only a real application creates.
// In a test program it returns at once, before any timer fires, so the run
// loop underneath is used directly.
inline bool runMessagesUntil(std::function<bool()> done, int timeoutMs)
{
    const auto start = juce::Time::getMillisecondCounter();
    auto finished = [done, start, timeoutMs] {
        return done() || juce::Time::getMillisecondCounter() - start > static_cast<juce::uint32>(timeoutMs);
    };
   #if JUCE_MAC
    while (!finished())
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, false);
   #else
    struct Poll final : private juce::Timer
    {
        explicit Poll(std::function<bool()> f) : finished(std::move(f)) { startTimer(20); }
        ~Poll() override { stopTimer(); }
        void timerCallback() override
        {
            if (!finished()) return;
            stopTimer();
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }
        std::function<bool()> finished;
    } poll(finished);
    juce::MessageManager::getInstance()->runDispatchLoop();
   #endif
    return done();
}

// Run the message loop for a while, then carry on with the next step. The
// loop can only be left once, so the steps are chained inside it. Returns
// whether every step ran.
inline bool runSteps(std::vector<std::function<void()>> steps, int pauseMs)
{
    auto queue = std::make_shared<std::vector<std::function<void()>>>(std::move(steps));
    auto next = std::make_shared<std::function<void(size_t)>>();
    auto finished = std::make_shared<bool>(false);
    *next = [queue, next, finished, pauseMs](size_t i) {
        if (i >= queue->size()) { *finished = true; return; }
        (*queue)[i]();
        juce::Timer::callAfterDelay(pauseMs, [next, i] { (*next)(i + 1); });
    };
    juce::MessageManager::callAsync([next] { (*next)(0); });
    const bool ran = runMessagesUntil([finished] { return *finished; }, 60000);
    *next = nullptr;
    return ran;
}
