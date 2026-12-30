// The "i" dialog: what the app is, this machine's setup, shortcuts, a Pix donation box,
// the author's Instagram and the open source libraries inside the app.
#include "Rack.h"
#include "Overlay.h"
#include "Touch.h"

using namespace juce;
using namespace Palette;

namespace
{
const char* const pixKey = "pix@lucas-audio.online";
const char* const instagram = "@lucas.silva.audio";
const char* const instagramUrl = "https://www.instagram.com/lucas.silva.audio";

struct Library { const char* name; const char* use; const char* licence; };
const Library libraries[] = {
    { "JUCE 8.0.12", "Framework: áudio, interface e hospedagem de plugins", "AGPLv3" },
    { "Steinberg VST3 SDK", "Hospedagem de plugins VST3", "MIT" },
    { "Steinberg ASIO SDK", "Áudio ASIO", "GPLv3" },
    { "HarfBuzz", "Desenho de texto", "Old MIT" },
    { "SheenBidi", "Texto bidirecional", "Apache 2.0" },
    { "libpng", "Imagens PNG (stills dos plugins)", "PNG Reference Library v2" },
    { "zlib", "Compressão", "zlib" },
    { "libjpeg (IJG)", "Imagens JPEG", "IJG" },
    { "libFLAC, Ogg Vorbis", "Codecs de áudio incluídos no JUCE", "BSD (Xiph.Org)" },
    { "Oboe (Google)", "Áudio no Android", "Apache 2.0" },
    { "shine", "Codificação MP3 das gravações", "LGPL 2.0" },
    { "defeedback (c) Dmitry Iv", "Algoritmo do LiveRig DeFeedback (supressor de microfonia)", "MIT" },
    { "RNNoise (Xiph.Org, J.-M. Valin)", "Redução de ruído de voz do LiveRig Denoise", "BSD 3-Clause" },
    { "Barlow, Share Tech Mono", "Fontes dos painéis dos plugins", "SIL OFL 1.1" },
};

class AboutPanel : public Component
{
public:
    AboutPanel (Engine& e, ThumbStore& t) : engine (e)
    {
        for (auto* b : { &copyPix, &openInstagram, &openFolder })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        copyPix.setColour (TextButton::buttonColourId, amber.darker (0.35f));
        copyPix.onClick = [safe = SafePointer<AboutPanel> (this)]
        {
            if (safe == nullptr) return;
            SystemClipboard::copyTextToClipboard (pixKey);
            safe->copyPix.setButtonText ("Chave copiada!"_t);
            Timer::callAfterDelay (2000, [safe]
            {
                if (safe != nullptr) safe->copyPix.setButtonText ("Copiar chave Pix"_t);
            });
        };
        openInstagram.onClick = [] { URL (instagramUrl).launchInDefaultBrowser(); };
        openFolder.onClick = [this] { engine.dataDir.startAsProcess(); };

        // how many have a still: a file check, not a decode of every thumbnail (380 PNGs used to be read here)
        for (auto& d : engine.knownPlugins.getTypes())
        {
            ++plugins;
            stills += t.hasStill (d) ? 1 : 0;
        }
        setSize (700, heightFor (700));
    }

    // one pass lays out and draws (g = nullptr: only measures): on a narrow screen (a phone) values wrap under their
    // labels' column instead of being cut, and the Pix key and the Instagram get their own line above their buttons
    int heightFor (int width) { return walk (nullptr, width); }

    void resized() override { walk (nullptr, getWidth()); }
    void paint (Graphics& g) override { walk (&g, getWidth()); }

private:
    int walk (Graphics* g, int width)
    {
        const bool narrow = width < 560;
        const int labelW = narrow ? 112 : 170;
        int y = 0;
        auto put = [&] (const String& t, Rectangle<int> r, const auto& fo, Colour c, Justification j, int lines = 1)
        {
            if (g == nullptr) return;
            g->setColour (c);
            g->setFont (Font (fo));
            if (lines == 1) g->drawText (t, r, j, true);
            else g->drawFittedText (t, r, j, lines, 0.9f);
        };
        // lines a text needs at a width (whole words)
        auto linesFor = [] (const String& t, Font f, int w)
        {
            GlyphArrangement ga;
            ga.addJustifiedText (f, t, 0, 0, (float) jmax (10, w), Justification::topLeft);
            int lines = 1;
            float lastY = ga.getNumGlyphs() > 0 ? ga.getGlyph (0).getBaselineY() : 0.0f;
            for (int i = 1; i < ga.getNumGlyphs(); ++i)
                if (ga.getGlyph (i).getBaselineY() > lastY + 1.0f) { ++lines; lastY = ga.getGlyph (i).getBaselineY(); }
            return lines;
        };
        auto heading = [&] (const String& t)
        {
            put (t, { 0, y, width, 20 }, FontOptions (11.0f, Font::bold), dim, Justification::centredLeft);
            if (g != nullptr) { g->setColour (off); g->fillRect (0, y + 20, width, 1); }
            y += 25;
        };
        auto row = [&] (const String& label, const String& value, int rightMargin = 0)
        {
            const Font f (FontOptions (12.5f));
            const int valueW = width - labelW - rightMargin;
            const int lines = narrow ? jmin (3, linesFor (value, f, valueW)) : 1;
            const int h = lines == 1 ? 22 : 6 + lines * 16;
            put (label, { 0, y, labelW, 22 }, f, dim, Justification::centredLeft);
            put (value, { labelW, y + (lines == 1 ? 0 : 3), valueW, lines == 1 ? 22 : h - 6 }, f, Palette::text,
                  lines == 1 ? Justification::centredLeft : Justification::topLeft, lines);
            const int top = y;
            y += h;
            return top;
        };
        auto para = [&] (const String& t, const auto& fo, Colour c, int w, int x = 0)
        {
            const Font f (fo);
            const int lines = linesFor (t, f, w);
            const int h = lines * (int) std::ceil (f.getHeight() + 2.0f);
            put (t, { x, y, w, h }, f, c, Justification::topLeft, lines);
            y += h;
        };

        // name, version, one line about it
        put ("LiveRig Host " + JUCEApplication::getInstance()->getApplicationVersion(), { 0, y, width, 22 }, FontOptions (17.0f, Font::bold), blue, Justification::centredLeft);
        y += 22;
        para ("Host de plugins para shows ao vivo, leve e multi-núcleo: até 128 canais com 10 inserts cada, "
              "áudio ASIO e plugins VST3. Software livre sob a licença GPL-3.0."_t, FontOptions (13.0f), dim, width);
        y += 12;

        // this machine
        heading ("INFORMAÇÕES"_t);
        String device = "Nenhum"_t;
        if (auto* d = engine.deviceManager.getCurrentAudioDevice())
            device = d->getTypeName() + ": " + d->getName() + "  -  " + String (d->getCurrentSampleRate() / 1000.0, 1) + " kHz, "
                   + String (d->getCurrentBufferSizeSamples()) + " amostras";
        row ("Versão"_t, JUCEApplication::getInstance()->getApplicationVersion() + "  (compilado em "_t + String (__DATE__) + ")");
        row ("Dispositivo de áudio"_t, device);
        row ("Canais"_t, String (engine.visibleChannels) + "  -  sem limite de canais nem de inserts (o limite é o seu computador)"_t);
        row ("Plugins"_t, String (plugins) + " VST3, " + String (stills) + " com still");
        row ("Processador"_t, String (SystemStats::getNumCpus()) + " núcleos lógicos  -  " + SystemStats::getCpuModel());
        row ("Pasta de dados"_t, engine.dataDir.getFullPathName());
        if (g == nullptr)   // the button under the path, sized to its label
            openFolder.setBounds (labelW, y + 2, fittedButtonWidth (openFolder), ModalMetrics::buttonHeight);
        y += ModalMetrics::buttonHeight + 8;

        // shortcuts (a keyboard's: not on a phone)
        if (! touchUi())
        {
            heading ("ATALHOS"_t);
            row ("Ctrl+T", "Adicionar um canal"_t);
            row ("Ctrl+N", "Adicionar itens (faixas, buses, grupos, mute, aux, matrizes)..."_t);
            row ("Ctrl+O", "Abrir sessão"_t);
            row ("Ctrl+S / Ctrl+Shift+S", "Salvar / salvar como"_t);
            row ("Ctrl+M", "Alterna entre Rack e Mixer"_t);
            row ("Ctrl+Shift+F", "Liga/desliga o modo fino dos faders"_t);
            row ("Clique / Shift / Ctrl", "Seleciona um canal / um intervalo / adiciona ou remove um"_t);
            row ("Esc", "Limpa a seleção, fecha diálogos e editores"_t);
            y += 14;
        }

        // donation: the key, then (narrow) the button under it
        {
            const int top = y, inner = width - 32;
            const Font body (FontOptions (13.0f));
            const int bodyH = linesFor ("O LiveRig Host é gratuito. Se ele te ajuda nos shows, considere uma doação via Pix."_t, body, inner) * 17;
            const int h = 12 + 22 + bodyH + 4 + 16 + 26 + ModalMetrics::buttonHeight + 12;
            donation = { 0, top, width, h };
            if (g != nullptr)
            {
                g->setColour (amber.withAlpha (0.10f));
                g->fillRoundedRectangle (donation.toFloat(), 8.0f);
                g->setColour (amber.withAlpha (0.6f));
                g->drawRoundedRectangle (donation.toFloat().reduced (0.5f), 8.0f, 1.0f);
            }
            y = top + 12;
            put ("Apoie o projeto"_t, { 16, y, inner, 22 }, FontOptions (15.0f, Font::bold), amber, Justification::centredLeft);
            y += 22;
            para ("O LiveRig Host é gratuito. Se ele te ajuda nos shows, considere uma doação via Pix."_t, body, Palette::text, inner, 16);
            y += 4;
            put ("Chave Pix (e-mail)"_t, { 16, y, inner, 16 }, FontOptions (12.0f), dim, Justification::centredLeft);
            y += 16;
            put (pixKey, { 16, y, narrow ? inner : inner - 200, 26 }, FontOptions (17.0f, Font::bold), Colours::white, Justification::centredLeft);
            if (g == nullptr)
            {
                const int bw = fittedButtonWidth (copyPix);
                copyPix.setBounds (narrow ? Rectangle<int> (16, y + 30, bw, ModalMetrics::buttonHeight)
                                          : Rectangle<int> (width - 16 - bw, y - 11, bw, ModalMetrics::buttonHeight));
            }
            y = top + h + 12;
        }

        // author
        {
            const int top = y, h = narrow ? 112 : 64;
            social = { 0, top, width, h };
            if (g != nullptr)
            {
                g->setColour (card);
                g->fillRoundedRectangle (social.toFloat(), 8.0f);
            }
            put ("Feito por Lucas Silva  -  Instagram"_t, { 16, top + 8, width - 32, 18 }, FontOptions (12.0f), dim, Justification::centredLeft);
            put (instagram, { 16, top + 26, narrow ? width - 32 : width - 206, 20 }, FontOptions (16.0f, Font::bold), Palette::text, Justification::centredLeft);
            if (g == nullptr)
            {
                const int bw = fittedButtonWidth (openInstagram);
                openInstagram.setBounds (narrow ? Rectangle<int> (16, top + 56, bw, ModalMetrics::buttonHeight)
                                                : Rectangle<int> (width - 16 - bw, top + 8, bw, ModalMetrics::buttonHeight));
            }
            y = top + h + 16;
        }

        // libraries: name and licence on a line, what it's for under them when narrow
        heading ("BIBLIOTECAS DE CÓDIGO ABERTO"_t);
        for (auto& lib : libraries)
        {
            const int nameW = narrow ? width - 90 : 170;
            put (String::fromUTF8 (lib.name), { 0, y, nameW, 22 }, FontOptions (13.0f, Font::bold), Palette::text, Justification::centredLeft);
            put (String::fromUTF8 (lib.licence), { width - (narrow ? 90 : 170), y, narrow ? 90 : 170, 22 }, FontOptions (12.0f), blue, Justification::centredRight);
            if (narrow)
            {
                y += 20;
                put (String::fromUTF8 (lib.use), { 0, y, width, 18 }, FontOptions (12.0f), dim, Justification::centredLeft);
                y += 22;
            }
            else
            {
                put (String::fromUTF8 (lib.use), { 170, y, width - 340, 22 }, FontOptions (12.0f), dim, Justification::centredLeft);
                y += 22;
            }
        }
        y += 6;
        para ("Os textos completos das licenças acompanham o código-fonte de cada biblioteca. "
              "O ASIO SDK é usado sob a GPLv3; ASIO e VST são marcas da Steinberg Media Technologies GmbH."_t, FontOptions (11.5f), dim, width);
        return y + 8;
    }

    Engine& engine;
    int plugins = 0, stills = 0;
    Rectangle<int> donation, social;
    TextButton copyPix { "Copiar chave Pix"_t }, openInstagram { "Abrir Instagram"_t }, openFolder { "Abrir pasta"_t };
};

// scrolls the panel when the window is too short for all of it
class AboutView : public Viewport, public FitsContent
{
public:
    explicit AboutView (std::unique_ptr<AboutPanel> p) : panel (std::move (p))
    {
        setViewedComponent (panel.get(), false);
        setScrollBarsShown (true, false);
        setScrollBarThickness (8);
    }
    void resized() override
    {
        Viewport::resized();
        panel->setSize (getMaximumVisibleWidth(), panel->heightFor (getMaximumVisibleWidth()));
    }
    int heightForWidth (int width) override { return panel->heightFor (width - 8); }   // less the scroll bar

private:
    std::unique_ptr<AboutPanel> panel;
};
}

void MainComponent::showAbout()
{
    auto panel = std::make_unique<AboutPanel> (engine, thumbs);
    const int h = panel->heightFor (700);
    auto view = std::make_unique<AboutView> (std::move (panel));
    if (auto* o = Overlay::panel ("Sobre o LiveRig Host"_t, std::move (view), 760, h + 62 + 48))
        o->addButton ("Fechar"_t, true, {});
}
