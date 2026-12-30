#include "Rack.h"
#include "BuiltinPlugins.h"
#include "HardwarePanel.h"
#include "Touch.h"
#include "Overlay.h"
#include "BinaryData.h"
#if JUCE_ANDROID
 #include <juce_opengl/juce_opengl.h>
 #include <jni.h>
namespace juce { JNIEnv* getEnv() noexcept; }
#endif
#if JUCE_WINDOWS
void keepWindowsAwake();   // KeepAwakeWin.cpp
void lrStartSplash();      // SplashWin.cpp (its own thread, so the spinner keeps turning)
void lrStopSplash();
#endif

// the device stays fully awake while LiveRig runs, so audio never stalls on a sleeping CPU or a dimmed screen.
// Windows: no sleep, no screen blanking, no power throttling. Android: the screen stays on, and a partial wake lock
// keeps the CPU running even with the screen off (the direct USB driver streams on a thread of its own, which
// Android's audio system doesn't hold awake)
static void keepDeviceAwake()
{
   #if JUCE_WINDOWS
    keepWindowsAwake();
   #elif JUCE_ANDROID
    juce::Desktop::getInstance().setScreenSaverEnabled (false);   // FLAG_KEEP_SCREEN_ON on the window
    static jobject wakeLock = nullptr;
    if (wakeLock != nullptr) return;
    auto* e = juce::getEnv();
    jclass at = e->FindClass ("android/app/ActivityThread");
    jobject app = e->CallStaticObjectMethod (at, e->GetStaticMethodID (at, "currentApplication", "()Landroid/app/Application;"));
    e->DeleteLocalRef (at);
    if (app == nullptr) return;
    jclass ac = e->GetObjectClass (app);
    jstring power = e->NewStringUTF ("power");
    jobject pm = e->CallObjectMethod (app, e->GetMethodID (ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;"), power);
    e->DeleteLocalRef (power);
    e->DeleteLocalRef (ac);
    e->DeleteLocalRef (app);
    if (pm == nullptr) return;
    jclass pc = e->GetObjectClass (pm);
    jstring tag = e->NewStringUTF ("LiveRig:audio");
    jobject lock = e->CallObjectMethod (pm, e->GetMethodID (pc, "newWakeLock", "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;"), (jint) 1 /* PARTIAL_WAKE_LOCK */, tag);
    e->DeleteLocalRef (tag);
    e->DeleteLocalRef (pc);
    e->DeleteLocalRef (pm);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return; }   // no WAKE_LOCK permission: the screen still stays on
    if (lock == nullptr) return;
    jclass lc = e->GetObjectClass (lock);
    e->CallVoidMethod (lock, e->GetMethodID (lc, "setReferenceCounted", "(Z)V"), (jboolean) false);
    e->CallVoidMethod (lock, e->GetMethodID (lc, "acquire", "()V"));
    e->DeleteLocalRef (lc);
    if (e->ExceptionCheck()) { e->ExceptionClear(); e->DeleteLocalRef (lock); return; }
    wakeLock = e->NewGlobalRef (lock);
    e->DeleteLocalRef (lock);
   #endif
}

using namespace juce;

// JUCE 8 draws Windows windows with Direct2D, which shows a frame at the monitor's vblank and won't even
// start the next one until the previous is on screen. A click's repaint (a button's pressed state, a menu
// highlight, an overlay opening) therefore lands two or three frames later: the small pause every click had.
// The software renderer has no such gate and can be flushed on demand (see InstantClicks below), so a click
// answers within a millisecond. CMakeLists makes every window start in it; this covers a JUCE checkout it
// could not patch (a local one, say), switching the main window after the fact.
static void useSoftwareRenderer (Component& window)
{
   #if JUCE_WINDOWS
    if (auto* peer = window.getPeer())
    {
        const auto engines = peer->getAvailableRenderingEngines();
        const auto software = engines.indexOf ("Software Renderer");
        if (software >= 0 && peer->getCurrentRenderingEngine() != software)
        {
            peer->setCurrentRenderingEngine (software);   // the new backend starts with nothing drawn
            window.repaint();
            peer->performAnyPendingRepaintsNow();
        }
    }
   #else
    ignoreUnused (window);
   #endif
}

// Paints what a click just changed before the next vblank: JUCE calls the global mouse listeners after the
// component has handled the event, so its repaint is already queued when we get here.
class InstantClicks final : private MouseListener
{
public:
    InstantClicks() { Desktop::getInstance().addGlobalMouseListener (this); }
    ~InstantClicks() override { Desktop::getInstance().removeGlobalMouseListener (this); }

private:
    void mouseDown (const MouseEvent& e) override { flush (e); }
    void mouseUp   (const MouseEvent& e) override { flush (e); }

    static void flush (const MouseEvent& e)
    {
        if (auto* c = e.eventComponent)
            if (auto* peer = c->getPeer())
                peer->performAnyPendingRepaintsNow();
    }
};

class LiveRigLookAndFeel : public LookAndFeel_V4
{
public:
    // touch mode: a long list (buffer sizes, channels...) opens in columns that fit the screen, no scrolling
    PopupMenu::Options getOptionsForComboBoxPopupMenu (ComboBox& box, Label& label) override
    {
        auto o = LookAndFeel_V4::getOptionsForComboBoxPopupMenu (box, label);
        if (! touchUi()) return o;
        return o.withMinimumWidth (0).withMaximumNumColumns (8).withStandardItemHeight (40);
    }
    void getIdealPopupMenuItemSize (const String& t, bool separator, int standardHeight, int& w, int& h) override
    {
        LookAndFeel_V4::getIdealPopupMenuItemSize (t, separator, standardHeight, w, h);
        if (touchUi() && ! separator) h = jmax (h, 40);   // finger-sized rows
    }
    LiveRigLookAndFeel()
        : LookAndFeel_V4 ({ Palette::bar, Palette::bg, Palette::card, Palette::off, Palette::text, Palette::cardDim,
                            Palette::text, Palette::blue, Colours::white })
    {
        setColour (TextButton::buttonColourId, Palette::header);
        setColour (TextButton::textColourOffId, Palette::text);
        setColour (ComboBox::backgroundColourId, Palette::header);
        setColour (ComboBox::outlineColourId, Palette::border);
        setColour (PopupMenu::backgroundColourId, Palette::bar);
        setColour (PopupMenu::highlightedBackgroundColourId, Palette::blue.darker (0.3f));
        setColour (ScrollBar::thumbColourId, Palette::header);
        // selected text in every text field: a clear blue band with white text
        setColour (TextEditor::highlightColourId, Palette::blue.withAlpha (0.55f));
        setColour (TextEditor::highlightedTextColourId, Colours::white);
        setColour (CaretComponent::caretColourId, Palette::sel);
    }

    // A menu is a window of its own by default: Windows creates it, then composites it two or three frames
    // later -- the pause noticed when clicking a button that opens one. Drawn inside the app's window it is
    // painted with everything else and is on screen in one frame. A plugin's own native window sits above
    // anything the app paints, so while one is open menus keep their own window; on a phone they always open
    // inside (the app is the whole screen).
    Component* getParentComponentForMenuOptions (const PopupMenu::Options& options) override
    {
        if (options.getParentComponent() == nullptr)
        {
            bool editorOnScreen = false;
            if (auto* mc = dynamic_cast<MainComponent*> (Overlay::host()))
                editorOnScreen = mc->hasOpenEditor();
            if ((touchUi() || ! editorOnScreen))
                if (auto* host = Overlay::host()) return host;
        }
        return LookAndFeel_V4::getParentComponentForMenuOptions (options);
    }

    // one corner radius for every standard control: buttons, combo boxes, fields, scrollbars, tick boxes.
    // Custom-painted cards already use their own rounded rectangles.
    static constexpr float corner = 6.0f;

    void drawButtonBackground (Graphics& g, Button& b, const Colour& backgroundColour,
                               bool highlighted, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        auto bg = backgroundColour;
        if (down) bg = bg.darker (0.12f);
        else if (highlighted) bg = bg.brighter (0.07f);
        if (! b.isEnabled()) bg = bg.withMultipliedAlpha (0.55f);
        g.setColour (bg);
        g.fillRoundedRectangle (r, corner);
        g.setColour ((b.getToggleState() ? b.findColour (TextButton::buttonOnColourId) : bg.darker (0.22f)).withAlpha (0.9f));
        g.drawRoundedRectangle (r, corner, 1.0f);
    }

    void drawComboBox (Graphics& g, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH, ComboBox& box) override
    {
        auto r = Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
        g.setColour (box.findColour (ComboBox::backgroundColourId).brighter (isButtonDown ? 0.10f : 0.0f));
        g.fillRoundedRectangle (r, corner);
        g.setColour (box.findColour (ComboBox::outlineColourId));
        g.drawRoundedRectangle (r, corner, 1.0f);
        Path arrow;
        const auto c = Rectangle<int> (buttonX, buttonY, buttonW, buttonH).toFloat().getCentre();
        arrow.addTriangle (c.x - 4.0f, c.y - 2.0f, c.x + 4.0f, c.y - 2.0f, c.x, c.y + 3.0f);
        g.setColour (box.findColour (ComboBox::arrowColourId).withAlpha (box.isEnabled() ? 0.9f : 0.4f));
        g.fillPath (arrow);
    }

    void fillTextEditorBackground (Graphics& g, int width, int height, TextEditor& ed) override
    {
        g.setColour (ed.findColour (TextEditor::backgroundColourId));
        g.fillRoundedRectangle (Rectangle<float> (0.5f, 0.5f, (float) width - 1.0f, (float) height - 1.0f), corner);
    }

    void drawTextEditorOutline (Graphics& g, int width, int height, TextEditor& ed) override
    {
        const bool focused = ed.hasKeyboardFocus (true);
        g.setColour (ed.findColour (focused ? TextEditor::focusedOutlineColourId : TextEditor::outlineColourId));
        g.drawRoundedRectangle (Rectangle<float> (0.5f, 0.5f, (float) width - 1.0f, (float) height - 1.0f), corner, focused ? 1.5f : 1.0f);
    }

    void drawScrollbar (Graphics& g, ScrollBar& bar, int x, int y, int width, int height,
                        bool vertical, int thumbStart, int thumbSize, bool over, bool down) override
    {
        g.setColour (bar.findColour (ScrollBar::backgroundColourId));
        g.fillRoundedRectangle (Rectangle<int> (x, y, width, height).toFloat(), corner);
        const auto thumb = vertical ? Rectangle<int> (x + 1, thumbStart, width - 2, thumbSize)
                                    : Rectangle<int> (thumbStart, y + 1, thumbSize, height - 2);
        g.setColour (bar.findColour (ScrollBar::thumbColourId).brighter (over || down ? 0.18f : 0.0f));
        g.fillRoundedRectangle (thumb.toFloat(), jmin (corner, (float) jmin (thumb.getWidth(), thumb.getHeight()) * 0.5f));
    }

    void drawToggleButton (Graphics& g, ToggleButton& t, bool over, bool) override
    {
        auto r = t.getLocalBounds();
        const int box = jmin (20, jmax (12, r.getHeight() - 4));
        const auto tick = Rectangle<int> (r.getX() + 2, r.getCentreY() - box / 2, box, box);
        g.setColour (t.findColour (ToggleButton::tickColourId).withAlpha (0.16f));
        g.fillRoundedRectangle (tick.toFloat(), 4.0f);
        g.setColour (t.findColour (t.getToggleState() ? ToggleButton::tickColourId : ToggleButton::textColourId)
                       .withAlpha (t.getToggleState() ? 1.0f : 0.55f));
        g.drawRoundedRectangle (tick.toFloat().reduced (0.5f), 4.0f, 1.0f);
        if (t.getToggleState())
        {
            g.setColour (t.findColour (ToggleButton::tickColourId));
            Path check;
            check.startNewSubPath ((float) tick.getX() + 4.0f, (float) tick.getCentreY());
            check.lineTo ((float) tick.getCentreX() - 1.0f, (float) tick.getBottom() - 5.0f);
            check.lineTo ((float) tick.getRight() - 4.0f, (float) tick.getY() + 5.0f);
            g.strokePath (check, PathStrokeType (2.0f, PathStrokeType::curved, PathStrokeType::rounded));
        }
        g.setColour (t.findColour (ToggleButton::textColourId).withAlpha (t.isEnabled() ? 1.0f : 0.5f));
        g.setFont (FontOptions (jmin (16.0f, (float) r.getHeight() * 0.6f)));
        auto text = r.withTrimmedLeft (box + 8);
        g.drawFittedText (t.getButtonText(), text, Justification::centredLeft, 2, 0.8f);
    }

    // button labels: a label that doesn't fit is narrowed a little (down to 75%) before it ends in "..."
    void drawButtonText (Graphics& g, TextButton& b, bool, bool) override
    {
        const auto font = getTextButtonFont (b, b.getHeight());
        g.setFont (font);
        g.setColour (b.findColour (b.getToggleState() ? TextButton::textColourOnId : TextButton::textColourOffId)
                         .withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f));
        const int corner = jmin (b.getHeight(), b.getWidth()) / 2;
        const int fontHeight = roundToInt (font.getHeight() * 0.6f);
        const int left = jmin (fontHeight, 2 + corner / (b.isConnectedOnLeft() ? 4 : 2));
        const int right = jmin (fontHeight, 2 + corner / (b.isConnectedOnRight() ? 4 : 2));
        g.drawFittedText (b.getButtonText(), left, 0, b.getWidth() - left - right, b.getHeight(), Justification::centred, 1, 0.75f);
    }
};

class MainWindow : public DocumentWindow
{
public:
    MainWindow (Engine& engine)
        : DocumentWindow ("LiveRig Host", Palette::bg, DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        content = new MainComponent (engine);
        setContentOwned (content, false);
        setResizable (true, false);
       #if JUCE_ANDROID
        Desktop::getInstance().setOrientationsEnabled (Desktop::rotatedClockwise | Desktop::rotatedAntiClockwise);   // landscape only, either way round
       #else
        setResizeLimits (800, 400, 10000, 10000);
       #endif
        centreWithSize (1800, 1000);
        setVisible (true);
        setFullScreen (true);   // maximised
       #if JUCE_ANDROID
        // draw the whole UI on the GPU: scrolling the rack and the picker becomes a texture blit
        openGL.setComponentPaintingEnabled (true);
        openGL.setContinuousRepainting (false);
        openGL.attachTo (*this);
        // controlled from another device: no GPU drawing at all (one still screen, drawn once)
        content->onHalt = [this] (bool halted) { if (halted) openGL.detach(); else openGL.attachTo (*this); };
        lightSystemBarIcons (*this);   // full screen: the status and navigation bars hidden
        Timer::callAfterDelay (600, [safe = SafePointer<Component> (this)] { if (safe != nullptr) lightSystemBarIcons (*safe); });   // again once it's up
        barsKeeper.window = this;
        barsKeeper.startTimer (3000);   // and now and then: a keyboard or a system dialog brings the bars back
       #endif
        // the first panel drawn pays for loading the panels' fonts (on Android, a scan of the system's font folder)
        // and their drawing caches: done once, off screen, while the app sits idle after starting, so the first
        // insert opened shows at once
        Timer::callAfterDelay (1500, []
        {
            PluginDescription d;
            for (auto& id : { "LiveRig:EQ7" })
            {
                d.fileOrIdentifier = id;
                LiveRigPluginFormat::still (d, 320);
            }
            // and the text engine itself: the first time anything shapes a line (HarfBuzz, the typefaces) it
            // takes close to a second on some machines, which used to land on whichever dialog that measured
            // or drew text first -- the About panel, the audio settings, the plugin list. Paid here instead.
            GlyphArrangement ga;
            ga.addJustifiedText (Font (FontOptions (13.0f)), "prewarm 0123456789", 0.0f, 0.0f, 320.0f, Justification::topLeft);
            AttributedString as;
            as.append ("prewarm 0123456789", FontOptions (14.0f), Palette::text);
            TextLayout layout;
            layout.createLayout (as, 320.0f);
            TextLayout bold;
            AttributedString asb;
            asb.append ("prewarm 0123456789", FontOptions (12.5f, Font::bold), Palette::text);
            bold.createLayout (asb, 320.0f);
        });
    }
   #if JUCE_ANDROID
    ~MainWindow() override { openGL.detach(); }

    // the status and navigation bars are hidden; asking to hide them again while they are hidden replays the
    // hide animation (the bar flickers in and out), so only ask when they are actually showing
    static bool systemBarsAreShowing (JNIEnv* env, jobject view, jclass viewClass, jint bars)
    {
        jobject insets = env->CallObjectMethod (view, env->GetMethodID (viewClass, "getRootWindowInsets", "()Landroid/view/WindowInsets;"));
        if (env->ExceptionCheck()) { env->ExceptionClear(); return true; }
        if (insets == nullptr) return true;
        jclass ic = env->GetObjectClass (insets);
        jmethodID isVisible = env->GetMethodID (ic, "isVisible", "(I)Z");
        bool showing = true;
        if (isVisible != nullptr && ! env->ExceptionCheck())
            showing = env->CallBooleanMethod (insets, isVisible, bars) == JNI_TRUE;
        if (env->ExceptionCheck()) { env->ExceptionClear(); showing = true; }
        env->DeleteLocalRef (ic);
        env->DeleteLocalRef (insets);
        return showing;
    }
    // the status bar's and navigation bar's icons light (the app paints dark under them), whatever the phone's theme;
    // through the window's own view (its peer's native handle)
    static void lightSystemBarIcons (Component& c)
    {
        auto* peer = c.getPeer();
        if (peer == nullptr) return;
        auto view = (jobject) peer->getNativeHandle();
        if (view == nullptr) return;
        auto* env = getEnv();
        jclass version = env->FindClass ("android/os/Build$VERSION");
        const int sdk = env->GetStaticIntField (version, env->GetStaticFieldID (version, "SDK_INT", "I"));
        env->DeleteLocalRef (version);
        jclass vc = env->GetObjectClass (view);
        if (sdk >= 30)
        {
            jobject controller = env->CallObjectMethod (view, env->GetMethodID (vc, "getWindowInsetsController", "()Landroid/view/WindowInsetsController;"));
            if (controller != nullptr)
            {
                jclass cc = env->GetObjectClass (controller);
                constexpr jint lightStatus = 8, lightNavigation = 16;   // APPEARANCE_LIGHT_STATUS_BARS / _NAVIGATION_BARS
                env->CallVoidMethod (controller, env->GetMethodID (cc, "setSystemBarsAppearance", "(II)V"), (jint) 0, lightStatus | lightNavigation);
                // hidden: WindowInsets.Type.systemBars(), shown for a moment by a swipe from the edge
                jclass types = env->FindClass ("android/view/WindowInsets$Type");
                const jint bars = env->CallStaticIntMethod (types, env->GetStaticMethodID (types, "systemBars", "()I"));
                env->DeleteLocalRef (types);
                env->CallVoidMethod (controller, env->GetMethodID (cc, "setSystemBarsBehavior", "(I)V"), (jint) 2);   // BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                env->CallVoidMethod (controller, env->GetMethodID (cc, "hide", "(I)V"), bars);   // always: full screen
                env->DeleteLocalRef (cc);
                env->DeleteLocalRef (controller);
            }
        }
        else
        {
            const jint flags = env->CallIntMethod (view, env->GetMethodID (vc, "getSystemUiVisibility", "()I"));
            constexpr jint lightStatus = 0x2000, lightNavigation = 0x10;   // SYSTEM_UI_FLAG_LIGHT_STATUS_BAR / _NAVIGATION_BAR
            constexpr jint immersive = 0x1000 | 0x0004 | 0x0002 | 0x0100 | 0x0200 | 0x0400;   // IMMERSIVE_STICKY, FULLSCREEN, HIDE_NAVIGATION, LAYOUT_*
            if ((flags & immersive) != immersive)   // already hidden: re-applying flashes the bar
                env->CallVoidMethod (view, env->GetMethodID (vc, "setSystemUiVisibility", "(I)V"), (flags & ~(lightStatus | lightNavigation)) | immersive);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef (vc);
    }
    juce::OpenGLContext openGL;
    struct BarsKeeper : juce::Timer { juce::Component* window = nullptr; void timerCallback() override { if (window != nullptr) lightSystemBarIcons (*window); } } barsKeeper;
   #endif

    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }

    MainComponent* content = nullptr;
};

// A small borderless window shown while the engine, plugins and UI are built. It covers the wait with the
// app's mark and an endless spinner instead of a blank desktop.
class SplashComponent : public Component, private Timer
{
public:
    explicit SplashComponent (Rectangle<int> area)
    {
        setBounds (area);
        setOpaque (true);
        setAlwaysOnTop (true);
        startTimerHz (30);
    }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds();
        g.fillAll (Palette::bg);
        const auto bgImage = ImageCache::getFromMemory (BinaryData::splash_audio_png,
                                                        BinaryData::splash_audio_pngSize);
        if (bgImage.isValid())
        {
            g.drawImage (bgImage, r.toFloat(), RectanglePlacement::fillDestination);
            g.setColour (Palette::bg.withAlpha (0.42f));
            g.fillAll();
        }
        g.setColour (Palette::border);
        g.drawRect (r, 1);
        g.setColour (Palette::blue);
        g.setFont (FontOptions (jmin (34.0f, r.getHeight() * 0.12f), Font::bold));
        g.drawText ("LIVERIG", r.removeFromTop (jmax (48, r.getHeight() / 3)), Justification::centred, false);
        const float size = (float) jlimit (24, 60, r.getHeight() / 6);
        const auto centre = r.removeFromTop (roundToInt (size * 2.4f)).toFloat().getCentre();
        Path bg;
        bg.addCentredArc (centre.x, centre.y, size * 0.5f, size * 0.5f, 0.0f, 0.0f, MathConstants<float>::twoPi, true);
        g.setColour (Palette::card);
        g.strokePath (bg, PathStrokeType (4.0f));
        Path arc;
        arc.addCentredArc (centre.x, centre.y, size * 0.5f, size * 0.5f, 0.0f, angle,
                           angle + 1.8f, true);
        g.setColour (Palette::blue);
        g.strokePath (arc, PathStrokeType (4.0f, PathStrokeType::curved, PathStrokeType::rounded));
        g.setColour (Palette::dim);
        g.setFont (FontOptions (14.0f));
        g.drawText ("Carregando...", r.removeFromTop (24), Justification::centred, false);
        credit = getLocalBounds().removeFromBottom (24);
        g.setColour (Palette::blue);
        g.setFont (FontOptions (11.5f));
        g.drawText ("criado por Lucas Silva  -  Instagram: @lucas.silva.audio",
                    credit, Justification::centred, false);
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (credit.contains (e.getPosition()))
            URL ("https://www.instagram.com/lucas.silva.audio").launchInDefaultBrowser();
    }
private:
    void timerCallback() override { angle += 0.16f; repaint(); }
    float angle = 0.0f;
    Rectangle<int> credit;
};

class LiveRigApp : public JUCEApplication
{
public:
    const String getApplicationName() override { return "LiveRig Host"; }
    const String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    // --manual-shots runs beside the user's own instance, on its own data folder
    bool moreThanOneInstanceAllowed() override { return getCommandLineParameters().contains ("--manual-shots") || getCommandLineParameters().contains ("--test-builtins") || getCommandLineParameters().contains ("--test-recorder") || getCommandLineParameters().contains ("--render-controls") || getCommandLineParameters().contains ("--remote-host") || getCommandLineParameters().contains ("--test-link") || getCommandLineParameters().contains ("--editor-frames") || getCommandLineParameters().contains ("--remote-shots") || getCommandLineParameters().contains ("--control"); }

    void initialise (const String& commandLine) override
    {
        if (getCommandLineParameterArray().contains ("--tablet"))
            touchUi() = true;   // preview Android's touch mode on the PC
       #if JUCE_ANDROID
        // 9" 1340 x 800 class devices report mdpi: scale the whole UI up for touch, a little less on screens
        // whose density already makes the logical UI larger
        if (auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
            Desktop::getInstance().setGlobalScaleFactor (jlimit (0.7f, 1.0f, 0.75f * (float) d->scale));
       #endif
        // --render-controls <folder>: every panel control alone in its states (PNG) and catalog.json, then quit
        if (const auto args = getCommandLineParameterArray(); args.contains ("--render-controls") && args.indexOf ("--render-controls") + 1 < args.size())
        {
            hw::exportCatalog (File (args[args.indexOf ("--render-controls") + 1].unquoted()));
            quit();
            return;
        }
        // --test-recorder <folder>: record from a thread standing in for the audio callback, read the files back, quit
        if (const auto args = getCommandLineParameterArray(); args.contains ("--test-recorder") && args.indexOf ("--test-recorder") + 1 < args.size())
        {
            setApplicationReturnValue (Recorder::selfTest (File (args[args.indexOf ("--test-recorder") + 1].unquoted())));
            quit();
            return;
        }
        // --test-builtins <folder>: check every built-in plugin, write the panels and a report, and quit
        if (const auto args = getCommandLineParameterArray(); args.contains ("--test-builtins") && args.indexOf ("--test-builtins") + 1 < args.size())
        {
            setApplicationReturnValue (LiveRigPluginFormat::selfTest (File (args[args.indexOf ("--test-builtins") + 1].unquoted())));
            quit();
            return;
        }
        LookAndFeel::setDefaultLookAndFeel (&lnf);
        // text never gets squeezed to fit: what doesn't fit ends in "..."
        Font::setDefaultMinimumHorizontalScaleFactor (1.0f);

        // pt-BR for JUCE's own panels (audio settings, plugin list); the app's strings are written in Portuguese
        LocalisedStrings::setCurrentMappings (new LocalisedStrings (String::fromUTF8 (R"PT(language: Portuguese (Brazil)
countries: br

"Audio device type:" = "Tipo de dispositivo:"
"Device:" = "Dispositivo:"
"Output:" = "Saída:"
"Input:" = "Entrada:"
"Test" = "Testar"
"Testing" = "Testando"
"Plays a test tone" = "Toca um tom de teste"
"Control Panel" = "Painel de controle"
"Opens the device's own control panel" = "Abre o painel de controle do próprio dispositivo"
"Reset Device" = "Reiniciar dispositivo"
"Resets the audio interface - sometimes needed after changing a device's properties in its custom control panel" = "Reinicia a interface de áudio - às vezes necessário após mudar propriedades no painel do dispositivo"
"Active output channels:" = "Canais de saída ativos:"
"Active input channels:" = "Canais de entrada ativos:"
"Sample rate:" = "Taxa de amostragem:"
"Audio buffer size:" = "Tamanho do buffer:"
"Show advanced settings..." = "Mostrar configurações avançadas..."
"(no audio output channels found)" = "(nenhum canal de saída encontrado)"
"(no audio input channels found)" = "(nenhum canal de entrada encontrado)"
"Error when trying to open audio device!" = "Erro ao abrir o dispositivo de áudio!"
"Active MIDI inputs:" = "Entradas MIDI ativas:"
"MIDI Output:" = "Saída MIDI:"
"No MIDI inputs available" = "Nenhuma entrada MIDI disponível"
"none" = "nenhum"
"Name" = "Nome"
"Format" = "Formato"
"Category" = "Categoria"
"Manufacturer" = "Fabricante"
"Description" = "Descrição"
"Options..." = "Opções..."
"Clear list" = "Limpar lista"
"Remove selected plug-in from list" = "Remover plugin selecionado da lista"
"Remove plug-in from list" = "Remover plugin da lista"
"Remove any plug-ins whose files no longer exist" = "Remover plugins cujos arquivos não existem mais"
"Show folder containing selected plug-in" = "Mostrar pasta do plugin selecionado"
"Show folder containing plug-in" = "Mostrar pasta do plugin"
"Scan for new or updated XFMTX plug-ins" = "Procurar plugins XFMTX novos ou atualizados"
"Remove all XFMTX plug-ins" = "Remover todos os plugins XFMTX"
"Select folders to scan..." = "Selecionar pastas para procurar..."
"Scan" = "Procurar"
"Cancel" = "Cancelar"
"OK" = "OK"
"Scanning for plug-ins..." = "Procurando plugins..."
"Searching for all possible plug-in files..." = "Buscando todos os arquivos de plugin..."
"Plugin Scanning" = "Busca de plugins"
"Scan complete" = "Busca concluída"
"Add a folder..." = "Adicionar pasta..."
"change..." = "alterar..."
"Change folder..." = "Alterar pasta..."
"Deactivated after failing to initialise correctly" = "Desativado após falhar ao inicializar"
"The following files appeared to be plugin files, but failed to load correctly" = "Os arquivos a seguir parecem ser plugins, mas não carregaram corretamente"
"The following files encountered fatal errors during validation" = "Os arquivos a seguir tiveram erros fatais na validação"
)PT"), false));
        // splash screen while the engine, plugin list and UI are built (built-in test modes stay headless)
        const auto startupArgs = getCommandLineParameterArray();
        if (startupArgs.contains ("--control"))
            MainComponent::skipAutosave = true;   // an automation run must not overwrite the user's last take
        const bool headless = startupArgs.contains ("--manual-shots") || startupArgs.contains ("--test-builtins")
                           || startupArgs.contains ("--test-recorder") || startupArgs.contains ("--render-controls")
                           || startupArgs.contains ("--remote-host") || startupArgs.contains ("--test-link")
                           || startupArgs.contains ("--remote-shots") || startupArgs.contains ("--editor-frames")
                           || startupArgs.contains ("--capture-stills") || startupArgs.contains ("--capture-all-stills")
                           || startupArgs.contains ("--test-stress");
       #if JUCE_WINDOWS
        const bool splashOn = ! headless;
        if (splashOn) lrStartSplash();
       #else
        std::unique_ptr<SplashComponent> splash;
        if (! headless)
            if (auto* display = Desktop::getInstance().getDisplays().getPrimaryDisplay())
            {
                const auto area = display->userArea;
                const int w = jmax (360, area.getWidth() * 2 / 5), h = jmax (240, area.getHeight() * 2 / 5);
                splash = std::make_unique<SplashComponent> (Rectangle<int> (0, 0, w, h).withCentre (area.getCentre()));
                splash->addToDesktop (0);
                splash->setVisible (true);
                splash->toFront (true);
                splash->repaint();
                if (auto* peer = splash->getPeer()) peer->performAnyPendingRepaintsNow();
            }
       #endif

        engine = std::make_unique<Engine>();
        // open the last session used (its autosave snapshot); a first run starts with only the master bus
        StringArray startupErrors;
        const auto lastRig = engine->dataDir.getChildFile ("last.liverig");
        if (auto lastXml = parseXML (lastRig))
            engine->loadRig (*lastXml, startupErrors);
        else
            engine->loadRig (XmlElement ("LIVERIG"), startupErrors);

        window = std::make_unique<MainWindow> (*engine);
        useSoftwareRenderer (*window);
        instantClicks = std::make_unique<InstantClicks>();
        keepDeviceAwake();
       #if JUCE_ANDROID
        Timer::callAfterDelay (800, [] { Desktop::getInstance().setScreenSaverEnabled (true); Desktop::getInstance().setScreenSaverEnabled (false); });   // again once the window is up
       #endif

        // --scan           scan for plugins at startup

        // --scan           scan for plugins at startup
        // --open <name>    load the first known plugin whose name contains <name> on channel 1 and open it
        auto args = StringArray::fromTokens (commandLine, true);
        for (int i = 0; i < args.size(); ++i)
        {
            const auto a = args[i].unquoted();
            if (a == "--scan") window->content->openPluginManager (true);
            if (a == "--control")
            {
                int port = 8093;
                if (i + 1 < args.size() && args[i + 1].unquoted().containsOnly ("0123456789"))
                    port = args[++i].unquoted().getIntValue();
                if (! window->content->startAutomation (port))
                    Logger::outputDebugString ("LiveRig: could not open the automation port " + String (port));
            }
            if (a == "--session" && i + 1 < args.size()) window->content->openSessionFile (File (args[++i].unquoted()));
            if (a == "--stress" && i + 1 < args.size()) window->content->runStress (File (args[++i].unquoted()));
            if (a == "--test-stress" && i + 1 < args.size())   // the Stress button without its dialogs: the result to a file, then quit
            {
                const File out (args[++i].unquoted());
                auto* mc = window->content;
                mc->stressReport = [out] (const String& t) { out.replaceWithText (t); JUCEApplication::getInstance()->systemRequestedQuit(); };
                Timer::callAfterDelay (3000, [safe = Component::SafePointer<Component> (mc), mc] { if (safe != nullptr) mc->stressButton(); });
            }
            if (a == "--remote-host")   // controllable on 127.0.0.1 (tests); --remote-dump <file>
            {
                const auto di = args.indexOf ("--remote-dump");
                const File dump = di >= 0 && di + 1 < args.size() ? File (args[di + 1].unquoted()) : File();
                window->content->hostForTest (dump);
            }
            if (a == "--editor-frames" && i + 3 < args.size())   // plugin windows opening and closing, frame by frame
            {
                const File out (args[i + 1].unquoted());
                const auto p1 = args[i + 2].unquoted(), p2 = args[i + 3].unquoted();
                i += 3;
                Timer::callAfterDelay (3000, [out, p1, p2, safe = Component::SafePointer<MainComponent> (window->content)] { if (safe != nullptr) safe->recordEditorFrames (out, p1, p2); });
            }
            if (a == "--remote-shots" && i + 1 < args.size())   // the remote dialog in its states, to PNGs
            {
                const File out (args[++i].unquoted());
                Timer::callAfterDelay (1500, [out, safe = Component::SafePointer<MainComponent> (window->content)] { if (safe != nullptr) safe->remoteShots (out); });
            }
            if (a == "--test-link" && i + 1 < args.size())   // control the --remote-host instance as a user would; the report to a file
            {
                const File out (args[++i].unquoted());
                Timer::callAfterDelay (1500, [out, safe = Component::SafePointer<MainComponent> (window->content)] { if (safe != nullptr) safe->testLink (out); });
            }
            if (a == "--capture-stills") window->content->captureStills (args.contains ("--quit"));
            if (a == "--capture-all-stills" && i + 1 < args.size()) window->content->captureAllStills (File (args[++i].unquoted()));
            if (a == "--open" && i + 1 < args.size()) window->content->openStartupPlugin (args[++i].unquoted());
            if (a == "--manual-shots" && i + 1 < args.size()) window->content->manualShots (File (args[++i].unquoted()));
            if (a == "--tablet")   // a 9" 1340 x 800 touch tablet in landscape, at the Android UI scale
            {
                Desktop::getInstance().setGlobalScaleFactor (0.75f);
                window->setFullScreen (false);
                window->setResizeLimits (300, 300, 10000, 10000);
                window->setContentComponentSize (1005, 600);   // 1340 x 800 at 0.75
            }
        }
        const auto startupFlag = engine->dataDir.getChildFile ("startup.txt");
        const bool showDashboard = ! headless && ! startupArgs.contains ("--control") && ! startupArgs.contains ("--session")
                                   && ! startupArgs.contains ("--open")
                                   && (! startupFlag.existsAsFile() || startupFlag.loadFileAsString().trim() != "0");
        if (showDashboard)
            Timer::callAfterDelay (450, [safe = Component::SafePointer<MainComponent> (window->content)]
            {
                if (safe != nullptr) safe->showStartupDashboard();
            });
       #if JUCE_WINDOWS
        if (splashOn) lrStopSplash();   // the main window is up and initialised
        if (window != nullptr)
        {
            window->setMinimised (false);
            window->setVisible (true);
            window->toFront (true);
        }
       #else
        splash.reset();
       #endif
    }

    void saveState()
    {
        if (engine != nullptr && ! MainComponent::skipAutosave)
        {
            engine->saveRig()->writeTo (engine->dataDir.getChildFile ("last.liverig"));
            engine->saveSettings();
        }
    }

    // Android may stop the app without calling shutdown(): save whenever it goes to the background
    void suspended() override { saveState(); }

    // Android back button: close the top-most dialog/channel screen first; otherwise the normal app behaviour
    bool backButtonPressed() override
    {
        PopupMenu::dismissAllActiveMenus();
        if (auto* host = Overlay::host())
            for (int i = host->getNumChildComponents(); --i >= 0;)
                if (auto* overlay = dynamic_cast<Overlay*> (host->getChildComponent (i));
                    overlay != nullptr && overlay->isVisible())
                {
                    overlay->close();
                    return true;
                }
        return JUCEApplication::backButtonPressed();
    }

    void shutdown() override
    {
        saveState();
        instantClicks.reset();
        window.reset();   // closes plugin editors before their plugins go
        engine.reset();
        LookAndFeel::setDefaultLookAndFeel (nullptr);
        LocalisedStrings::setCurrentMappings (nullptr);
    }

    void systemRequestedQuit() override { quit(); }

private:
    LiveRigLookAndFeel lnf;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<MainWindow> window;
    std::unique_ptr<InstantClicks> instantClicks;
};

START_JUCE_APPLICATION (LiveRigApp)
