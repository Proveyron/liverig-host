#include "Matrix.h"
#include "Overlay.h"
#include "Palette.h"

using namespace juce;
using namespace Palette;

class MatrixPanel::Grid : public Component
{
public:
    static constexpr int HEAD_W = 190, HEAD_H = 150, CELL = 22;

    Grid (Engine& e, Viewport& v) : engine (e), port (v) {}

    bool inputs = true;
    StringArray names;
    std::function<void()> onChanged;

    void refresh()
    {
        names.clear();
        if (auto* dev = engine.deviceManager.getCurrentAudioDevice())
        {
            // only active channels reach the engine, packed in order (same as the rack menus)
            const auto all = inputs ? dev->getInputChannelNames() : dev->getOutputChannelNames();
            const auto bits = inputs ? dev->getActiveInputChannels() : dev->getActiveOutputChannels();
            for (int i = 0; i < all.size() && names.size() < kMaxDeviceChannels; ++i)
                if (bits[i])
                    names.add (all[i]);
        }
        setSize (HEAD_W + names.size() * CELL + 1, HEAD_H + engine.visibleChannels * CELL + 1);
        repaint();
    }

    void paint (Graphics& g) override
    {
        const auto view = port.getViewPosition();
        const int rows = engine.visibleChannels, cols = names.size();
        g.fillAll (bg);

        // cells: checkerboard, a stronger line every 8, the hovered row and column lit
        for (int r = 0; r < rows; ++r)
        {
            const int ch = engine.order[r];
            auto& c = engine.channel (ch);
            const int l = inputs ? c.inL.load() : c.outL.load();
            const int rr = inputs ? c.inR.load() : c.outR.load();
            for (int col = 0; col < cols; ++col)
            {
                auto cell = cellRect (r, col);
                Colour fill = (r + col) % 2 == 0 ? card : cardDim;
                if (r == hoverRow || col == hoverCol)
                    fill = fill.brighter (0.12f);
                g.setColour (fill);
                g.fillRect (cell);
                if (col == l || col == rr)
                {
                    const bool right = col == rr && col != l;
                    g.setColour (right ? meterOut : blue);
                    g.fillRoundedRectangle (cell.reduced (3).toFloat(), 3.0f);
                    if (c.stereo || (! inputs && c.dualOut))
                    {
                        g.setColour (dark);
                        g.setFont (FontOptions (11.0f, Font::bold));
                        g.drawText (right ? "R" : "L", cell, Justification::centred, false);
                    }
                }
            }
        }
        g.setColour (border);
        for (int col = 0; col <= cols; col += 8)
            g.fillRect (HEAD_W + col * CELL - 1, HEAD_H, 2, rows * CELL);
        for (int r = 0; r <= rows; r += 8)
            g.fillRect (HEAD_W, HEAD_H + r * CELL - 1, cols * CELL, 2);

        // column header (sticks to the top)
        g.setColour (bar);
        g.fillRect (HEAD_W, view.y, cols * CELL, HEAD_H);
        for (int col = 0; col < cols; ++col)
        {
            const int x = HEAD_W + col * CELL;
            g.setColour (col == hoverCol ? blue : (col % 2 == 0 ? header : off));
            g.fillRect (x, view.y + HEAD_H - 20, CELL - 1, 20);
            g.setColour (Colours::white);
            g.setFont (FontOptions (10.0f, Font::bold));
            g.drawText (String (col + 1), x, view.y + HEAD_H - 20, CELL - 1, 20, Justification::centred, false);
            Graphics::ScopedSaveState s (g);
            g.addTransform (AffineTransform::rotation (-MathConstants<float>::halfPi, (float) x, (float) (view.y + HEAD_H - 22)));
            g.setColour (col == hoverCol ? text : dim);
            g.setFont (FontOptions (11.0f));
            g.drawText (names[col], x, view.y + HEAD_H - 22, HEAD_H - 26, CELL, Justification::centredLeft, true);
        }

        // row header (sticks to the left)
        g.setColour (bar);
        g.fillRect (view.x, HEAD_H, HEAD_W, rows * CELL);
        for (int r = 0; r < rows; ++r)
        {
            const int ch = engine.order[r];
            auto& c = engine.channel (ch);
            const int y = HEAD_H + r * CELL;
            g.setColour (c.colour >= 0 && c.colour < numChannelColours ? channelColours[c.colour] : (r % 2 == 0 ? header : off));
            g.fillRect (view.x, y, 30, CELL - 1);
            g.setColour (Colours::white);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText (String (r + 1), view.x, y, 30, CELL - 1, Justification::centred, false);
            g.setColour (r == hoverRow ? text : dim);
            g.setFont (FontOptions (12.0f));
            g.drawText (c.name, view.x + 36, y, HEAD_W - 70, CELL, Justification::centredLeft, true);
            if (c.stereo)
            {
                g.setColour (blue);
                g.setFont (FontOptions (10.0f, Font::bold));
                g.drawText ("ST", view.x + HEAD_W - 32, y, 26, CELL, Justification::centred, false);
            }
        }

        // corner
        g.setColour (bar);
        g.fillRect (view.x, view.y, HEAD_W, HEAD_H);
        g.setColour (dim);
        g.setFont (FontOptions (12.0f));
        g.drawFittedText (String ("Canais  \\  "_t) + (inputs ? "IN" : "OUT")
                              + "\nClique: rotear / limpar\nCanal ST: botão direito = R"_t,
                          Rectangle<int> (view.x + 10, view.y + 8, HEAD_W - 16, HEAD_H - 16), Justification::topLeft, 4);
        if (cols == 0)
        {
            g.setColour (dim);
            g.drawText ("Nenhum dispositivo de áudio"_t, HEAD_W + 10, view.y + 10, 300, 20, Justification::centredLeft, false);
        }
    }

    void mouseMove (const MouseEvent& e) override
    {
        int r, col;
        cellAt (e.getPosition(), r, col);
        if (r != hoverRow || col != hoverCol)
        {
            hoverRow = r;
            hoverCol = col;
            repaint();
        }
    }

    void mouseExit (const MouseEvent&) override
    {
        hoverRow = hoverCol = -1;
        repaint();
    }

    void mouseDown (const MouseEvent& e) override
    {
        int r, col;
        cellAt (e.getPosition(), r, col);
        if (r < 0 || col < 0)
            return;
        const int ch = engine.order[r];
        auto& c = engine.channel (ch);
        int l = inputs ? c.inL.load() : c.outL.load();
        int rr = inputs ? c.inR.load() : c.outR.load();
        if (! (c.stereo || (! inputs && c.dualOut)))
        {
            l = (l == col) ? -1 : col;
            rr = -1;
        }
        else if (e.mods.isPopupMenu())
            rr = (rr == col) ? -1 : col;
        else
            l = (l == col) ? -1 : col;

        if (inputs) engine.setIO (ch, l, rr, c.outL, c.outR);
        else engine.setIO (ch, c.inL, c.inR, l, rr);
        repaint();
        if (onChanged) onChanged();
    }

private:
    Rectangle<int> cellRect (int r, int col) const { return { HEAD_W + col * CELL, HEAD_H + r * CELL, CELL - 1, CELL - 1 }; }

    void cellAt (Point<int> p, int& r, int& col) const
    {
        const auto view = port.getViewPosition();
        r = col = -1;
        if (p.x < view.x + HEAD_W || p.y < view.y + HEAD_H)
            return;   // under a sticky header
        const int rr = (p.y - HEAD_H) / CELL, cc = (p.x - HEAD_W) / CELL;
        if (rr >= 0 && rr < engine.visibleChannels && cc >= 0 && cc < names.size())
        {
            r = rr;
            col = cc;
        }
    }

    Engine& engine;
    Viewport& port;
    int hoverRow = -1, hoverCol = -1;
};

//==============================================================================
MatrixPanel::MatrixPanel (Engine& e) : engine (e)
{
    grid = std::make_unique<Grid> (engine, port);
    grid->onChanged = [this] { if (onChanged) onChanged(); };
    port.setViewedComponent (grid.get(), false);
    port.setScrollBarThickness (10);
    addAndMakeVisible (port);

    for (auto* b : { &inputsBtn, &outputsBtn })
    {
        b->setClickingTogglesState (false);
        b->setColour (TextButton::buttonOnColourId, blue.darker (0.3f));
        addAndMakeVisible (b);
    }
    inputsBtn.onClick = [this] { setInputs (true); };
    outputsBtn.onClick = [this] { setInputs (false); };
    setInputs (true);
    setSize (1100, 720);
}

MatrixPanel::~MatrixPanel() = default;

void MatrixPanel::setInputs (bool in)
{
    grid->inputs = in;
    inputsBtn.setToggleState (in, dontSendNotification);
    outputsBtn.setToggleState (! in, dontSendNotification);
    refresh();
}

void MatrixPanel::refresh() { grid->refresh(); }

void MatrixPanel::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (ModalMetrics::buttonHeight + 8).reduced (10, 4);
    inputsBtn.setBounds (top.removeFromLeft (fittedButtonWidth (inputsBtn)));
    top.removeFromLeft (6);
    outputsBtn.setBounds (top.removeFromLeft (fittedButtonWidth (outputsBtn)));
    port.setBounds (r);
}

void MatrixPanel::paint (Graphics& g)
{
    g.fillAll (bar);
}
