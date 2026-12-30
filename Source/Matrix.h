#pragma once
#include "Engine.h"

// Routing matrix: channels (rows, in rack order) x device inputs or outputs (columns).
// Mono channel: click a cell to route it, click again to clear.
// ST channel: left-click sets the left side, right-click sets the right side.
class MatrixPanel : public juce::Component
{
public:
    explicit MatrixPanel (Engine&);
    ~MatrixPanel() override;
    void refresh();
    void showTab (bool inputs) { setInputs (inputs); }
    std::function<void()> onChanged;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    class Grid;
    class Port : public juce::Viewport
    {
    public:
        void visibleAreaChanged (const juce::Rectangle<int>&) override
        {
            if (auto* c = getViewedComponent()) c->repaint();   // headers stick to the view edges
        }
    };

    void setInputs (bool);

    Engine& engine;
    juce::TextButton inputsBtn { "IN" }, outputsBtn { "OUT" };
    Port port;
    std::unique_ptr<Grid> grid;
};
