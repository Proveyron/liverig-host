// The Plugins dialog: the folders to scan, rescanning them, and opening plugins to capture
// their stills and latencies.
#include "Rack.h"
#include "Overlay.h"

using namespace juce;
using namespace Palette;

namespace
{
// Scans the folders on a background thread; the panel polls it.
class ScanJob : public Thread
{
public:
    ScanJob (Engine& e, AudioPluginFormat& f, FileSearchPath p, bool all)
        : Thread ("LiveRig plugin scan"), engine (e), format (f), path (std::move (p)), everything (all)
    {
        // scan into a private copy: KnownPluginList is not thread-safe, and the message thread keeps reading
        // the live list (the picker, the plugin manager) while this thread scans
        if (auto xml = engine.knownPlugins.createXml())
            scanned.recreateFromXml (*xml);
    }
    ~ScanJob() override { stopThread (60000); }   // a plugin being scanned can't be interrupted

    void run() override
    {
        const int before = scanned.getNumTypes();
        PluginDirectoryScanner scanner (scanned, format, path, true, engine.dataDir.getChildFile ("scan-crashed.txt"));
        String name;
        for (;;)
        {
            {
                const ScopedLock sl (lock);
                current = scanner.getNextPluginFileThatWillBeScanned();
                progress = scanner.getProgress();
            }
            if (threadShouldExit() || ! scanner.scanNextFile (! everything, name))
                break;
        }
        // plugins whose files are gone (uninstalled, or the folder was removed from the list)
        int removed = 0;
        Array<PluginDescription> obsolete;
        for (auto& d : scanned.getTypes())
        {
            bool inPath = false;
            for (int i = 0; i < path.getNumPaths() && ! inPath; ++i)
                inPath = File (d.fileOrIdentifier).isAChildOf (path.getRawString (i)) || File (d.fileOrIdentifier) == File (path.getRawString (i));
            if (d.pluginFormatName == format.getName() && (! format.doesPluginStillExist (d) || ! inPath))
                obsolete.add (d);
        }
        for (auto& d : obsolete)   // never remove while walking the list
        {
            scanned.removeType (d);
            ++removed;
        }
        const ScopedLock sl (lock);
        failed = scanner.getFailedFiles();
        added = scanned.getNumTypes() - before + removed;
        gone = removed;
        finished = true;   // release: everything above is visible to the message thread
    }

    String currentFile() const { const ScopedLock sl (lock); return File::createFileWithoutCheckingPath (current).getFileName(); }
    float getProgress() const { const ScopedLock sl (lock); return progress; }

    Engine& engine;
    AudioPluginFormat& format;
    KnownPluginList scanned;
    FileSearchPath path;
    bool everything;
    CriticalSection lock;
    String current;
    float progress = 0;
    StringArray failed;
    int added = 0, gone = 0;
    std::atomic<bool> finished { false };
};

class PluginManagerPanel : public Component, public FitsContent, private Timer
{
public:
    // the same walk down as resized()
    int heightForWidth (int width) override
    {
        const bool thin = width < 600;
        const int folder = (thin ? 3 : 6) * ROW + 8;
        const int counts = thin ? 20 + 36 + 66 : 20 + 22 + 36;
        // mirrors resized(): every action row is ModalMetrics::buttonHeight
        return 22 + folder + 8 + ModalMetrics::buttonHeight + (thin ? 6 : 0)
               + 12 + 8 + 66 + counts + ModalMetrics::buttonHeight;
    }
    PluginManagerPanel (Engine& e, ThumbStore& t, PropertiesFile& props, std::function<void (int)> action)
        : engine (e), thumbs (t), settings (props), onAction (std::move (action))
    {
        for (auto* f : engine.formats.getFormats())
            if (f->getName() == "VST3") format = f;
        if (format != nullptr)
            path = PluginListComponent::getLastSearchPath (settings, *format);

        auto style = [this] (TextButton& b, bool primary)
        {
            if (primary) b.setColour (TextButton::buttonColourId, blue.darker (0.2f));
            b.setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        };
        style (addFolder, false);
        style (scanNew, true);
        style (scanAll, false);
        style (captureMissing, true);
        style (captureAll, false);
        style (advanced, false);
        style (clearCache, false);
style (opcoes, true);
opcoes.onClick = [this]
{
    PopupMenu m;
    m.addItem (1, "Adicionar pasta..."_t);
    m.addItem (2, "Escanear só os que faltam"_t);
    m.addItem (3, "Reescanear tudo"_t);
    m.addItem (4, "Limpar cache"_t);
    m.addSeparator();
    m.addItem (5, "Abrir só os que faltam"_t);
    m.addItem (6, "Abrir todos"_t);
    m.addSeparator();
    m.addItem (7, "Lista completa..."_t);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&opcoes), [this] (int r)
    {
        switch (r)
        {
            case 1: chooseFolder(); break;
            case 2: startScan (false); break;
            case 3: startScan (true); break;
            case 4:
                engine.knownPlugins.clear();
                engine.dataDir.getChildFile ("plugins.xml").deleteFile();
                engine.dataDir.getChildFile ("scan-crashed.txt").deleteFile();
                scanResultWarn = false;
                scanResult = "Cache limpo. Reescaneando..."_t;
                repaint();
                startScan (true);
                break;
            case 5: if (onAction) onAction (0); break;
            case 6: if (onAction) onAction (1); break;
            case 7: if (onAction) onAction (2); break;
        }
    });
};
addFolder.onClick = [this] { chooseFolder(); };
        scanNew.onClick = [this] { startScan (false); };
        scanNew.setTooltip ("Escaneia só os plugins que ainda não estão na lista (os já escaneados são pulados)"_t);
        scanAll.setTooltip ("Escaneia de novo todos os plugins das pastas"_t);
        scanAll.onClick = [this] { startScan (true); };
clearCache.setTooltip ("Apaga a lista de plugins em cache (plugins.xml) e reescaneia tudo do zero"_t);
clearCache.onClick = [this]
{
    engine.knownPlugins.clear();
    engine.dataDir.getChildFile ("plugins.xml").deleteFile();
    engine.dataDir.getChildFile ("scan-crashed.txt").deleteFile();
    scanResultWarn = false;
    scanResult = "Cache limpo. Reescaneando..."_t;
    repaint();
    startScan (true);
};
        captureMissing.onClick = [this] { if (onAction) onAction (0); };
        captureAll.onClick = [this] { if (onAction) onAction (1); };
        advanced.onClick = [this] { if (onAction) onAction (2); };
        refreshCounts();
    }

    ~PluginManagerPanel() override { job.reset(); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds();
        auto section = [&] (const String& title, Rectangle<int> area)
        {
            g.setColour (dim);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText (title, area, Justification::centredLeft, false);
        };

        // folders
        section (format == nullptr ? "PASTAS" : "PASTAS VST3", r.removeFromTop (20));
        g.setColour (dark);
        g.fillRoundedRectangle (folderArea.toFloat(), 6.0f);
        for (int i = 0; i < path.getNumPaths(); ++i)
        {
            const auto row = folderRow (i);
            if (i == hoverFolder)
            {
                g.setColour (card);
                g.fillRect (row);
            }
            const File dir (path.getRawString (i));
            g.setColour (dir.isDirectory() ? text : amber);
            g.setFont (FontOptions (13.0f));
            g.drawText (path.getRawString (i) + (dir.isDirectory() ? String() : "   (não encontrada)"_t), row.withTrimmedLeft (12).withTrimmedRight (40),
                        Justification::centredLeft, true);
            g.setColour (i == hoverFolder ? red : dim);
            g.setFont (FontOptions (15.0f, Font::bold));
            g.drawText (String::fromUTF8 ("\xc3\x97"), removeRect (i), Justification::centred, false);   // ×
        }
        if (path.getNumPaths() == 0)
        {
            g.setColour (dim);
            g.setFont (FontOptions (13.0f));
            g.drawText ("Nenhuma pasta - adicione uma para procurar plugins"_t, folderArea, Justification::centred, false);
        }

        // scan progress or result
        g.setFont (FontOptions (12.5f));
        if (job != nullptr && ! job->finished)
        {
            const auto track = scanBar.toFloat();
            g.setColour (meterBg);
            g.fillRoundedRectangle (track, 3.0f);
            g.setColour (blue.withAlpha (0.55f));
            g.fillRoundedRectangle (track.withWidth (track.getWidth() * jlimit (0.0f, 1.0f, job->getProgress())), 3.0f);
            // always moving, even while one plugin takes long to test: a light sweeping across the bar
            {
                Graphics::ScopedSaveState ss (g);
                Path clip;
                clip.addRoundedRectangle (track, 3.0f);
                g.reduceClipRegion (clip);
                const float w = track.getWidth() * 0.25f;
                const float t = (float) ((Time::getMillisecondCounter() % 1600u) / 1600.0);
                const float x = track.getX() - w + t * (track.getWidth() + w);
                g.setGradientFill (ColourGradient (blue.withAlpha (0.0f), x, 0, blue.brighter (0.4f), x + w * 0.5f, 0, false));
                g.fillRect (Rectangle<float> (x, track.getY(), w * 0.5f, track.getHeight()));
                g.setGradientFill (ColourGradient (blue.brighter (0.4f), x + w * 0.5f, 0, blue.withAlpha (0.0f), x + w, 0, false));
                g.fillRect (Rectangle<float> (x + w * 0.5f, track.getY(), w * 0.5f, track.getHeight()));
            }
            g.setColour (text);
            g.drawText ("Procurando: "_t + job->currentFile(), scanBar.translated (0, 20).withHeight (20), Justification::centredLeft, true);
            g.setColour (amber);
            g.drawText ("Pode demorar alguns minutos: cada plugin novo é aberto para ser testado."_t,
                        scanBar.translated (0, 40).withHeight (20), Justification::centredLeft, true);
        }
        else
        {
            g.setColour (scanResultWarn ? amber : dim);
            g.drawFittedText (scanResult, scanBar.withHeight (40), Justification::centredLeft, 2);
        }

        // stills and latency
        auto counts = countsArea;
        section ("STILLS E LATÊNCIA"_t, counts.removeFromTop (20));
        g.setColour (text);
        g.setFont (FontOptions (13.0f));
        const String line = String (total) + " plugins   |   " + String (withStill) + " com still   |   "_t + String (withLatency)
                          + " com latência   |   "_t + String (missing) + " faltando";
        const bool fits = GlyphArrangement::getStringWidth (g.getCurrentFont(), line) <= (float) counts.getWidth();
        g.drawFittedText (fits ? line : line.replace ("   |   ", ",  "), counts.removeFromTop (fits ? 22 : 36), Justification::topLeft, 2, 0.9f);
        g.setColour (dim);
        g.setFont (FontOptions (12.0f));
        g.drawFittedText ("Cada plugin é carregado num canal temporário sem entrada nem saída, com o editor aberto até a imagem ser capturada. "
                          "O resto do rig continua tocando. O X, o Esc ou um clique fora do editor interrompe."_t,
                          counts.removeFromTop (narrow ? 66 : 34), Justification::topLeft, narrow ? 4 : 2);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        narrow = getWidth() < 600;   // a phone: two buttons to a row, a shorter folder list
        r.removeFromTop (22);
        folderArea = r.removeFromTop ((narrow ? 3 : 6) * ROW + 8);
        r.removeFromTop (8);
        if (narrow)
        {
            {
    auto row = r.removeFromTop (ModalMetrics::buttonHeight);
    opcoes.setBounds (row.removeFromLeft (fittedButtonWidth (opcoes)));
    r.removeFromTop (6);
}
        }
        else
        {
            auto row = r.removeFromTop (ModalMetrics::buttonHeight);
            opcoes.setBounds (row.removeFromLeft (fittedButtonWidth (opcoes)));
        }
        r.removeFromTop (12);
        scanBar = r.removeFromTop (8);
        r.removeFromTop (66);   // the file being scanned and the warning
        countsArea = r.removeFromTop (narrow ? 20 + 36 + 66 : 20 + 22 + 36);
        auto row = r.removeFromTop (ModalMetrics::buttonHeight);
        if (narrow)
        {
            captureMissing.setBounds (row.removeFromLeft (row.getWidth() / 2 - 4));
            row.removeFromLeft (8);
            captureAll.setBounds (row);
        }
        else
        {
            captureMissing.setBounds (row.removeFromLeft (230));
            row.removeFromLeft (8);
            captureAll.setBounds (row.removeFromLeft (230));
        }
    }

    void mouseMove (const MouseEvent& e) override
    {
        int h = -1;
        for (int i = 0; i < path.getNumPaths(); ++i)
            if (folderRow (i).contains (e.getPosition())) h = i;
        if (h != hoverFolder) { hoverFolder = h; repaint (folderArea); }
    }
    void mouseExit (const MouseEvent&) override { hoverFolder = -1; repaint (folderArea); }
    void mouseUp (const MouseEvent& e) override
    {
        for (int i = 0; i < path.getNumPaths(); ++i)
            if (removeRect (i).contains (e.getPosition()) && ! scanning())
            {
                path.remove (i);
                savePath();
                return;
            }
    }

private:
    static constexpr int ROW = 26;
    Rectangle<int> folderRow (int i) const { return { folderArea.getX(), folderArea.getY() + 4 + i * ROW, folderArea.getWidth(), ROW }; }
    Rectangle<int> removeRect (int i) const { return folderRow (i).removeFromRight (36); }
    bool scanning() const { return job != nullptr && ! job->finished; }

    void savePath()
    {
        if (format != nullptr)
            PluginListComponent::setLastSearchPath (settings, *format, path);
        settings.saveIfNeeded();
        hoverFolder = -1;
        repaint();
    }

    void chooseFolder()
    {
        chooser = std::make_unique<FileChooser> ("Adicionar pasta de plugins"_t,
                                                 path.getNumPaths() > 0 ? File (path.getRawString (0)) : File ("C:\\Program Files\\Common Files\\VST3"));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [safe = SafePointer<PluginManagerPanel> (this)] (const FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == File()) return;
            safe->path.addIfNotAlreadyThere (fc.getResult());
            safe->savePath();
        });
    }

    void startScan (bool everything)
    {
        if (format == nullptr || scanning())
            return;
        job = std::make_unique<ScanJob> (engine, *format, path, everything);
        for (auto* b : { &addFolder, &scanNew, &scanAll, &captureMissing, &captureAll, &advanced })
            b->setEnabled (false);
        job->startThread();
        startTimerHz (30);   // the bar's sweep moves smoothly
    }

    void timerCallback() override
    {
        if (job != nullptr && job->finished)
        {
            stopTimer();
            job->stopThread (1000);
            // the scan ran on a private list; hand it to the message thread's live list only now
            if (auto xml = job->scanned.createXml())
                engine.knownPlugins.recreateFromXml (*xml);
            String s;
            s << "Busca concluída: "_t << engine.knownPlugins.getNumTypes() << " plugins";
            if (job->gone > 0) s << ", " << job->gone << " removidos (arquivo ou pasta não existe mais)"_t;
            scanResultWarn = ! job->failed.isEmpty();
            if (scanResultWarn) s << ".   Falharam: "_t << job->failed.size() << " (" << job->failed.joinIntoString (", ").substring (0, 160) << ")";
            scanResult = s;
            for (auto* b : { &addFolder, &scanNew, &scanAll, &captureMissing, &captureAll, &advanced })
                b->setEnabled (true);
            refreshCounts();
        }
        repaint();
    }

    void refreshCounts()
    {
        total = withStill = withLatency = missing = 0;
        for (auto& d : engine.knownPlugins.getTypes())
        {
            const bool still = thumbs.has (d), lat = engine.latencies->has (d);
            ++total;
            withStill += still ? 1 : 0;
            withLatency += lat ? 1 : 0;
            missing += still && lat ? 0 : 1;
        }
        captureMissing.setButtonText ("Abrir só os que faltam ("_t + String (missing) + ")");
        captureAll.setButtonText ("Abrir todos ("_t + String (total) + ")");
        repaint();
    }

    Engine& engine;
    ThumbStore& thumbs;
    PropertiesFile& settings;
    std::function<void (int)> onAction;
    AudioPluginFormat* format = nullptr;
    FileSearchPath path;
    std::unique_ptr<ScanJob> job;
    std::unique_ptr<FileChooser> chooser;
    TextButton opcoes { "Opções"_t }, addFolder { "Adicionar pasta..."_t }, scanNew { "Escanear só os que faltam"_t }, scanAll { "Reescanear tudo"_t },
        clearCache { "Limpar cache"_t }, captureMissing, captureAll, advanced { "Lista completa..."_t };
    Rectangle<int> folderArea, scanBar, countsArea;
    bool narrow = false;
    String scanResult;
    bool scanResultWarn = false;
    int hoverFolder = -1, total = 0, withStill = 0, withLatency = 0, missing = 0;
};
}

void MainComponent::showPluginManager()
{
    if (capturing)
        return;
    SafePointer<MainComponent> safe (this);
    auto overlayRef = std::make_shared<SafePointer<Overlay>>();   // filled in once the overlay exists
    auto panel = std::make_unique<PluginManagerPanel> (engine, thumbs, *scanProps, [safe, overlayRef] (int action)
    {
        if (*overlayRef != nullptr)
            (*overlayRef)->close();
        MessageManager::callAsync ([safe, action]
        {
            if (safe == nullptr) return;
            if (action == 2) safe->openPluginManager (false);
            else safe->captureLibrary (action == 1, safe->engine.dataDir.getChildFile ("capture-log.txt"), false);
        });
    });
    auto* o = Overlay::panel ("Plugins", std::move (panel), 760, 520);
    if (o == nullptr)
        return;
    *overlayRef = o;
    o->addButton ("Concluir"_t, true, {});
}
