// "Gravar": multitrack recording of the device's inputs. Where the files go, which inputs, and the transport
// (REC, STOP, the time). While a take runs, LiveRig stops all processing (Engine.cpp); see Recorder.h.
#include "Rack.h"
#include "Overlay.h"
#include "Touch.h"

#if JUCE_ANDROID
 #include <jni.h>
namespace juce { JNIEnv* getEnv() noexcept; }
#endif

using namespace juce;
using namespace Palette;

namespace
{
#if JUCE_ANDROID
//==============================================================================
// Android 11 and later: "All files access" lets the app write anywhere in the phone's storage (any folder picked);
// without it the app's own folder and the media folders (Music) are what it can use
int androidSdk()
{
    auto* e = getEnv();
    jclass v = e->FindClass ("android/os/Build$VERSION");
    const int sdk = e->GetStaticIntField (v, e->GetStaticFieldID (v, "SDK_INT", "I"));
    e->DeleteLocalRef (v);
    return sdk;
}

bool hasAllFilesAccess()
{
    if (androidSdk() < 30) return true;   // before Android 11 the storage permission covers it
    auto* e = getEnv();
    jclass env = e->FindClass ("android/os/Environment");
    const bool ok = e->CallStaticBooleanMethod (env, e->GetStaticMethodID (env, "isExternalStorageManager", "()Z"));
    if (e->ExceptionCheck()) e->ExceptionClear();
    e->DeleteLocalRef (env);
    return ok;
}

// the system page where the user turns "All files access" on for LiveRig
void openAllFilesSettings()
{
    auto* e = getEnv();
    jclass at = e->FindClass ("android/app/ActivityThread");
    jobject app = e->CallStaticObjectMethod (at, e->GetStaticMethodID (at, "currentApplication", "()Landroid/app/Application;"));
    jclass ctxc = e->GetObjectClass (app);
    auto pkg = (jstring) e->CallObjectMethod (app, e->GetMethodID (ctxc, "getPackageName", "()Ljava/lang/String;"));
    const char* p = e->GetStringUTFChars (pkg, nullptr);
    const String uriText = "package:" + String (p);
    e->ReleaseStringUTFChars (pkg, p);
    jclass uric = e->FindClass ("android/net/Uri");
    jstring us = e->NewStringUTF (uriText.toRawUTF8());
    jobject uri = e->CallStaticObjectMethod (uric, e->GetStaticMethodID (uric, "parse", "(Ljava/lang/String;)Landroid/net/Uri;"), us);
    jclass ic = e->FindClass ("android/content/Intent");
    jstring action = e->NewStringUTF ("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION");
    jobject intent = e->NewObject (ic, e->GetMethodID (ic, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V"), action, uri);
    jobject same = e->CallObjectMethod (intent, e->GetMethodID (ic, "addFlags", "(I)Landroid/content/Intent;"), (jint) 0x10000000);   // FLAG_ACTIVITY_NEW_TASK
    e->CallVoidMethod (app, e->GetMethodID (ctxc, "startActivity", "(Landroid/content/Intent;)V"), intent);
    if (e->ExceptionCheck()) e->ExceptionClear();
    for (jobject o : { same, intent, (jobject) action, (jobject) ic, uri, (jobject) us, (jobject) uric, (jobject) pkg, (jobject) ctxc, app, (jobject) at })
        if (o != nullptr) e->DeleteLocalRef (o);
}
#else
bool hasAllFilesAccess() { return true; }
void openAllFilesSettings() {}
#endif

// a folder picked on Android comes back as a document tree ("content://...tree/primary%3AMusic%2FTakes"):
// the same folder as a path, which the app can write to directly
File pathFromTree (const URL& u)
{
    const auto s = u.toString (false);
    if (! s.contains ("/tree/")) return {};
    const auto id = URL::removeEscapeChars (s.fromFirstOccurrenceOf ("/tree/", false, false).upToFirstOccurrenceOf ("/document/", false, false));
    const auto volume = id.upToFirstOccurrenceOf (":", false, false), rel = id.fromFirstOccurrenceOf (":", false, false);
    if (volume.isEmpty()) return {};
    return File (volume == "primary" ? String ("/storage/emulated/0") : "/storage/" + volume).getChildFile (rel);
}

File appFolder (Engine& e) { return e.dataDir.getChildFile ("Recordings"); }   // always writable

File defaultFolder (Engine& e)
{
   #if JUCE_ANDROID
    const auto music = File::getSpecialLocation (File::userMusicDirectory).getChildFile ("LiveRig");
    if (Recorder::canWriteTo (music)) return music;
    return appFolder (e);
   #else
    ignoreUnused (e);
    return File::getSpecialLocation (File::userMusicDirectory).getChildFile ("LiveRig Recordings");
   #endif
}

String clock (double seconds)
{
    const int s = (int) seconds;
    return String (s / 3600).paddedLeft ('0', 2) + ":" + String (s / 60 % 60).paddedLeft ('0', 2) + ":" + String (s % 60).paddedLeft ('0', 2);
}

String bytes (int64 b)
{
    return b >= (int64) 1 << 30 ? String ((double) b / (double) (1 << 30), 1) + " GB" : String ((double) b / (double) (1 << 20), 0) + " MB";
}

// REC (a red dot) and STOP (a square)
class TransportKey : public Button
{
public:
    TransportKey (const String& name, bool isRec) : Button (name), rec (isRec) {}
    bool lit = false;   // REC while recording
    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour ((lit ? red.withAlpha (0.25f) : card).brighter (over && isEnabled() ? 0.12f : 0.0f).darker (down ? 0.2f : 0.0f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (lit ? red : border);
        g.drawRoundedRectangle (r, 8.0f, lit ? 2.0f : 1.0f);
        // the icon and the word, centred together
        g.setFont (FontOptions (touchUi() ? 18.0f : 15.0f, Font::bold));
        const float d = jmin (r.getWidth(), r.getHeight()) * 0.4f;
        const float tw = GlyphArrangement::getStringWidth (g.getCurrentFont(), getName());
        const float x0 = r.getCentreX() - (d + 10.0f + tw) * 0.5f;
        auto icon = Rectangle<float> (d, d).withCentre ({ x0 + d * 0.5f, r.getCentreY() });
        g.setColour (! isEnabled() ? off : rec ? red : Palette::text);
        if (rec) g.fillEllipse (icon);
        else g.fillRoundedRectangle (icon.reduced (d * 0.06f), 2.0f);
        g.setColour (isEnabled() ? Palette::text : dim);
        g.drawText (getName(), Rectangle<float> (x0 + d + 10.0f, r.getY(), tw + 4.0f, r.getHeight()), Justification::centredLeft, false);
    }
private:
    bool rec;
};

// the inputs: a vertical channel each, tap to choose it; a vertical meter down the middle. Two bands of 32
// channels share the screen (64 visible); more than that scrolls sideways, never up or down
class InputGrid : public Component
{
public:
    struct Input { int index; String name; bool armed; float level = 0.0f; };
    std::vector<Input> inputs;
    bool locked = false;   // while recording
    std::function<void()> onChanged;
    static constexpr int gap = 4;
    static constexpr int rowsPerBand = 32;   // 32 channels side by side in a band
    static constexpr int bands = 2;          // two bands: 64 channels on the screen

    // two rows of vertical channels; the tiles fill the height exactly (no clipping) and the width is shared
    // by up to 32 per band, so 64 inputs fit without any scrolling
    void fitTo (int width, int height)
    {
        const int n = jmax (1, (int) inputs.size());
        onScreen = jmin (rowsPerBand, n);
        usedBands = jmin (bands, jmax (1, (n + rowsPerBand - 1) / rowsPerBand));
        tileW = jlimit (36, 150, (width - (onScreen - 1) * gap) / jmax (1, onScreen));
        tileH = jmax (12, (height - (usedBands - 1) * gap) / usedBands);   // fits the height exactly
    }
    int contentWidth() const
    {
        const int n = jmax (1, (int) inputs.size());
        const int groups = jmax (1, (n + rowsPerBand * bands - 1) / (rowsPerBand * bands));
        return groups * (onScreen * (tileW + gap)) - gap;
    }
    int contentHeight() const { return usedBands * (tileH + gap) - gap; }
    Rectangle<int> tile (int i) const
    {
        const int group = i / (rowsPerBand * bands);
        const int within = i % (rowsPerBand * bands);
        return { group * rowsPerBand * (tileW + gap) + (within % rowsPerBand) * (tileW + gap),
                 (within / rowsPerBand) * (tileH + gap), tileW, tileH };
    }

    void paint (Graphics& g) override
    {
        for (int i = 0; i < (int) inputs.size(); ++i)
        {
            const auto& in = inputs[(size_t) i];
            const auto r = tile (i).toFloat();
            g.setColour (in.armed ? red.withAlpha (0.16f).overlaidWith (card.withAlpha (0.6f)) : cardDim);
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (in.armed ? red : border);
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, in.armed ? 1.6f : 1.0f);

            // the top line: the armed dot and the number
            const float head = jmin (28.0f, r.getHeight() * 0.22f);
            const auto dot = Rectangle<float> (jmin (9.0f, r.getWidth() * 0.4f), jmin (9.0f, head * 0.45f))
                                 .withCentre ({ r.getX() + 10.0f, r.getY() + head * 0.5f });
            g.setColour (in.armed ? red : off);
            g.fillEllipse (dot);
            g.setColour (in.armed ? Palette::text : dim);
            g.setFont (FontOptions (jlimit (9.0f, 13.0f, head * 0.6f), Font::bold));
            g.drawFittedText (String (in.index + 1),
                              Rectangle<float> (r.getX() + 17, r.getY(), r.getWidth() - 21, head).toNearestInt(),
                              Justification::centredLeft, 1, 0.8f);

            // the meter: vertical, down the middle of the channel
            const float nameH = jmin (26.0f, r.getHeight() * 0.2f);
            const float meterW = jlimit (6.0f, 14.0f, r.getWidth() * 0.3f);
            const float meterTop = r.getY() + head + 2.0f;
            const float meterBottom = r.getBottom() - nameH - 4.0f;
            const auto m = Rectangle<float> (meterW, jmax (8.0f, meterBottom - meterTop))
                               .withCentre ({ r.getCentreX(), (meterTop + meterBottom) * 0.5f });
            g.setColour (meterBg);
            g.fillRoundedRectangle (m, 2.0f);
            // green, amber past -12 dBFS, red near full scale; it fills from the bottom up
            const float db = Decibels::gainToDecibels (in.level, -60.0f), pos = jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
            g.setColour (db > -1.0f ? clip : db > -12.0f ? amber : Colour (0xff46a758));
            const float h = m.getHeight() * pos;
            g.fillRoundedRectangle (m.withTop (m.getBottom() - h), 2.0f);

            // the name, at the foot of the channel
            g.setColour (in.armed ? Palette::text : dim);
            g.setFont (FontOptions (jlimit (9.0f, 12.0f, nameH * 0.7f)));
            g.drawFittedText (in.name,
                              Rectangle<float> (r.getX() + 3, r.getBottom() - nameH - 2, r.getWidth() - 6, nameH).toNearestInt(),
                              Justification::centred, 2, 0.72f);
        }
        if (inputs.empty())
        {
            g.setColour (dim);
            g.setFont (FontOptions (14.0f));
            g.drawFittedText ("O dispositivo de áudio não tem entradas ativas. Ative as entradas em Áudio."_t, getLocalBounds().reduced (10), Justification::centredTop, 3);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (locked) return;
        for (int i = 0; i < (int) inputs.size(); ++i)
            if (tile (i).contains (e.getPosition()))
            {
                inputs[(size_t) i].armed = ! inputs[(size_t) i].armed;
                repaint();
                if (onChanged) onChanged();
            }
    }

private:
    int onScreen = 1, usedBands = 1, tileW = 132, tileH = 40;
};

class GridView : public Viewport
{
public:
    explicit GridView (InputGrid& g) : grid (g)
    {
        setViewedComponent (&grid, false);
        setScrollBarsShown (false, true);   // 64 channels fit; beyond that it scrolls sideways, never down
        if (touchUi()) scroller = std::make_unique<TouchScroller> (*this);
    }
    void resized() override
    {
        Viewport::resized();
        grid.fitTo (getMaximumVisibleWidth(), getMaximumVisibleHeight());
        grid.setSize (jmax (getMaximumVisibleWidth(), grid.contentWidth()), getMaximumVisibleHeight());
        grid.repaint();
    }
private:
    InputGrid& grid;
    std::unique_ptr<TouchScroller> scroller;
};

class RecordPanel : public Component, private Timer
{
public:
    explicit RecordPanel (Engine& e) : engine (e)
    {
        PropertiesFile::Options o;
        o.applicationName = "recorder";
        o.filenameSuffix = ".settings";
        props = std::make_unique<PropertiesFile> (engine.dataDir.getChildFile ("recorder.settings"), o);
        folder = File (props->getValue ("folder"));
        if (folder == File()) folder = defaultFolder (engine);
        const auto saved = props->getValue ("format", "wav");
        options.format = saved == "flac" ? Recorder::Format::flac : saved == "mp3" && Recorder::hasMp3() ? Recorder::Format::mp3 : Recorder::Format::wav;
        options.mp3Kbps = jlimit (128, 320, props->getIntValue ("mp3kbps", 320));

        // WAV | FLAC | MP3, and MP3's bitrate (a tap moves to the next)
        for (auto* b : { &wavBtn, &flacBtn, &mp3Btn })
        {
            b->setRadioGroupId (31);
            b->setClickingTogglesState (true);
            b->setColour (TextButton::buttonOnColourId, blue.darker (0.3f));
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        mp3Btn.setVisible (Recorder::hasMp3());
        wavBtn.onClick = [this] { setFormat (Recorder::Format::wav); };
        flacBtn.onClick = [this] { setFormat (Recorder::Format::flac); };
        mp3Btn.onClick = [this] { setFormat (Recorder::Format::mp3); };
        kbpsBtn.setWantsKeyboardFocus (false);
        addChildComponent (kbpsBtn);
        kbpsBtn.onClick = [this]
        {
            static const int rates[] = { 128, 192, 256, 320 };
            int next = rates[0];
            for (int k = 0; k < 4; ++k) if (rates[k] == options.mp3Kbps) next = rates[(k + 1) % 4];
            options.mp3Kbps = next;
            props->setValue ("mp3kbps", next);
            props->saveIfNeeded();
            showFormat();
        };
        showFormat();

        for (auto* b : { &folderBtn, &openBtn, &allBtn, &noneBtn, &allowBtn })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        allowBtn.setColour (TextButton::buttonColourId, amber.darker (0.45f));
       #if JUCE_ANDROID
        openBtn.setVisible (false);   // the files are reached over USB or with a file manager
        // Android 8 and 9 need the storage permission for the Music folder
        RuntimePermissions::request (RuntimePermissions::writeExternalStorage, [safe = SafePointer<RecordPanel> (this)] (bool)
        {
            if (safe != nullptr && safe->props->getValue ("folder").isEmpty()) { safe->folder = defaultFolder (safe->engine); safe->refreshState(); }
        });
       #endif
        folderBtn.onClick = [this] { chooseFolder(); };
        openBtn.onClick = [this] { if (Recorder::canWriteTo (folder)) folder.startAsProcess(); };
        allowBtn.onClick = [] { openAllFilesSettings(); };
        allBtn.onClick = [this] { for (auto& in : grid.inputs) in.armed = true; armedChanged(); };
        noneBtn.onClick = [this] { for (auto& in : grid.inputs) in.armed = false; armedChanged(); };
        for (auto* b : { &recBtn, &stopBtn })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        recBtn.onClick = [this] { startTake(); };
        stopBtn.onClick = [this] { stopTake(); };
        // the space left and the time it gives, asked of the disk again now (also while recording)
        refreshBtn.setWantsKeyboardFocus (false);
        refreshBtn.setTooltip ("Atualizar o espaço livre e o tempo de gravação restante"_t);
        refreshBtn.onClick = [this] { refreshSpace(); };
        addAndMakeVisible (refreshBtn);
        grid.onChanged = [this] { armedChanged(); };
        addAndMakeVisible (view);
        loadInputs();
        checkFolder();
        refreshSpace();
        engine.recorder.metering = true;
        startTimerHz (30);
        setSize (840, 640);
    }

    ~RecordPanel() override
    {
        if (! engine.recorder.isRecording()) engine.recorder.metering = false;
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 8);   // it fills the app (PC and touch): a margin all round
        narrow = r.getWidth() < 600;   // a phone (upright): tighter rows, smaller buttons
        const int bh = ModalMetrics::buttonHeight;

        // everything but the inputs' grid lives in the bottom bar: transport, folder, format, inputs, info
        transport = r.removeFromBottom (narrow ? (touchUi() ? 264 : 248) : (touchUi() ? 240 : 224));

        view.setBounds (r);

        auto t = transport.withTrimmedTop (8).withTrimmedBottom (6);
        // transport row 1: large REC and STOP controls, sized to their icon + word
        auto keys = t.removeFromTop (ModalMetrics::buttonHeight);
        const Font keyFont (FontOptions (touchUi() ? 18.0f : 15.0f, Font::bold));
        auto keyWidth = [&] (const String& text)
        {
            return jmax (100, (int) GlyphArrangement::getStringWidth (keyFont, text) + 72);
        };
        const int recW = keyWidth (recBtn.getName()), stopW = keyWidth (stopBtn.getName());
        recBtn.setBounds (keys.removeFromLeft (recW).withSizeKeepingCentre (recW, bh));
        keys.removeFromLeft (10);
        stopBtn.setBounds (keys.removeFromLeft (stopW).withSizeKeepingCentre (stopW, bh));
        t.removeFromTop (4);

        // transport row 2: the take clock and disk-space refresh
        auto clockRow = t.removeFromTop (ModalMetrics::buttonHeight);
        const int rw = fittedButtonWidth (refreshBtn);
        refreshBtn.setBounds (clockRow.removeFromRight (rw).withSizeKeepingCentre (rw, bh));
        counterArea = clockRow.withTrimmedLeft (14).withTrimmedRight (8);
        t.removeFromTop (4);

        // row 2: the folder and its buttons, the format on the right
        {
            auto row = t.removeFromTop (bh);
            const int segW = narrow ? 56 : 64, segGap = ModalMetrics::gap;
            const int segCount = Recorder::hasMp3() ? 3 : 2;
            auto seg = row.removeFromRight (segW * segCount + segGap * (segCount - 1));
            wavBtn.setBounds (seg.removeFromLeft (segW));
            seg.removeFromLeft (segGap);
            flacBtn.setBounds (seg.removeFromLeft (segW));
            if (segCount == 3) { seg.removeFromLeft (segGap); mp3Btn.setBounds (seg); }
            if (options.format == Recorder::Format::mp3)
            {
                row.removeFromRight (6);
                kbpsBtn.setBounds (row.removeFromRight (narrow ? 82 : 90));
            }
            row.removeFromRight (10);
            openBtn.setBounds (row.removeFromRight (openBtn.isVisible() ? fittedButtonWidth (openBtn) : 0));
            if (openBtn.isVisible()) row.removeFromRight (6);
            folderBtn.setBounds (row.removeFromRight (fittedButtonWidth (folderBtn)));
            pathArea = row.withTrimmedRight (10);
        }
        t.removeFromTop (4);

        // row 3: the inputs (armed count, all/none, the Android permission) and the info on the right
        {
            auto row = t.removeFromTop (bh);
            countArea = row.removeFromLeft (narrow ? 70 : 96);
            allBtn.setBounds (row.removeFromLeft (fittedButtonWidth (allBtn)));
            row.removeFromLeft (6);
            noneBtn.setBounds (row.removeFromLeft (fittedButtonWidth (noneBtn)));
            row.removeFromLeft (12);
            allowBtn.setVisible (needsAccess);
            if (needsAccess)
            {
                allowBtn.setBounds (row.removeFromRight (fittedButtonWidth (allowBtn)));
                row.removeFromRight (8);
            }
            infoArea = row;
        }

        warningArea = t.withTrimmedTop (2);   // the notes, when the bar is tall enough for them
    }

    void paint (Graphics& g) override
    {
        const bool rec = engine.recorder.isRecording();
        const float body = touchUi() ? 14.0f : 13.0f;
        int armed = 0;
        for (auto& in : grid.inputs) armed += in.armed ? 1 : 0;
        g.setColour (Palette::text);
        g.setFont (FontOptions (body));
        g.drawFittedText (String (armed) + " de "_t + String ((int) grid.inputs.size()), countArea, Justification::centredLeft, 1, 0.8f);

        // the folder the takes go to, beside its buttons
        g.setColour (folderOk ? Palette::text : red);
        g.setFont (FontOptions (body));
        g.drawFittedText (engine.recorder.mirror.active ? "No aparelho controlado: "_t + engine.recorder.mirror.folder : folder.getFullPathName(),
                          pathArea, Justification::centredLeft, 1, 0.75f);

        g.setColour (border);
        g.fillRect (transport.getX(), transport.getY(), transport.getWidth(), 1);
        // the time: big, red while recording
        const double rate = rec ? engine.recorder.takeRate() : currentRate();
        const double seconds = rec && rate > 0.0 ? (double) engine.recorder.samplesRecorded() / rate : 0.0;
        g.setColour (rec ? red : Palette::text);
        g.setFont (FontOptions (Font::getDefaultMonospacedFontName(), narrow ? 26.0f : (touchUi() ? 36.0f : 32.0f), Font::bold));
        g.drawFittedText (clock (seconds), counterArea, Justification::centredLeft, 1, 0.8f);
        if (rec && counterArea.getWidth() > 300 && (int) (Time::getMillisecondCounter() / 500) % 2 == 0)
        {
            g.setColour (red);
            g.setFont (FontOptions (12.0f, Font::bold));
            g.drawText ("GRAVANDO"_t, counterArea, Justification::centredRight, false);
        }

        // the info: what it will write, and the take's folder (or a warning) under it
        const double perSecond = Recorder::bytesPerSecond (options, rate) * jmax (1, armed);
        String info = String (rate / 1000.0, 1) + " kHz, "_t + Recorder::describe (options) + ", um arquivo por entrada. "_t + bytes (freeBytes) + " livres"_t;
        const auto why = Recorder::check (options, rate);
        if (why.isNotEmpty()) info = why;
        if (freeBytes > 0 && armed > 0) info << " (~" << clock ((double) freeBytes / perSecond) << (rec ? " restantes)"_t : ")");
        if (needsAccess) info = "Para gravar em qualquer pasta, permita \"Acesso a todos os arquivos\"."_t;

        auto lines = infoArea;
        const int lineH = jmax (13, jmin (18, lines.getHeight() / 2));
        auto line = [&] (const String& s, Colour c)
        {
            if (lines.getHeight() < 12) return;
            g.setColour (c);
            g.setFont (FontOptions (12.0f));
            g.drawFittedText (s, lines.removeFromTop (lineH), Justification::centredLeft, 1, 0.8f);
        };
        line (info, why.isNotEmpty() || needsAccess ? red : dim);
        if (rec)
        {
            if (const int lost = engine.recorder.droppedBlocks(); lost > 0)
                line ("O disco não acompanhou: "_t + String (lost) + " blocos perdidos"_t, red);
            else
                line ("Gravando em: "_t + engine.recorder.takeFolder().getFullPathName(), Palette::text);
        }
        else if (lastTake.isNotEmpty())
            line (lastTake, Palette::text);
        else if (! folderOk)
            line ("Não é possível gravar nesta pasta. Escolha outra ou toque em REC para usar a pasta do app."_t, red);
        else if (! needsAccess)
            line ("Enquanto grava, todo o processamento para: plugins, mixagem e saídas (silêncio)."_t, amber);

        if (warningArea.getHeight() >= 12)   // a phone's taller bar: the notes in full
        {
            auto notes = warningArea;
            g.setFont (FontOptions (12.0f));
            if (rec || lastTake.isEmpty())
            {
                g.setColour (amber);
                g.drawFittedText ("Enquanto grava, todo o processamento para: plugins, mixagem e saídas (silêncio)."_t,
                                  notes.removeFromTop (jmin (notes.getHeight(), 32)), Justification::topLeft, 2, 0.85f);
                notes.removeFromTop (2);
            }
            if (rec && engine.recorder.droppedBlocks() > 0)
            {
                g.setColour (red);
                g.drawFittedText ("O disco não acompanhou: "_t + String (engine.recorder.droppedBlocks()) + " blocos perdidos"_t,
                                  notes.removeFromTop (jmin (notes.getHeight(), 16)), Justification::topLeft, 1, 0.85f);
            }
        }
    }

private:
    double currentRate() const
    {
        auto* d = engine.deviceManager.getCurrentAudioDevice();
        return d != nullptr ? d->getCurrentSampleRate() : 48000.0;
    }

    // the device's active inputs, in the callback's order, and which were chosen last time (by name)
    void loadInputs()
    {
        grid.inputs.clear();
        StringArray saved;
        saved.addTokens (props->getValue ("armed"), "\n", {});
        const bool none = ! props->containsKey ("armed");
        if (auto* d = engine.deviceManager.getCurrentAudioDevice())
        {
            const auto names = d->getInputChannelNames();
            const auto active = d->getActiveInputChannels();
            int k = 0;
            for (int i = 0; i <= active.getHighestBit(); ++i)
                if (active[i])
                {
                    const auto name = i < names.size() ? names[i] : "In " + String (i + 1);
                    grid.inputs.push_back ({ k++, name, none || saved.contains (name) });
                }
        }
        // the manual's screenshots (tools/manual_shots.ps1): a 32-input mixer, without one connected
        if (const int fake = SystemStats::getEnvironmentVariable ("LIVERIG_FAKE_INPUTS", {}).getIntValue(); fake > 0)
        {
            grid.inputs.clear();
            for (int i = 0; i < fake; ++i)
                grid.inputs.push_back ({ i, "USB In " + String (i + 1), i < 24 });
        }
        view.resized();
        refreshState();
    }

    // the free space where the take goes (its folder while recording), asked of the disk: on opening, on a new folder,
    // every 10 s, and when Atualizar is pressed
    void refreshSpace()
    {
        if (engine.recorder.mirror.active) { freeBytes = engine.recorder.mirror.freeBytes; repaint (transport); return; }   // the controlled device's disk
        const auto where = engine.recorder.isRecording() ? engine.recorder.takeFolder() : folder;
        freeBytes = where.getBytesFreeOnVolume();
        if (freeBytes <= 0) freeBytes = folder.getBytesFreeOnVolume();
        repaint (transport);
    }

    // can the folder be written, and does Android still lack "All files access"
    void checkFolder()
    {
        folderOk = engine.recorder.mirror.active || Recorder::canWriteTo (folder);
        const bool access = hasAllFilesAccess();
        if (access != ! needsAccess || folderOk != lastFolderOk)
        {
            needsAccess = ! access;
            lastFolderOk = folderOk;
            resized();
            repaint();
        }
    }

    void setFormat (Recorder::Format f)
    {
        options.format = f;
        props->setValue ("format", f == Recorder::Format::flac ? "flac" : f == Recorder::Format::mp3 ? "mp3" : "wav");
        props->saveIfNeeded();
        showFormat();
    }
    void showFormat()
    {
        wavBtn.setToggleState (options.format == Recorder::Format::wav, dontSendNotification);
        flacBtn.setToggleState (options.format == Recorder::Format::flac, dontSendNotification);
        mp3Btn.setToggleState (options.format == Recorder::Format::mp3, dontSendNotification);
        kbpsBtn.setButtonText (String (options.mp3Kbps) + " kbps");
        kbpsBtn.setVisible (options.format == Recorder::Format::mp3);
        resized();
        repaint();
    }

    void armedChanged()
    {
        StringArray names;
        for (auto& in : grid.inputs)
            if (in.armed) names.add (in.name);
        props->setValue ("armed", names.joinIntoString ("\n"));
        props->saveIfNeeded();
        grid.repaint();
        repaint();
    }

    void setFolder (const File& f)
    {
        folder = f;
        refreshSpace();
        props->setValue ("folder", f.getFullPathName());
        props->saveIfNeeded();
        checkFolder();
        repaint();
    }

    void chooseFolder()
    {
        chooser = std::make_unique<FileChooser> ("Pasta das gravações"_t, folder, String(), true);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [safe = SafePointer<RecordPanel> (this)] (const FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto url = fc.getURLResult();
            if (url.isEmpty()) return;
            const File f = url.isLocalFile() ? url.getLocalFile() : pathFromTree (url);
            if (! Recorder::canWriteTo (f))
            {
                Overlay::message ("Pasta das gravações"_t,
                                  "Não é possível gravar nesta pasta."_t
                                 #if JUCE_ANDROID
                                  + (hasAllFilesAccess() ? "\n\nEscolha uma pasta da memória interna do aparelho."_t
                                                         : "\n\nPermita \"Acesso a todos os arquivos\" para o LiveRig (botão Permitir) ou escolha uma pasta dentro de Music."_t)
                                 #endif
                                  );
                return;
            }
            safe->setFolder (f);
        });
    }

    void startTake()
    {
        if (engine.recorder.isRecording()) return;
        if (engine.deviceManager.getCurrentAudioDevice() == nullptr)
        {
            Overlay::message ("Gravar"_t, "Nenhum dispositivo de áudio aberto. Escolha um em Áudio."_t);
            return;
        }
        // a folder it can't write to: offer the app's own folder, which always works
        if (! engine.recorder.mirror.active && ! Recorder::canWriteTo (folder))
        {
            SafePointer<RecordPanel> safe (this);
            Overlay::confirm ("Gravar"_t, "Não é possível gravar em:\n"_t + folder.getFullPathName() + "\n\nGravar na pasta do app?\n"_t + appFolder (engine).getFullPathName(),
                              { "Gravar na pasta do app"_t, "Cancelar"_t }, [safe] (int choice)
            {
                if (safe == nullptr || choice != 0) return;
                safe->setFolder (appFolder (safe->engine));
                safe->startTake();
            });
            return;
        }
        Array<int> inputs;
        StringArray names;
        for (auto& in : grid.inputs)
            if (in.armed) { inputs.add (in.index); names.add (in.name); }
        const auto error = engine.recorder.start (folder, inputs, names, currentRate(), options);
        if (error.isNotEmpty())
            Overlay::message ("Gravar"_t, error);
        refreshState();
    }

    void stopTake()
    {
        if (! engine.recorder.isRecording()) return;
        const auto where = engine.recorder.takeFolder();
        const double seconds = engine.recorder.samplesRecorded() / jmax (1.0, engine.recorder.takeRate());
        int files = 0;
        for (auto& in : grid.inputs) files += in.armed ? 1 : 0;
        engine.recorder.stop();
        engine.recorder.metering = true;   // the panel is still open
        lastTake = "Última gravação: "_t + clock (seconds) + ", "_t + String (files) + " arquivos em "_t + where.getFullPathName();
        refreshState();
    }

    void refreshState()
    {
        const bool rec = engine.recorder.isRecording();
        grid.locked = rec;
        for (auto* b : { (Button*) &folderBtn, (Button*) &allBtn, (Button*) &noneBtn, (Button*) &wavBtn, (Button*) &flacBtn, (Button*) &mp3Btn, (Button*) &kbpsBtn })
            b->setEnabled (! rec);
        folderBtn.setEnabled (! rec && ! engine.recorder.mirror.active);   // the folder is the controlled device's
        openBtn.setVisible (openBtn.isVisible() && ! engine.recorder.mirror.active);
        recBtn.setEnabled (! rec);
        recBtn.lit = rec;
        stopBtn.setEnabled (rec);
        refreshSpace();   // a take started or stopped: its own folder's disk
        repaint();
    }

    void timerCallback() override
    {
        engine.recorder.metering = true;
        bool changed = false;   // silent inputs: nothing to repaint
        for (auto& in : grid.inputs)
        {
            const float next = jmax (engine.recorder.takePeak (in.index), in.level * 0.82f);
            const float shown = next < 0.0005f ? 0.0f : next;
            changed = changed || std::abs (shown - in.level) > 0.002f;
            in.level = shown;
        }
        if (changed) grid.repaint();
        if (recBtn.lit != engine.recorder.isRecording()) refreshState();   // stopped elsewhere (the device changed)
        if (++frames % 6 == 0) repaint (transport);
        if (engine.recorder.mirror.active && frames % 15 == 0) refreshSpace();
        if (frames % 60 == 0 && ! engine.recorder.isRecording()) checkFolder();   // back from the Android setting
        if (frames % 300 == 0) refreshSpace();
    }

    Engine& engine;
    std::unique_ptr<PropertiesFile> props;
    std::unique_ptr<FileChooser> chooser;
    File folder;
    String lastTake;
    TextButton folderBtn { "Escolher pasta..."_t }, openBtn { "Abrir pasta"_t }, allBtn { "Todas"_t }, noneBtn { "Nenhuma"_t }, allowBtn { "Permitir"_t };
    TransportKey recBtn { "REC", true }, stopBtn { "STOP", false };
    TextButton refreshBtn { "Atualizar"_t };
    int64 freeBytes = 0;
    TextButton wavBtn { "WAV" }, flacBtn { "FLAC" }, mp3Btn { "MP3" }, kbpsBtn;
    Recorder::Options options;
    InputGrid grid;
    GridView view { grid };
    Rectangle<int> pathArea, countArea, transport, counterArea, infoArea, warningArea;
    bool narrow = false, needsAccess = false, folderOk = true, lastFolderOk = true;
    int frames = 0;
};
}

// where the recorder saves (its saved folder, or the app's own when that can't be written): the remote controller's
// takes go there
File savedRecordingFolder (Engine& engine)
{
    PropertiesFile::Options o;
    o.applicationName = "recorder";
    o.filenameSuffix = ".settings";
    PropertiesFile props (engine.dataDir.getChildFile ("recorder.settings"), o);
    File folder (props.getValue ("folder"));
    if (folder == File()) folder = defaultFolder (engine);
    return Recorder::canWriteTo (folder) ? folder : appFolder (engine);
}

void MainComponent::showRecorder()
{
    auto* o = Overlay::panel ("Gravar"_t, std::make_unique<RecordPanel> (engine), 872, 760);
    if (o != nullptr)   // the whole app, on the PC too
        o->setFillScreen();
}

String MainComponent::recordingStatus() const
{
    if (! engine.recorder.isRecording()) return {};
    return String::fromUTF8 ("\xe2\x97\x8f ") + clock ((double) engine.recorder.samplesRecorded() / jmax (1.0, engine.recorder.takeRate()));
}
