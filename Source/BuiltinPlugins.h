#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

// LiveRig's own plugins (EQ7, GEQ31, Comp, Gate, DeFeedback, Denoise) built into the app: no VST3 to install, on Windows
// and on Android. They are a plugin format of their own ("LiveRig", identifiers "LiveRig:<Name>"),
// running the same DSP code as their VST3 builds in plugins/.
namespace lr { struct Meters; }
// a built-in plugin's meters (gain reduction, levels, spectrum), or nullptr: remote control reads them on the controlled
// device and writes them into the controlling device's copy, whose panel shows them
lr::Meters* builtinMeters (juce::AudioProcessor*);

class LiveRigPluginFormat : public juce::AudioPluginFormat
{
public:
    static constexpr const char* formatName = "LiveRig";
    static void addTypes (juce::KnownPluginList&);   // puts every built-in plugin in the list
    static juce::Image still (const juce::PluginDescription&, int width = 0);   // 0: 420 wide for a tall module, 720 for a wide panel   // a built-in unit's panel (sharp on high-density screens), or invalid
    static juce::StringArray identifiers();
    // checks every built-in plugin through this format (creation, mono/stereo audio, parameters, state, editor)
    // and writes each panel to <folder>/<id>.png and a report; returns the number of failures
    static int selfTest (const juce::File& folder);

    juce::String getName() const override { return formatName; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String& identifier) override;
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith (juce::String (formatName) + ":"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return "LiveRig " + id.fromFirstOccurrenceOf (":", false, false); }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription& d) override { return fileMightContainThisPluginType (d.fileOrIdentifier); }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
    void createPluginInstance (const juce::PluginDescription&, double rate, int block, PluginCreationCallback) override;
};
