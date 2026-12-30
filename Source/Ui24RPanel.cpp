#include "Rack.h"
#include "Overlay.h"
#include "Ui24R.h"
#include "ConsoleCatalog.h"
#include <thread>

using namespace juce;
using namespace Palette;

namespace
{
    int hwInputFor (Engine& engine, int ch)
    {
        if (ch < 0 || ch >= engine.numChannels()) return 0;
        const int inL = engine.channel (ch).inL.load();
        return inL >= 10 && inL < 32 ? inL - 9 : 0;   // In 11 -> physical input 1
    }

    String hwLabel (int hw) { return "Input " + String (hw) + " (USB " + String (hw + 10) + ")"; }

    class HwGainPanel : public Component, private Timer
    {
    public:
        HwGainPanel (Ui24RClient& c, int input) : client (c), hw (input)
        {
            title.setText ("Ganho físico  -  " + hwLabel (hw), dontSendNotification);
            title.setFont (FontOptions (16.0f, Font::bold));
            title.setColour (Label::textColourId, text);
            addAndMakeVisible (title);

            gain.setSliderStyle (Slider::LinearHorizontal);
            gain.setTextBoxStyle (Slider::TextBoxRight, false, 84, 26);
            gain.setRange (Ui24RClient::minGainDb, Ui24RClient::maxGainDb, 1.0);
            gain.setNumDecimalPlacesToDisplay (0);
            gain.setColour (Slider::trackColourId, blue);
            gain.setColour (Slider::thumbColourId, blue.brighter (0.25f));
            gain.onValueChange = [this] { client.setGainDb (hw, (float) gain.getValue()); updateLabel(); };
            addAndMakeVisible (gain);

            minus.setButtonText ("-1 dB");
            plus.setButtonText ("+1 dB");
            minus.onClick = [this] { nudge (-1.0f); };
            plus.onClick = [this] { nudge (1.0f); };
            addAndMakeVisible (minus);
            addAndMakeVisible (plus);

            hint.setText ("USB " + String (hw + 10) + " é a entrada física " + String (hw) + ".", dontSendNotification);
            hint.setColour (Label::textColourId, dim);
            addAndMakeVisible (hint);
            if (client.hasGain (hw)) gain.setValue (client.gainDb (hw), dontSendNotification);
            updateLabel();
            startTimerHz (5);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (10);
            title.setBounds (r.removeFromTop (28));
            r.removeFromTop (8);
            auto row = r.removeFromTop (34);
            minus.setBounds (row.removeFromLeft (82));
            row.removeFromLeft (6);
            plus.setBounds (row.removeFromRight (82));
            row.removeFromRight (6);
            gain.setBounds (row);
            hint.setBounds (r.removeFromTop (24));
        }
        void paint (Graphics& g) override { juce::ignoreUnused (g); }   // the overlay panel is the only surface

    private:
        void nudge (float db)
        {
            const float base = client.hasGain (hw) ? client.gainDb (hw) : (float) gain.getValue();
            const float v = jlimit (Ui24RClient::minGainDb, Ui24RClient::maxGainDb, base + db);
            gain.setValue (v, dontSendNotification);
            client.setGainDb (hw, v);
            updateLabel();
        }
        void updateLabel() { gain.setTextValueSuffix (""); }
        void timerCallback() override
        {
            if (! gain.isMouseButtonDown() && client.hasGain (hw))
                gain.setValue (client.gainDb (hw), dontSendNotification);
        }
        Ui24RClient& client;
        int hw;
        Label title, hint;
        Slider gain;
        TextButton minus, plus;
    };

    class Ui24RPanel : public Component, private Timer
    {
    public:
        explicit Ui24RPanel (Ui24RClient& c) : client (c)
        {
            ipLabel.setText ("Console IP", dontSendNotification);
            ipLabel.setColour (Label::textColourId, text);
            addAndMakeVisible (ipLabel);
            ip.setText (client.savedIp(), false);
            ip.setFont (FontOptions (16.0f));
            ip.setIndents (8, 6);
            addAndMakeVisible (ip);

            connect.setButtonText ("Conectar");
            disconnect.setButtonText ("Desconectar");
            scan.setButtonText ("Procurar");
            connect.onClick = [this] { client.connectTo (ip.getText().trim()); };
            disconnect.onClick = [this] { client.disconnect(); };
            scan.onClick = [this] { startScan(); };
            addAndMakeVisible (connect);
            addAndMakeVisible (disconnect);
            addAndMakeVisible (scan);

            status.setFont (FontOptions (15.0f));
            status.setColour (Label::textColourId, dim);
            addAndMakeVisible (status);

            inputLabel.setText ("Entrada física", dontSendNotification);
            inputLabel.setColour (Label::textColourId, text);
            addAndMakeVisible (inputLabel);
            for (int i = 1; i <= 22; ++i)
                input.addItem (hwLabel (i), i);
            input.setSelectedId (1, dontSendNotification);
            input.onChange = [this] { refreshGain (true); };
            addAndMakeVisible (input);

            gain.setSliderStyle (Slider::LinearHorizontal);
            gain.setTextBoxStyle (Slider::TextBoxRight, false, 84, 26);
            gain.setRange (Ui24RClient::minGainDb, Ui24RClient::maxGainDb, 1.0);
            gain.setNumDecimalPlacesToDisplay (0);
            gain.setColour (Slider::trackColourId, blue);
            gain.setColour (Slider::thumbColourId, blue.brighter (0.25f));
            gain.onValueChange = [this]
            {
                client.setGainDb (input.getSelectedId(), (float) gain.getValue());
            };
            addAndMakeVisible (gain);

            hint.setText ("Ganho do pré-amplificador físico do console. USB 11 = entrada física 1.", dontSendNotification);
            hint.setColour (Label::textColourId, dim);
            addAndMakeVisible (hint);

            refresh (true);
            startTimerHz (5);
        }
        ~Ui24RPanel() override { *alive = false; stopTimer(); }
        void resized() override
        {
            auto r = getLocalBounds().reduced (10);
            auto top = r.removeFromTop (32);
            ipLabel.setBounds (top.removeFromLeft (100));
            ip.setBounds (top.removeFromLeft (190));
            top.removeFromLeft (6);
            connect.setBounds (top.removeFromLeft (90));
            top.removeFromLeft (4);
            disconnect.setBounds (top.removeFromLeft (110));
            top.removeFromLeft (4);
            scan.setBounds (top.removeFromLeft (90));
            status.setBounds (r.removeFromTop (24));
            r.removeFromTop (8);
            auto row = r.removeFromTop (30);
            inputLabel.setBounds (row.removeFromLeft (110));
            input.setBounds (row.removeFromLeft (180));
            row.removeFromLeft (8);
            gain.setBounds (row);
            hint.setBounds (r.removeFromTop (24));
        }
        void paint (Graphics& g) override { juce::ignoreUnused (g); }   // the overlay panel is the only surface

    private:
        void refresh (bool force)
        {
            const bool on = client.isConnected();
            status.setText (client.status(), dontSendNotification);
            status.setColour (Label::textColourId, on ? Colours::lightgreen : dim);
            connect.setEnabled (! on);
            disconnect.setEnabled (on);
            if (force || input.getSelectedId() > 0) refreshGain (force);
        }
        void refreshGain (bool force)
        {
            const int hw = input.getSelectedId();
            if (! client.hasGain (hw))
            {
                gain.setEnabled (false);
                if (force) gain.setValue (0.0, dontSendNotification);
                return;
            }
            gain.setEnabled (client.isConnected());
            if (force || ! gain.isMouseButtonDown())
                gain.setValue (client.gainDb (hw), dontSendNotification);
        }
        void timerCallback() override { refresh (false); }
        void startScan()
        {
            scan.setEnabled (false);
            status.setText ("procurando consoles na rede...", dontSendNotification);
            auto alive = this->alive;
            std::thread ([alive, this]
            {
                const auto found = Ui24RClient::scanLocalNetwork();
                MessageManager::callAsync ([alive, this, found]
                {
                    if (! *alive) return;
                    scan.setEnabled (true);
                    if (found.isEmpty())
                    {
                        status.setText ("nenhum console encontrado; digite o IP", dontSendNotification);
                        return;
                    }
                    ip.setText (found[0], false);
                    status.setText ("encontrado: " + found.joinIntoString (", "), dontSendNotification);
                });
            }).detach();
        }

        Ui24RClient& client;
        CentredTextEditor ip;
        Label ipLabel, status, inputLabel, hint;
        TextButton connect { "Conectar" }, disconnect { "Desconectar" }, scan { "Procurar" };
        ComboBox input;
        Slider gain;
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    };
}

//==============================================================================
void MainComponent::showConsoleProfile (int index)
{
    const auto& models = ConsoleCatalog::all();
    if (index < 0 || index >= (int) models.size()) return;
    const auto& m = models[(size_t) index];
    if (m.liveControl)
    {
        showUi24R();
        return;
    }
    Overlay::message ("Perfil de console"_t,
                      m.manufacturer + "  /  " + m.series + "  /  " + m.model + "\n\n"
                      + "Protocolo: "_t + m.protocol + "\n"
                      + "Entradas: "_t + String (m.inputs) + "\n\n"
                      + "O perfil está no catálogo. O adaptador de controle ao vivo deste console ainda não está implementado nesta versão."_t);
}

void MainComponent::showUi24R()
{
    if (ui24r == nullptr) return;
    Overlay::panel ("Console UI24R", std::make_unique<Ui24RPanel> (*ui24r), 660, 252);
}

bool RackView::hasUi24RInput (int ch) const
{
    if (ch < 0 || ch >= engine.numChannels()) return false;
    const int inL = engine.channel (ch).inL.load();
    return inL >= 10 && inL < 32;
}

void RackView::showUi24RGain (int ch)
{
    const int hw = hwInputFor (engine, ch);
    if (hw <= 0)
    {
        Overlay::message ("Ganho físico UI24R"_t,
                          "Este canal não tem uma entrada física USB 11-32 patcheada."_t);
        return;
    }
    if (ui24R == nullptr || ! ui24R->isConnected())
    {
        Overlay::message ("UI24R não conectado"_t,
                          "Conecte o console na rede para controlar o ganho do pré-amplificador físico."_t,
                          "Abrir console"_t,
                          [this]
                          {
                              if (auto* mc = findParentComponentOfClass<MainComponent>())
                                  mc->showUi24R();
                          });
        return;
    }
    auto title = "Ganho físico UI24R  -  " + engine.channel (ch).name;
    Overlay::panel (title, std::make_unique<HwGainPanel> (*ui24R, hw), 520, 170);
}
