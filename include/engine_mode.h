#pragma once
#include <juce_core/juce_core.h>

namespace opensynth {

// Which sound engine renders the patch.
//   Modern      the current engine (factory presets, presets saved by this version)
//   Classic220  the engine exactly as released in 2.2.0, kept frozen in classic220/.
//               Presets and host states without an engine stamp play here, so
//               the preset packs keep sounding like their previews.
enum class EngineMode { Modern = 0, Classic220 = 1 };

inline const char* engineModeName(EngineMode mode)
{
    return mode == EngineMode::Modern ? "modern" : "classic220";
}

// A missing or unknown name means Classic220: that is what presets and
// states written before the stamp existed are.
inline EngineMode engineModeFromName(const juce::String& name)
{
    return name == "modern" ? EngineMode::Modern : EngineMode::Classic220;
}

// Implemented by the processor; lets preset code choose the engine without
// depending on the processor class.
class EngineModeHost {
public:
    virtual ~EngineModeHost() = default;
    // Message thread only.
    virtual void setEngineMode(EngineMode mode) = 0;
    virtual EngineMode getEngineMode() const = 0;
    // Where the loaded samples come from: "factory:<preset id>",
    // "file:<path>" or empty for none. Saved with presets and projects.
    virtual juce::String getSampleSource() const { return {}; }
    // Changes made to those samples in the zone editor, empty for none.
    virtual juce::String getZoneEdits() { return {}; }
    // The second sound of a split or dual as text, empty for none.
    virtual juce::String getSecondSound() { return {}; }
};

} // namespace opensynth
