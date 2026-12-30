#pragma once
#include <juce_core/juce_core.h>
#include <vector>

// The console catalogue extracted from the supplied Mixing Station console registry.
// One entry per public model; the UI presents it as manufacturer -> series -> model.
struct ConsoleModelInfo
{
    juce::String manufacturer, series, model, protocol, connectionClass;
    int inputs = 0;   // from the model's Input block
    bool liveControl = false;   // a protocol adapter is implemented in this build
};

class ConsoleCatalog
{
public:
    static const std::vector<ConsoleModelInfo>& all();
};
