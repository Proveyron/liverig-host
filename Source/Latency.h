#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <map>

// Latency each plugin reported the last time it was loaded, in ms, kept in a text file
// ("identifier<TAB>ms" per line) so the picker can show it before a plugin is inserted.
class LatencyStore
{
public:
    explicit LatencyStore (juce::File f) : file (std::move (f))
    {
        for (auto& line : juce::StringArray::fromLines (file.loadFileAsString()))
            if (line.contains ("\t"))
                ms[line.upToLastOccurrenceOf ("\t", false, false)] = line.fromLastOccurrenceOf ("\t", false, false).getDoubleValue();
    }

    bool has (const juce::PluginDescription& d) const { return ms.count (d.createIdentifierString()) > 0; }
    double get (const juce::PluginDescription& d) const
    {
        auto it = ms.find (d.createIdentifierString());
        return it == ms.end() ? -1.0 : it->second;
    }

    void set (const juce::PluginDescription& d, double value)
    {
        const auto id = d.createIdentifierString();
        if (auto it = ms.find (id); it != ms.end() && std::abs (it->second - value) < 0.001)
            return;
        ms[id] = value;
        juce::String text;
        for (auto& [k, v] : ms)
            text << k << "\t" << juce::String (v, 3) << "\n";
        file.replaceWithText (text);
    }

    static juce::String format (double value) { return value < 0.05 ? juce::String ("0 ms") : juce::String (value, 1) + " ms"; }

private:
    juce::File file;
    std::map<juce::String, double> ms;
};
