#pragma once
#include <juce_core/juce_core.h>
#include <juce_audio_processors/juce_audio_processors.h>

namespace opensynth {

struct UserPreset {
    juce::String name;
    juce::String category;
    juce::StringArray tags;
    juce::var parameterValues; // JSON object with paramID -> value
    juce::Time creationTime;
    // "modern" or "classic220". Empty for presets written before the stamp
    // existed (2.3.0 and older, including the preset packs): those play on
    // the classic engine.
    juce::String engine;
    // Sample source the preset was saved with ("factory:<id>", "file:<path>"),
    // empty when it has none or predates the field.
    juce::String sample;
    // Changes made in the zone editor, empty when there are none.
    juce::String zones;
    // The second sound of a split or dual, empty when there is none.
    juce::String second;
    // True when the preset should play on the classic engine.
    bool usesClassicEngine() const;

    juce::var toJSON() const;
    static std::optional<UserPreset> fromJSON(const juce::var& json);
};

class UserPresetManager {
public:
    UserPresetManager();
    // Use a custom presets directory (tests / portable installs)
    explicit UserPresetManager(const juce::File& presetsDirectory);

    // Save current APVTS state as a user preset
    bool savePreset(const juce::String& name, const juce::String& category,
                    const juce::StringArray& tags,
                    juce::AudioProcessorValueTreeState& apvts);

    // Is there a user preset with this name already? Saving would replace it.
    bool hasPreset(const juce::String& name) const;

    // Load a user preset into APVTS. Also selects the sound engine the
    // preset was made for when the processor supports it.
    bool loadPreset(const UserPreset& preset, juce::AudioProcessorValueTreeState& apvts);
    static bool applyPreset(const UserPreset& preset, juce::AudioProcessorValueTreeState& apvts);

    // Delete a user preset by name
    bool deletePreset(const juce::String& name);

    // Get all user presets
    std::vector<UserPreset> getUserPresets() const;

    // Merge presets from a JSON file (array of presets, a single preset
    // object, or {"presets": [...]}) into user_presets.json. Presets with
    // the same name are replaced. Returns the number imported, -1 on error.
    int importPresetsFromFile(const juce::File& file);

    // Parameter-list level helpers (APVTS overloads forward to these).
    // Values are keyed by stable parameter ID. Loading also accepts legacy
    // presets keyed by display name.
    static juce::var captureParameters(const juce::Array<juce::AudioProcessorParameter*>& params);
    static int applyParameters(const juce::var& values,
                               const juce::Array<juce::AudioProcessorParameter*>& params);
    static juce::String getParameterKey(const juce::AudioProcessorParameter& param);
    static bool resetsToDefaultWhenMissing(const juce::String& paramID);

    // Get user presets directory
    static juce::File getPresetsDirectory();

private:
    juce::File presetsDirectory_;
    juce::File getPresetsFile() const;
    void writePresetsToDisk(const std::vector<UserPreset>& presets) const;
};

} // namespace opensynth
