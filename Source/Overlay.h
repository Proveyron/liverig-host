#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// One set of metrics for every dialog, taken from the group-member binder: 16 px labels, 150 x 48 buttons/cards,
// 6 px gaps. Dialogs should use these instead of their own sizes.
namespace ModalMetrics
{
    constexpr float fontSize = 16.0f;
    constexpr int buttonWidth = 150;
    constexpr int buttonHeight = 48;
    constexpr int cardWidth = 150;
    constexpr int cardHeight = 48;
    constexpr int gap = 6;
}

// a text button's width for its own label (fit-content), so short words don't sit in oversized boxes
inline int fittedButtonWidth (juce::TextButton& b, int height = ModalMetrics::buttonHeight)
{
    return juce::jmax (72, b.getBestWidthForHeight (height) + 12);
}

// One card width for a whole grid: the widest card, capped so six cards still fit in a row with no x overflow.
inline int fixedCardWidth (int widestCard, int availableWidth, int gap = ModalMetrics::gap, int columns = 6)
{
    const int cap = juce::jmax (72, (availableWidth - (columns - 1) * gap) / juce::jmax (1, columns));
    return juce::jmin (juce::jmax (72, widestCard), cap);
}

// a dialog's content that knows how tall it is at a width: the dialog is sized round it, so it has no empty space and
// nothing is cut off. Taller than the screen, the dialog takes the screen and the content scrolls (or shrinks)
struct FitsContent
{
    virtual ~FitsContent() = default;
    virtual int heightForWidth (int width) = 0;
    // optional: the width the content actually needs (0 = use the dialog's default width)
    virtual int preferredWidth() { return 0; }
};

// Every dialog in the app: a dimmed backdrop over the main window and a dark rounded panel,
// the same look as the plugin picker and chain browser. The bold X at the top right, Esc or a
// click outside = cancel; Enter = the primary button. An overlay deletes itself when closed.
class Overlay : public juce::Component, private juce::KeyListener
{
public:
    static void setHost (juce::Component* host);
    // AI/tool work: apply actions without opening any dialog or editor window
    static void setSilent (bool on);
    static void setAllowAboveChat (bool on);   // an explicit user request may open above the chat
    static juce::Component* host();   // the main window's content (menus open inside it in touch mode)
    // Android: the strips the status and navigation bars cover; dialogs (and the picker, chains) stay between them
    static void setSafeInsets (juce::BorderSize<int> insets);
    static juce::Rectangle<int> hostArea();   // the host's bounds without those strips

    // A panel around any component (audio settings, plugin list, matrix...).
    static Overlay* panel (const juce::String& title, std::unique_ptr<juce::Component> content, int width, int height);
    // actionLabel empty: just OK; otherwise an extra button that runs its action before closing
    static void message (const juce::String& title, const juce::String& text,
                         const juce::String& actionLabel = {}, std::function<void()> action = {});
    // done (index of the button clicked), or -1 when cancelled
    static void confirm (const juce::String& title, const juce::String& text, const juce::StringArray& buttons,
                         std::function<void (int)> done);
    static void prompt (const juce::String& title, const juce::String& initial, const juce::String& okLabel,
                        std::function<void (juce::String)> done);
    // touch mode's prompt: big buttons, one per option, no keyboard; done (the option tapped)
    static void choose (const juce::String& title, const juce::StringArray& options, const juce::String& current,
                        std::function<void (juce::String)> done);

    void addButton (const juce::String& text, bool primary, std::function<void()> action);   // runs action, then closes
    void setFillScreen() { fillScreen = true; resized(); repaint(); }   // the panel takes the whole window
    void setContentOnly() { contentOnly = true; resized(); repaint(); }   // no title bar/close: the content owns the panel
    void setAlignTop() { alignTop = true; resized(); repaint(); }        // near the top: a keyboard won't cover it
    void setGlueTop() { glueTop = true; resized(); repaint(); }          // the panel starts at the window's top edge
    void setTabsChrome() { tabsChrome = true; resized(); repaint(); }    // minimal padding, flat upper corners, compact title
    void setPanelTop (int y) { forcedTop = y; resized(); repaint(); }    // keep a plugin modal below the tab modal
    juce::Rectangle<int> panelBounds() const { return panelArea; }
    void setHeader (juce::Component* c, bool atRight = false) { header = c; headerAtRight = atRight; addAndMakeVisible (c); resized(); }   // shown in the title bar (not owned)
    void close();
    void setPanelSize (int width, int height);   // e.g. when a plugin editor resizes itself
    // only the panel takes clicks: the app behind stays usable (another insert can be clicked while an editor is open)
    void setPanelOnlyHits() { panelOnlyHits = true; }
    std::function<void()> onCancel;
    juce::String hint;   // optional grey text in the title bar, left of the X (e.g. capture progress)
    const juce::String& titleText() const { return title; }   // automation/state inspection

    // the close X every panel has (also used by the plugin picker and chain browser)
    static juce::Rectangle<int> closeBox (juce::Rectangle<int> panel) { return { panel.getRight() - 44, panel.getY() + 6, 32, 32 }; }
    juce::Rectangle<int> currentCloseBox() const { return tabsChrome ? juce::Rectangle<int> (panelArea.getRight() - 28, panelArea.getY() + 2, 24, 24)
                                                                    : closeBox (panelArea); }
    static void drawClose (juce::Graphics&, juce::Rectangle<int> box, bool hover);

    void paint (juce::Graphics&) override;
    void resized() override;
    void parentSizeChanged() override;   // the window turned or resized: the overlay keeps covering it
    void mouseDown (const juce::MouseEvent&) override;
    bool hitTest (int x, int y) override;   // panelOnlyHits: only the panel takes clicks

private:
    Overlay (const juce::String& title, std::unique_ptr<juce::Component> content, int width, int height);
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void cancel();
    static Overlay* open (Overlay*);

    juce::String title;
    std::unique_ptr<juce::Component> content;
    juce::OwnedArray<juce::TextButton> buttons;
    int primary = -1, panelW, panelH;
    bool fillScreen = false, alignTop = false, glueTop = false, headerAtRight = false;
    bool tabsChrome = false;   // insert tabs: almost no chrome, flush to the top
    int forcedTop = -1;        // a plugin modal that must sit below another panel
    bool compact = false;   // a short question or message: its own size, also in touch mode
    bool contentOnly = false;   // no title bar/close: the content fills the panel (a streamed plugin window)
    juce::Component* header = nullptr;
    juce::Rectangle<int> panelArea, titleArea;   // titleArea: where the title fits, left of any header
    bool closing = false, closeHover = false;
    bool panelOnlyHits = false;   // a plugin editor: only the panel takes clicks, the app behind stays usable
    void mouseMove (const juce::MouseEvent&) override;
};
