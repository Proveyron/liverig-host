#pragma once
#include "Touch.h"
#include "Engine.h"
#include "Picker.h"

// Processing chain presets: browse the saved chains (search, preview of their 10 slots with
// the plugins' stills) and load one onto a track or as a new track. Overlay like the picker.
class ChainBrowser : public juce::Component, private juce::KeyListener
{
public:
    ChainBrowser (Engine&, ThumbStore&, const juce::String& title, const juce::String& loadLabel,
                  std::function<void (const juce::File&)> onLoad, std::function<void()> onClose);
    ~ChainBrowser() override;

    void focusSearch() { if (search.isVisible()) search.grabKeyboardFocus(); }
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    struct Entry
    {
        juce::File file;
        juce::String name;
        std::vector<juce::PluginDescription> slots;   // as many as the chain has
        std::vector<bool> used;
        int count = 0;
    };
    class List;
    friend class List;

    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void scan();
    void refilter();
    void load();
    void close();
    void select (int index);

    Engine& engine;
    ThumbStore& thumbs;
    juce::String title;
    std::function<void (const juce::File&)> onLoad;
    std::function<void()> onClose;

    std::vector<Entry> entries;
    std::vector<int> shown;   // indices into entries after the search filter
    int selected = -1;        // index into shown

    CentredTextEditor search;
    juce::Viewport viewport;
    std::unique_ptr<TouchScroller> scroller;   // touch mode
    std::unique_ptr<List> list;
    juce::TextButton loadBtn, deleteBtn { "Excluir"_t };
    juce::Rectangle<int> panel, preview;
};
