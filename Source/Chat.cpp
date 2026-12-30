#include "Rack.h"
#include "Overlay.h"
#include "BinaryData.h"
#include <thread>
#include <memory>
#include <atomic>
#include <vector>
#include <map>
#include <string>
#include <cmath>

using namespace juce;
using namespace Palette;

namespace
{
    static const char* defaultChatEndpoint = "https://opencode.ai/inference/go/openai/v1/chat/completions";
    static const char* legacyChatEndpoint = "https://opencode.ai/zen/go/v1/chat/completions";

    struct ChatConfig
    {
        String apiKey, endpoint = defaultChatEndpoint, model = "deepseek-v4.1-flash";
        String sttModel = "large-v3-turbo", sttLanguage = "pt-BR", reasoning = "low";
        String session;   // stable x-opencode-session, required by OpenCode Go routing
    };

    void saveChatConfig (const File& f, const ChatConfig& c);

    ChatConfig loadChatConfig (const File& f)
    {
        ChatConfig c;
        c.session = Uuid().toString();
        if (! f.existsAsFile()) return c;
        bool changed = false;
        bool hasReasoning = false;
        const auto v = JSON::parse (f.loadFileAsString());
        if (auto* o = v.getDynamicObject())
        {
            c.apiKey = o->getProperty ("apiKey").toString();
            c.endpoint = o->getProperty ("endpoint").toString();
            c.model = o->getProperty ("model").toString();
            c.sttModel = o->getProperty ("sttModel").toString();
            c.sttLanguage = o->getProperty ("sttLanguage").toString();
            hasReasoning = o->hasProperty ("reasoning");
            c.reasoning = o->getProperty ("reasoning").toString();
            c.session = o->getProperty ("session").toString();
        }
        if (c.endpoint.isEmpty() || c.endpoint == legacyChatEndpoint) { c.endpoint = defaultChatEndpoint; changed = true; }
        if (c.model.isEmpty()) c.model = "deepseek-v4.1-flash";
        if (c.sttModel.isEmpty()) c.sttModel = "large-v3-turbo";
        else if (c.sttModel.equalsIgnoreCase ("small")) { c.sttModel = "large-v3-turbo"; changed = true; }
        if (c.sttLanguage.isEmpty() || c.sttLanguage.equalsIgnoreCase ("pt")) { c.sttLanguage = "pt-BR"; changed = true; }
        if (! hasReasoning) { c.reasoning = "low"; changed = true; }
        if (c.session.isEmpty()) { c.session = Uuid().toString(); changed = true; }
        if (changed) saveChatConfig (f, c);
        return c;
    }

    void saveChatConfig (const File& f, const ChatConfig& c)
    {
        auto* o = new DynamicObject();
        o->setProperty ("apiKey", c.apiKey);
        o->setProperty ("endpoint", c.endpoint);
        o->setProperty ("model", c.model);
        o->setProperty ("sttModel", c.sttModel);
        o->setProperty ("sttLanguage", c.sttLanguage);
        o->setProperty ("reasoning", c.reasoning);
        o->setProperty ("session", c.session);
        f.getParentDirectory().createDirectory();
        f.replaceWithText (JSON::toString (var (o), true));
    }

    class ChatSettingsPanel : public Component
    {
    public:
        explicit ChatSettingsPanel (const ChatConfig& c)
        {
            for (auto* l : { &keyLabel, &epLabel, &modelLabel, &reasoningLabel, &sttModelLabel, &sttLangLabel })
            {
                l->setColour (Label::textColourId, text);
                l->setFont (FontOptions (14.0f, Font::bold));
                addAndMakeVisible (l);
            }
            keyLabel.setText ("OpenCode Go API key", dontSendNotification);
            epLabel.setText ("Endpoint", dontSendNotification);
            modelLabel.setText ("Model ID", dontSendNotification);
            reasoningLabel.setText ("Reasoning", dontSendNotification);
            sttModelLabel.setText ("Whisper model", dontSendNotification);
            sttLangLabel.setText ("Speech language", dontSendNotification);
            key.setText (c.apiKey, false);
            key.setPasswordCharacter ('*');
            originalSession = c.session;
            endpoint.setText (c.endpoint, false);
            model.setText (c.model, false);
            reasoning.addItem ("Default", 1);
            reasoning.addItem ("Low", 2);
            reasoning.addItem ("Medium", 3);
            reasoning.addItem ("High", 4);
            reasoning.addItem ("Max", 5);
            const auto r = c.reasoning.toLowerCase();
            reasoning.setSelectedId (r == "low" ? 2 : r == "medium" ? 3 : r == "high" ? 4
                                   : r == "max" ? 5 : 1, dontSendNotification);
            sttModel.setText (c.sttModel, false);
            sttLang.setText (c.sttLanguage, false);
            for (auto* e : { &key, &endpoint, &model, &sttModel, &sttLang })
            {
                e->setFont (FontOptions (15.0f));
                e->setIndents (8, 6);
                addAndMakeVisible (e);
            }
            reasoning.setColour (ComboBox::textColourId, text);
            addAndMakeVisible (reasoning);
        }
        ChatConfig getConfig() const
        {
            ChatConfig c;
            c.apiKey = key.getText().trim();
            c.endpoint = endpoint.getText().trim();
            c.model = model.getText().trim();
            c.sttModel = sttModel.getText().trim();
            c.sttLanguage = sttLang.getText().trim();
            c.session = originalSession;
            switch (reasoning.getSelectedId())
            {
                case 2: c.reasoning = "low"; break;
                case 3: c.reasoning = "medium"; break;
                case 4: c.reasoning = "high"; break;
                case 5: c.reasoning = "max"; break;
                default: c.reasoning = {}; break;
            }
            if (c.endpoint.isEmpty()) c.endpoint = defaultChatEndpoint;
            if (c.model.isEmpty()) c.model = "deepseek-v4.1-flash";
            if (c.sttModel.isEmpty()) c.sttModel = "large-v3-turbo";
            if (c.sttLanguage.isEmpty()) c.sttLanguage = "pt-BR";
            return c;
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (10);
            auto row = r.removeFromTop (30);
            keyLabel.setBounds (row.removeFromLeft (150));
            key.setBounds (row);
            r.removeFromTop (8);
            row = r.removeFromTop (30);
            epLabel.setBounds (row.removeFromLeft (150));
            endpoint.setBounds (row);
            r.removeFromTop (8);
            row = r.removeFromTop (30);
            modelLabel.setBounds (row.removeFromLeft (150));
            model.setBounds (row);
            r.removeFromTop (8);
            row = r.removeFromTop (30);
            reasoningLabel.setBounds (row.removeFromLeft (150));
            reasoning.setBounds (row);
            r.removeFromTop (8);
            row = r.removeFromTop (30);
            sttModelLabel.setBounds (row.removeFromLeft (150));
            sttModel.setBounds (row);
            r.removeFromTop (8);
            row = r.removeFromTop (30);
            sttLangLabel.setBounds (row.removeFromLeft (150));
            sttLang.setBounds (row);
        }
        void paint (Graphics& g) override { juce::ignoreUnused (g); }   // the overlay panel is the only surface

    private:
        CentredTextEditor key, endpoint, model, sttModel, sttLang;
        ComboBox reasoning;        String originalSession;
        Label keyLabel, epLabel, modelLabel, reasoningLabel, sttModelLabel, sttLangLabel;
    };

    var toolDefinitions()
    {
        Array<var> tools;

        auto addTool = [&] (const String& name, const String& desc, DynamicObject* props, Array<var> required)
        {
            auto* tool = new DynamicObject();
            tool->setProperty ("type", "function");
            auto* fn = new DynamicObject();
            fn->setProperty ("name", name);
            fn->setProperty ("description", desc);
            auto* schema = new DynamicObject();
            schema->setProperty ("type", "object");
            schema->setProperty ("properties", var (props));
            if (! required.isEmpty()) schema->setProperty ("required", required);
            fn->setProperty ("parameters", var (schema));
            tool->setProperty ("function", var (fn));
            tools.add (var (tool));
        };

        auto* cmdProps = new DynamicObject();
        auto* script = new DynamicObject();
        script->setProperty ("type", "string");
        script->setProperty ("description",
            "Compact command script. One command per line or separated by ';'. "
            "NEVER spend a tool call per channel/item: put the whole batch in one script. "
            "Read: read <types> [filter] [limit], ls [kind] [limit]. "
            "Change: sel, gain, pan, mute, pafl, send, auxsend, mtxsend, sof, add, rm, ren, colour, io, "
            "plugin load|rm|mv|cp|params|set|programs|program|presets|preset, close, gainmode, "
            "console connect|off|show, gainhw, save, load, shot. "
            "Targets: #id, name/substring, input N, bus N, aux N, mtx N, master. Bus/aux/matrix/slot are 1-based. "
            "Call help for the full grammar.");
        cmdProps->setProperty ("script", var (script));
        auto* visible = new DynamicObject();
        visible->setProperty ("type", "boolean");
        visible->setProperty ("description", "Set true ONLY when the user explicitly asked to open/show something on screen (insert screen, plugin editor). Otherwise omit it: work runs without opening any window.");
        cmdProps->setProperty ("visible", var (visible));
        addTool ("liverig_cmd",
                 "Read or change LiveRig. Use compact commands; batch with new lines or ';'. Prefer this over chatty JSON.",
                 cmdProps, { "script" });

        auto* readProps = new DynamicObject();
        auto* what = new DynamicObject();
        what->setProperty ("type", "string");
        what->setProperty ("description", "overview|channels|channel|groups|mute|console|overlays|profiles|recorder|plugins|vsts");
        readProps->setProperty ("what", var (what));
        auto* filter = new DynamicObject();
        filter->setProperty ("type", "string");
        filter->setProperty ("description", "Channel exact/partial name, #id, input/bus/aux/mtx N, or a kind for channels");
        readProps->setProperty ("target", var (filter));
        auto* limit = new DynamicObject();
        limit->setProperty ("type", "integer");
        limit->setProperty ("description", "Maximum lines for channels (default 40)");
        readProps->setProperty ("limit", var (limit));
        addTool ("liverig_read",
                 "Compact read: overview, channel list/detail, groups, mute groups, console, overlays, profiles, recorder, installed plugins.",
                 readProps, { "what" });

        auto* helpProps = new DynamicObject();
        addTool ("liverig_help", "Return the exact compact command grammar and target rules.", helpProps, {});
        return var (tools);
    }

    static bool looksLikeCommand (const String& s)
    {
        for (const auto* w : { "crie", "criar", "coloque", "colocar", "carregue", "carregar",
                               "adicione", "adicionar", "remova", "remover", "ajuste", "ajustar",
                               "mude", "mudar", "faça", "faca", "monte", "montar", "configure", "configurar",
                               "selecione", "selecionar", "ative", "desative", "nomeie", "renomeie",
                               "apague", "delete", "set ", "add ", "create ", "load ", "insert ",
                               "remove ", "rename ", "make ", "put ", "change ", "adjust ", "mute ", "unmute ", "solo " })
            if (s.containsIgnoreCase (w)) return true;
        return false;
    }

    static String systemPrompt()
    {
        return "You control LiveRig Host, a professional digital mixer. You are an operator, not an assistant: "
               "execute the request immediately with tools, without asking questions or requesting confirmation. "
               "If a detail was not supplied (input number, output, colour, preset, etc.), choose a sensible default "
               "or skip that step silently; never ask the user to clarify. If the user gives a list of channels, "
               "plugins or presets, act on every item. Resolve plugin names with read vsts/plugins (partial names are "
               "fine); inspect factory presets with plugin programs and LiveRig presets with plugin presets; the same "
               "plugin has the same factory programs on every track, so list them once and reuse the names. When asked "
               "to create channels, use add track <name> for each one; never repurpose or rename existing tracks to "
               "pretend they were created. Do not open editor windows or insert modals unless asked. Batch as "
               "many commands as possible into one liverig_cmd script (new lines or ';') so the work takes one or two "
               "tool rounds; do not call tools one item at a time. Do not answer with a plan before acting: call "
               "liverig_cmd first. Never invent channel ids; use names or #ids from reads. Physical UI24R gains are "
               "integer dB. Native/VST insert parameters: plugin params then plugin set by name or index. When the "
               "work is done, reply with one short summary of what was created/changed, and briefly mention anything "
               "skipped. Keep replies short. By default do NOT open windows: run every action invisibly. Set liverig_cmd visible=true only when the user explicitly asks to open or show an insert screen or plugin editor.";
    }

    struct PendingCall
    {
        WaitableEvent done;
        var value;
    };

    var callMain (MainComponent* owner, std::shared_ptr<std::atomic<bool>> alive, const var& request, int timeoutMs = 15000)
    {
        auto pending = std::make_shared<PendingCall>();
        MessageManager::callAsync ([pending, owner, alive, request = var (request)]() mutable
        {
            if (alive->load() && owner != nullptr)
            {
                auto* o = request.getDynamicObject();
                const auto method = o != nullptr ? o->getProperty ("method").toString() : String();
                if (method == "state")
                    pending->value = owner->automationState();
                else if (method == "cmd")
                    pending->value = owner->automationCommand (o->getProperty ("script").toString());
                else if (method == "read")
                    pending->value = owner->automationRead (o->getProperty ("what").toString(),
                                                            o->getProperty ("target").toString(),
                                                            (int) o->getProperty ("limit"));
                else
                    pending->value = owner->automationAction (request);
            }
            else
            {
                auto* e = new DynamicObject();
                e->setProperty ("ok", false);
                e->setProperty ("error", "LiveRig chat is closing");
                pending->value = var (e);
            }
            pending->done.signal();
        });
        const auto deadline = Time::getMillisecondCounterHiRes() + timeoutMs;
        while (! pending->done.wait (50))
            if (Time::getMillisecondCounterHiRes() > deadline || ! alive->load()) break;
        return pending->value;
    }

    var postChat (const ChatConfig& cfg, const Array<var>& messages, String& error,
                  const std::function<void (const String&)>& onContent,
                  bool allowTools = true, bool forceTools = false)
    {
        auto* root = new DynamicObject();
        root->setProperty ("model", cfg.model);
        Array<var> all;
        auto* sys = new DynamicObject();
        sys->setProperty ("role", "system");
        sys->setProperty ("content", systemPrompt());
        all.add (var (sys));
        all.addArray (messages);
        root->setProperty ("messages", all);
        if (allowTools)
        {
            root->setProperty ("tools", toolDefinitions());
            root->setProperty ("tool_choice", forceTools ? "required" : "auto");
        }
        root->setProperty ("temperature", 0.2);
        root->setProperty ("stream", true);
        if (cfg.reasoning.isNotEmpty()) root->setProperty ("reasoning_effort", cfg.reasoning);
        const auto body = JSON::toString (var (root), true);

        auto url = URL (cfg.endpoint).withPOSTData (body);
        int status = 0;
        auto options = URL::InputStreamOptions (URL::ParameterHandling::inPostData)
                           .withExtraHeaders ("Authorization: Bearer " + cfg.apiKey + "\r\n"
                                              "Content-Type: application/json\r\n"
                                              "Accept: text/event-stream\r\n"
                                              "x-opencode-session: " + cfg.session + "\r\n"
                                              "User-Agent: LiveRigHost/1.0\r\n")
                           .withConnectionTimeoutMs (120000)
                           .withStatusCode (&status);
        auto stream = url.createInputStream (options);
        if (stream == nullptr)
        {
            error = "Não foi possível conectar ao OpenCode Go."_t;
            return {};
        }

        struct CallParts { String id, name, args; };
        std::map<int, CallParts> calls;
        String content;
        String finishReason;
        std::string lineBytes;

        auto processLine = [&] (const String& rawLine)
        {
            auto line = rawLine.trimEnd();
            if (line.isEmpty()) return;
            if (line.startsWith ("data:"))
            {
                line = line.substring (5).trimStart();
            }
            if (line.isEmpty() || line == "[DONE]") return;
            if (! line.startsWith ("{")) return;
            const auto json = JSON::parse (line);
            auto* o = json.getDynamicObject();
            if (o == nullptr) return;
            if (auto* err = o->getProperty ("error").getDynamicObject())
            {
                error = err->getProperty ("message").toString();
                if (error.isEmpty()) error = "Erro do OpenCode Go.";
                return;
            }
            auto* choices = o->getProperty ("choices").getArray();
            if (choices == nullptr || choices->isEmpty()) return;
            auto* choice = choices->getReference (0).getDynamicObject();
            if (choice == nullptr) return;
            auto* delta = choice->getProperty ("delta").getDynamicObject();
            if (delta == nullptr) delta = choice->getProperty ("message").getDynamicObject();
            if (choice->hasProperty ("finish_reason") && ! choice->getProperty ("finish_reason").isVoid())
                finishReason = choice->getProperty ("finish_reason").toString();
            if (delta == nullptr) return;
            if (delta->hasProperty ("content"))
            {
                const auto chunk = delta->getProperty ("content").toString();
                if (chunk.isNotEmpty())
                {
                    content += chunk;
                    if (onContent != nullptr) onContent (chunk);
                }
            }
            if (auto* tcs = delta->getProperty ("tool_calls").getArray())
            {
                int fallbackIndex = 0;
                for (const auto& tcv : *tcs)
                {
                    auto* tc = tcv.getDynamicObject();
                    if (tc == nullptr) continue;
                    const int index = tc->hasProperty ("index") ? (int) tc->getProperty ("index") : fallbackIndex;
                    ++fallbackIndex;
                    auto& p = calls[index];
                    if (tc->hasProperty ("id")) p.id = tc->getProperty ("id").toString();
                    if (auto* fn = tc->getProperty ("function").getDynamicObject())
                    {
                        const auto n = fn->getProperty ("name").toString();
                        if (n.isNotEmpty())
                        {
                            if (p.name.isEmpty()) p.name = n;
                            else if (n != p.name && ! p.name.endsWith (n)) p.name += n;
                        }
                        if (fn->hasProperty ("arguments")) p.args += fn->getProperty ("arguments").toString();
                    }
                }
            }
        };

        char buffer[4096];
        for (;;)
        {
            const int n = stream->read (buffer, (int) sizeof (buffer));
            if (n <= 0) break;
            for (int i = 0; i < n; ++i)
            {
                const char c = buffer[i];
                if (c == '\n')
                {
                    if (! lineBytes.empty()) processLine (String::fromUTF8 (lineBytes.data(), (int) lineBytes.size()));
                    lineBytes.clear();
                }
                else if (c != '\r')
                {
                    lineBytes.push_back (c);
                }
            }
        }
        if (! lineBytes.empty()) processLine (String::fromUTF8 (lineBytes.data(), (int) lineBytes.size()));

        if (status < 200 || status >= 300)
        {
            if (error.isEmpty())
                error = "OpenCode Go respondeu HTTP " + String (status);
            return {};
        }
        if (error.isNotEmpty()) return {};

        auto* msg = new DynamicObject();
        msg->setProperty ("role", "assistant");
        if (content.isNotEmpty() || calls.empty()) msg->setProperty ("content", content);
        if (! calls.empty())
        {
            Array<var> list;
            for (auto& it : calls)
            {
                auto& p = it.second;
                auto* call = new DynamicObject();
                call->setProperty ("id", p.id);
                call->setProperty ("type", "function");
                auto* fn = new DynamicObject();
                fn->setProperty ("name", p.name);
                fn->setProperty ("arguments", p.args);
                call->setProperty ("function", var (fn));
                list.add (var (call));
            }
            msg->setProperty ("tool_calls", list);
        }
        if (content.isEmpty() && calls.empty())
            error = finishReason == "length"
                        ? "A resposta atingiu o limite de tokens antes de gerar texto. Tente um pedido menor."
                        : "O modelo não retornou texto nem ferramentas.";
        return var (msg);
    }

    class VoiceCapture : public AudioIODeviceCallback
    {
    public:
        explicit VoiceCapture (AudioDeviceManager& d) : dm (d) {}
        ~VoiceCapture() override { cancel(); }

        bool start (int activeInput)
        {
            cancel();
            auto* d = dm.getCurrentAudioDevice();
            if (d == nullptr || activeInput < 0 || activeInput >= d->getActiveInputChannels().countNumberOfSetBits())
                return false;
            rate = d->getCurrentSampleRate();
            index = activeInput;
            maxSamples = (int) (rate * 30.0);
            buffer.assign ((size_t) maxSamples, 0.0f);
            count = 0;
            level.store (0.0f);
            recording = true;
            dm.addAudioCallback (this);
            return true;
        }
        File stopAndSave (const File& wavFile)
        {
            recording = false;
            dm.removeAudioCallback (this);
            level.store (0.0f);
            int used = 0;
            {
                const SpinLock::ScopedLockType l (lock);
                used = count;
            }
            if (used < (int) (rate * 0.15)) return {};
            AudioBuffer<float> b (1, used);
            {
                const SpinLock::ScopedLockType l (lock);
                b.copyFrom (0, 0, buffer.data(), used);
            }
            wavFile.deleteFile();
            std::unique_ptr<OutputStream> out (wavFile.createOutputStream());
            if (out == nullptr) return {};
            WavAudioFormat fmt;
            auto opts = AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (1).withBitsPerSample (16);
            std::unique_ptr<AudioFormatWriter> writer (fmt.createWriterFor (out, opts));
            if (writer == nullptr) return {};
            writer->writeFromAudioSampleBuffer (b, 0, used);
            writer.reset();
            return wavFile;
        }
        void cancel()
        {
            if (recording.exchange (false))
                dm.removeAudioCallback (this);
            const SpinLock::ScopedLockType l (lock);
            count = 0;
            level.store (0.0f);
        }
        float getLevel() const { return level.load(); }
        void audioDeviceAboutToStart (AudioIODevice* d) override
        {
            if (d != nullptr) rate = d->getCurrentSampleRate();
        }
        void audioDeviceStopped() override {}
        void audioDeviceIOCallbackWithContext (const float* const* input, int numInputs, float* const*, int,
                                               int numSamples, const AudioIODeviceCallbackContext&) override
        {
            if (! recording.load()) return;
            if (index < 0 || index >= numInputs || input == nullptr || input[index] == nullptr) return;
            const SpinLock::ScopedTryLockType l (lock);
            if (! l.isLocked()) return;
            const int n = jmin (numSamples, maxSamples - count);
            if (n <= 0) return;
            const auto range = FloatVectorOperations::findMinAndMax (input[index], n);
            const float peak = jmax (std::abs (range.getStart()), std::abs (range.getEnd()));
            level.store (jmax (peak, level.load() * 0.86f));
            FloatVectorOperations::copy (buffer.data() + count, input[index], n);
            count += n;
        }

    private:
        AudioDeviceManager& dm;
        SpinLock lock;
        std::vector<float> buffer;
        std::atomic<bool> recording { false };
        std::atomic<float> level { 0.0f };
        int index = -1, count = 0, maxSamples = 0;
        double rate = 48000.0;
    };

    class InputVu : public Component, private Timer, public SettableTooltipClient
    {
    public:
        InputVu() { startTimerHz (30); }
        std::function<float()> source;
        void paint (Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (meterBg);
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (border);
            g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
            const auto inner = r.reduced (4.0f, 7.0f);
            const int segs = 18;
            const auto gap = 2.0f;
            const auto w = (inner.getWidth() - gap * (float) (segs - 1)) / (float) segs;
            const float db = Decibels::gainToDecibels (level, -60.0f);
            const float norm = jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
            const int lit = roundToInt (norm * (float) segs);
            const float peakDb = Decibels::gainToDecibels (peak, -60.0f);
            const float peakNorm = jlimit (0.0f, 1.0f, (peakDb + 60.0f) / 60.0f);
            const int peakSeg = roundToInt (peakNorm * (float) segs) - 1;
            for (int i = 0; i < segs; ++i)
            {
                const auto x = inner.getX() + (float) i * (w + gap);
                Rectangle<float> seg (x, inner.getY(), w, inner.getHeight());
                const bool on = i < lit;
                const auto zone = (float) i / (float) segs;
                auto c = zone > 0.88f ? Colour (229, 54, 46) : zone > 0.72f ? amber : Colour (82, 200, 118);
                g.setColour (on ? c : off.withAlpha (0.45f));
                g.fillRoundedRectangle (seg, 1.0f);
                if (i == peakSeg && peakNorm > 0.02f)
                {
                    g.setColour (text.withAlpha (0.9f));
                    g.fillRect (seg.withHeight (2.0f));
                }
            }
        }

    private:
        void timerCallback() override
        {
            const float in = source != nullptr ? source() : 0.0f;
            level = jmax (in, level * 0.82f);
            if (in >= peak) peak = in;
            else peak *= 0.985f;
            repaint();
        }
        float level = 0.0f, peak = 0.0f;
    };

    class SpinnerOverlay : public Component, private Timer
    {
    public:
        SpinnerOverlay() { setInterceptsMouseClicks (false, false); }
        void start()
        {
            if (! isVisible()) setVisible (true);
            toFront (false);
            if (! isTimerRunning()) startTimerHz (30);
        }
        void stop()
        {
            stopTimer();
            setVisible (false);
        }
        void paint (Graphics& g) override
        {
            g.fillAll (bg.withAlpha (0.45f));
            const auto c = getLocalBounds().toFloat().getCentre();
            const float r = 18.0f;
            const int dots = 12;
            for (int i = 0; i < dots; ++i)
            {
                const float a = angle + (float) i * MathConstants<float>::twoPi / (float) dots;
                const float alpha = 0.18f + 0.82f * ((float) i / (float) (dots - 1));
                const Point<float> p1 (c.x + std::sin (a) * (r - 7.0f), c.y - std::cos (a) * (r - 7.0f));
                const Point<float> p2 (c.x + std::sin (a) * r, c.y - std::cos (a) * r);
                g.setColour (sel.withAlpha (alpha));
                g.drawLine (Line<float> (p1, p2), 3.0f);
            }
            g.setColour (text);
            g.setFont (FontOptions (14.0f, Font::bold));
            g.drawText ("pensando...", Rectangle<int> (0, roundToInt (c.y + r + 12.0f), getWidth(), 22),
                        Justification::centredTop, false);
        }

    private:
        void timerCallback() override
        {
            angle += 0.18f;
            if (angle > MathConstants<float>::twoPi) angle -= MathConstants<float>::twoPi;
            repaint();
        }
        float angle = 0.0f;
    };

    static String runSpeechToText (const File& script, const File& wav, const ChatConfig& cfg,
                                   const std::shared_ptr<std::atomic<bool>>& cancel, String& error)
    {
        ChildProcess proc;
        const auto command = "python \"" + script.getFullPathName() + "\" --wav \"" + wav.getFullPathName()
                             + "\" --model \"" + cfg.sttModel + "\" --language \"" + cfg.sttLanguage + "\"";
        if (! proc.start (command))
        {
            error = "não foi possível iniciar o Python"_t;
            return {};
        }
        std::atomic<bool> done { false };
        std::atomic<int> why { 0 };   // 1 = cancelled, 2 = timed out
        std::thread watchdog ([&proc, &done, &why, cancel]
        {
            const auto deadline = Time::getMillisecondCounterHiRes() + 180000.0;
            while (! done.load())
            {
                if (cancel != nullptr && cancel->load()) { why.store (1); proc.kill(); break; }
                if (Time::getMillisecondCounterHiRes() > deadline) { why.store (2); proc.kill(); break; }
                Thread::sleep (50);
            }
        });
        const auto output = proc.readAllProcessOutput();
        done.store (true);
        watchdog.join();
        proc.waitForProcessToFinish (1000);
        if (why.load() == 1) { error = "cancelado"_t; return {}; }
        if (why.load() == 2)
        {
            error = "STT excedeu 180 s. Na primeira vez o faster-whisper baixa o modelo; verifique a internet ou use um modelo menor."_t;
            return {};
        }
        const int start = output.indexOfChar ('{');
        const int end = output.lastIndexOfChar ('}');
        if (start < 0 || end < start)
        {
            error = "o STT não retornou um resultado"_t;
            return {};
        }
        const auto json = JSON::parse (output.substring (start, end + 1));
        if (auto* o = json.getDynamicObject(); o != nullptr)
        {
            if ((bool) o->getProperty ("ok"))
                return o->getProperty ("text").toString().trim();
            const auto e = o->getProperty ("error").toString();
            error = e.isNotEmpty() ? e : "o STT não reconheceu fala"_t;
            return {};
        }
        error = "resposta inválida do STT"_t;
        return {};
    }

    class ChatPanel : public Component
    {
    public:
        ChatPanel (MainComponent& o, File settingsFile, AudioDeviceManager& audioDevice)
            : owner (o), settings (std::move (settingsFile)), config (loadChatConfig (settings)),
              audio (audioDevice), capture (audio)
        {
            sttScript = settings.getSiblingFile ("liverig_stt.py");
            sttScript.replaceWithText (String::fromUTF8 (BinaryData::liverig_stt_py, BinaryData::liverig_stt_pySize));
            transcript.setMultiLine (true, true);
            transcript.setReadOnly (true);
            transcript.setScrollbarsShown (true);
            transcript.setCaretVisible (false);
            transcript.setFont (FontOptions (14.0f));
            transcript.setColour (TextEditor::backgroundColourId, meterBg);
            transcript.setColour (TextEditor::textColourId, text);
            addAndMakeVisible (transcript);

            input.setFont (FontOptions (15.0f));
            input.setIndents (8, 6);
            input.setReturnKeyStartsNewLine (false);
            input.setTextToShowWhenEmpty ("Pergunte ou peça uma alteração..."_t, dim);
            input.onReturnKey = [this] { send(); };
            addAndMakeVisible (input);

            sendBtn.setButtonText ("Enviar");
            sendBtn.onClick = [this] { send(); };
            addAndMakeVisible (sendBtn);
            configBtn.setButtonText ("Config");
            configBtn.onClick = [this] { openSettings(); };
            addAndMakeVisible (configBtn);
            clearBtn.setButtonText ("Limpar");
            clearBtn.onClick = [this]
            {
                history.clear();
                transcript.clear();
                status.setText ("Conversa limpa", dontSendNotification);
            };
            addAndMakeVisible (clearBtn);
            status.setColour (Label::textColourId, dim);
            addAndMakeVisible (status);

            inputChoice.setTextWhenNothingSelected ("Sem entrada"_t);
            inputChoice.setTooltip ("Microfone para ditado local"_t);
            addAndMakeVisible (inputChoice);
            ptt.setButtonText ("PTT");
            ptt.setTooltip ("Clique para gravar; clique de novo para transcrever e enviar"_t);
            ptt.setColour (TextButton::buttonColourId, blue.darker (0.2f));
            ptt.onClick = [this]
            {
                if (pttBusy)
                {
                    if (sttCancel != nullptr) sttCancel->store (true);
                    ptt.setEnabled (false);
                    status.setText ("cancelando transcrição..."_t, dontSendNotification);
                }
                else if (pttDown) stopPtt();
                else startPtt();
            };
            addAndMakeVisible (ptt);
            vu.source = [this] { return capture.getLevel(); };
            vu.setTooltip ("Nível do microfone"_t);
            addAndMakeVisible (vu);
            addChildComponent (spinner);
            refreshInputs();
            refreshStatus();
        }
        ~ChatPanel() override { *alive = false; }
        void resized() override
        {
            auto r = getLocalBounds().reduced (10);
            auto top = r.removeFromTop (30);
            configBtn.setBounds (top.removeFromLeft (76));
            top.removeFromLeft (4);
            clearBtn.setBounds (top.removeFromLeft (76));
            top.removeFromLeft (8);
            status.setBounds (top);
            r.removeFromTop (8);
            auto voice = r.removeFromBottom (30);
            inputChoice.setBounds (voice.removeFromLeft (270));
            voice.removeFromLeft (6);
            ptt.setBounds (voice.removeFromLeft (110));
            voice.removeFromLeft (8);
            vu.setBounds (voice.removeFromLeft (150));
            r.removeFromBottom (8);
            auto bottom = r.removeFromBottom (34);
            sendBtn.setBounds (bottom.removeFromRight (88));
            bottom.removeFromRight (6);
            input.setBounds (bottom);
            r.removeFromBottom (8);
            transcript.setBounds (r);
            spinner.setBounds (r);
        }
        void paint (Graphics& g) override { juce::ignoreUnused (g); }   // the overlay panel is the only surface
        void testSend (const String& text) { input.setText (text, false); send(); }
        void testPttDown() { startPtt(); }
        void testPttUp() { stopPtt(); }

    private:
        void refreshInputs()
        {
            inputChoice.clear();
            if (auto* d = audio.getCurrentAudioDevice())
            {
                const auto names = d->getInputChannelNames();
                const auto active = d->getActiveInputChannels();
                int n = 0;
                for (int i = 0; i < names.size(); ++i)
                    if (active[i]) inputChoice.addItem (names[i], ++n);
            }
            if (inputChoice.getNumItems() == 0)
            {
                inputChoice.addItem ("Sem entrada"_t, 1);
                ptt.setEnabled (false);
            }
            else
            {
                inputChoice.setSelectedId (1, dontSendNotification);
                ptt.setEnabled (true);
            }
        }
        void startPtt()
        {
            if (busy || inputChoice.getSelectedId() <= 0) return;
            if (capture.start (inputChoice.getSelectedId() - 1))
            {
                pttDown = true;
                ptt.setButtonText ("Parar"_t);
                ptt.setColour (TextButton::buttonColourId, red);
                inputChoice.setEnabled (false);
                status.setText ("gravando... clique em PTT para enviar"_t, dontSendNotification);
            }
        }
        void stopPtt()
        {
            if (! pttDown) return;
            pttDown = false;
            const auto wav = File::getSpecialLocation (File::tempDirectory).getChildFile ("liverig-dictation.wav");
            const auto saved = capture.stopAndSave (wav);
            ptt.setButtonText ("Transcrevendo..."_t);
            ptt.setColour (TextButton::buttonColourId, amber.darker (0.2f));
            if (saved == File())
            {
                ptt.setButtonText ("PTT");
                ptt.setColour (TextButton::buttonColourId, blue.darker (0.2f));
                ptt.setEnabled (true);
                inputChoice.setEnabled (true);
                status.setText ("nada gravado"_t, dontSendNotification);
                return;
            }
            const auto cfg = config;
            const auto script = sttScript;
            auto aliveCopy = alive;
            pttBusy = true;
            sttCancel = std::make_shared<std::atomic<bool>> (false);
            auto cancel = sttCancel;
            ptt.setButtonText ("Cancelar"_t);
            ptt.setColour (TextButton::buttonColourId, amber.darker (0.2f));
            ptt.setEnabled (true);
            status.setText ("transcrevendo... clique em Cancelar para abortar"_t, dontSendNotification);
            std::thread ([this, aliveCopy, cfg, script, saved, cancel]()
            {
                String error;
                const auto text = runSpeechToText (script, saved, cfg, cancel, error);
                MessageManager::callAsync ([this, aliveCopy, text, error]()
                {
                    if (! aliveCopy->load()) return;
                    pttBusy = false;
                    sttCancel.reset();
                    ptt.setButtonText ("PTT");
                    ptt.setColour (TextButton::buttonColourId, blue.darker (0.2f));
                    ptt.setEnabled (true);
                    inputChoice.setEnabled (true);
                    if (text.isEmpty())
                    {
                        const auto msg = error.isNotEmpty() ? error : "STT não reconheceu fala."_t;
                        status.setText (msg, dontSendNotification);
                        append ("Erro", msg);
                        return;
                    }
                    input.setText (text, false);
                    send();   // automatic: recognised speech goes straight to the LLM
                });
            }).detach();
        }
        void refreshStatus()
        {
            if (busy) spinner.start();
            else spinner.stop();
            if (config.apiKey.isEmpty())
                status.setText ("Configure a API key do OpenCode Go", dontSendNotification);
            else if (busy)
                status.setText ("pensando...", dontSendNotification);
            else
                status.setText (config.model + "  -  " + (config.endpoint.contains ("opencode.ai") ? "OpenCode Go" : config.endpoint),
                                dontSendNotification);
        }
        void append (const String& who, const String& text)
        {
            if (text.trim().isEmpty()) return;
            transcript.moveCaretToEnd();
            transcript.insertTextAtCaret ((transcript.getText().isEmpty() ? "" : "\n\n") + who + ":\n" + text.trim() + "\n");
            transcript.moveCaretToEnd();
        }
        void appendStreamChunk (const String& text)
        {
            if (text.isEmpty()) return;
            transcript.moveCaretToEnd();
            if (! streamOpen)
            {
                transcript.insertTextAtCaret ((transcript.getText().isEmpty() ? String() : String ("\n\n")) + "IA:\n");
                streamOpen = true;
                status.setText ("recebendo...", dontSendNotification);
            }
            transcript.insertTextAtCaret (text);
            transcript.moveCaretToEnd();
        }
        void finishAssistantStream()
        {
            if (! streamOpen) return;
            transcript.moveCaretToEnd();
            transcript.insertTextAtCaret ("\n");
            transcript.moveCaretToEnd();
            streamOpen = false;
        }
        void openSettings()
        {
            auto panel = std::make_unique<ChatSettingsPanel> (config);
            auto* raw = panel.get();
            Overlay::setAllowAboveChat (true);   // the user clicked Config: it belongs above the chat
            auto* o = Overlay::panel ("Chat - OpenCode Go", std::move (panel), 640, 368);
            Overlay::setAllowAboveChat (false);
            if (o == nullptr) return;
            o->toFront (true);   // the user asked for it: above the chat
            o->addButton ("Salvar", true, [this, raw]
            {
                config = raw->getConfig();
                saveChatConfig (settings, config);
                refreshStatus();
            });
        }
        void send()
        {
            if (busy) return;
            if (config.apiKey.isEmpty())
            {
                openSettings();
                return;
            }
            const auto text = input.getText().trim();
            if (text.isEmpty()) return;
            input.clear();
            append ("Você"_t, text);
            auto conversation = history;
            auto* user = new DynamicObject();
            user->setProperty ("role", "user");
            user->setProperty ("content", text);
            conversation.add (var (user));

            busy = true;
            sendBtn.setEnabled (false);
            refreshStatus();
            const auto cfg = config;
            auto aliveCopy = alive;
            auto* ownerPtr = &owner;
            const bool forceFirst = looksLikeCommand (text);
            std::thread ([this, aliveCopy, ownerPtr, cfg, conversation, forceFirst]() mutable
            {
                String error;
                String lastToolSignature;
                int repeatedTools = 0;
                for (int round = 0; round < 16 && aliveCopy->load(); ++round)
                {
                    String pending;
                    double lastFlush = 0.0;
                    bool streamedThisRound = false;
                    auto onContent = [&] (const String& chunk)
                    {
                        if (chunk.isEmpty()) return;
                        streamedThisRound = true;
                        pending += chunk;
                        const auto now = Time::getMillisecondCounterHiRes();
                        if (now - lastFlush < 60.0) return;
                        lastFlush = now;
                        auto out = pending;
                        pending.clear();
                        MessageManager::callAsync ([this, aliveCopy, out]
                        {
                            if (! aliveCopy->load()) return;
                            appendStreamChunk (out);
                        });
                    };
                    const auto message = postChat (cfg, conversation, error, onContent, true, round == 0 && forceFirst);
                    if (error.isNotEmpty()) break;
                    auto* msg = message.getDynamicObject();
                    if (msg == nullptr)
                    {
                        error = "Resposta do OpenCode Go sem mensagem.";
                        break;
                    }
                    if (pending.isNotEmpty())
                    {
                        auto out = pending;
                        pending.clear();
                        MessageManager::callAsync ([this, aliveCopy, out]
                        {
                            if (! aliveCopy->load()) return;
                            appendStreamChunk (out);
                        });
                    }
                    auto* calls = msg->getProperty ("tool_calls").getArray();
                    if (calls != nullptr && ! calls->isEmpty())
                    {
                        String signature;
                        for (const auto& c : *calls)
                            if (auto* call = c.getDynamicObject())
                                if (auto* fn = call->getProperty ("function").getDynamicObject())
                                    signature += fn->getProperty ("name").toString() + "("
                                                 + fn->getProperty ("arguments").toString() + ");";
                        if (signature == lastToolSignature) ++repeatedTools;
                        else { lastToolSignature = signature; repeatedTools = 1; }
                        if (repeatedTools >= 3)
                            break;   // the model is stuck; the final no-tools request below breaks the loop
                        conversation.add (message);
                        for (const auto& c : *calls)
                        {
                            auto* call = c.getDynamicObject();
                            if (call == nullptr) continue;
                            const auto id = call->getProperty ("id").toString();
                            auto* fn = call->getProperty ("function").getDynamicObject();
                            if (fn == nullptr) continue;
                            const auto name = fn->getProperty ("name").toString();
                            const auto argsText = fn->getProperty ("arguments").toString();
                            const auto args = JSON::parse (argsText);
                            var request;
                            auto* r = new DynamicObject();
                            if (name == "liverig_cmd")
                            {
                                r->setProperty ("method", "cmd");
                                r->setProperty ("script", args.getDynamicObject() != nullptr
                                                           ? args.getDynamicObject()->getProperty ("script").toString() : String());
                            }
                            else if (name == "liverig_read")
                            {
                                r->setProperty ("method", "read");
                                if (auto* a = args.getDynamicObject())
                                {
                                    r->setProperty ("what", a->getProperty ("what"));
                                    r->setProperty ("target", a->getProperty ("target"));
                                    r->setProperty ("limit", a->getProperty ("limit"));
                                }
                            }
                            else // liverig_help
                            {
                                r->setProperty ("method", "cmd");
                                r->setProperty ("script", "help");
                            }
                            request = var (r);
                            bool show = false;
                            if (auto* a = args.getDynamicObject())
                                show = (bool) a->getProperty ("visible");
                            Overlay::setSilent (! show);   // AI work opens nothing unless the user asked
                            Overlay::setAllowAboveChat (show);
                            const auto result = callMain (ownerPtr, aliveCopy, request);
                            Overlay::setSilent (false);
                            Overlay::setAllowAboveChat (false);
                            auto* tr = new DynamicObject();
                            tr->setProperty ("role", "tool");
                            tr->setProperty ("tool_call_id", id);
                            tr->setProperty ("content", result.isString() ? result.toString() : JSON::toString (result, true));
                            conversation.add (var (tr));
                        }
                        continue;
                    }
                    const auto answer = msg->getProperty ("content").toString().trim();
                    conversation.add (message);
                    if (! aliveCopy->load()) return;
                    MessageManager::callAsync ([this, aliveCopy, conversation, answer, streamedThisRound]() mutable
                    {
                        if (! aliveCopy->load()) return;
                        history = conversation;
                        if (streamedThisRound) finishAssistantStream();
                        else if (answer.isNotEmpty()) append ("IA", answer);
                        else append ("IA", "Não houve resposta."_t);
                        busy = false;
                        sendBtn.setEnabled (true);
                        refreshStatus();
                    });
                    return;
                }
                if (! aliveCopy->load()) return;
                if (error.isEmpty())
                {
                    // The model kept calling tools. Ask once more with tools disabled so it must answer.
                    String finalError;
                    String pendingFinal;
                    double lastFlush = 0.0;
                    bool streamedFinal = false;
                    auto onFinal = [&] (const String& chunk)
                    {
                        if (chunk.isEmpty()) return;
                        streamedFinal = true;
                        pendingFinal += chunk;
                        const auto now = Time::getMillisecondCounterHiRes();
                        if (now - lastFlush < 60.0) return;
                        lastFlush = now;
                        auto out = pendingFinal;
                        pendingFinal.clear();
                        MessageManager::callAsync ([this, aliveCopy, out]
                        {
                            if (! aliveCopy->load()) return;
                            appendStreamChunk (out);
                        });
                    };
                    auto forced = conversation;
                    auto* note = new DynamicObject();
                    note->setProperty ("role", "system");
                    note->setProperty ("content", "Tool-call limit reached. Answer the user now in plain text using the results above. Do not call tools.");
                    forced.add (var (note));
                    const auto message = postChat (cfg, forced, finalError, onFinal, false);
                    if (pendingFinal.isNotEmpty())
                    {
                        auto out = pendingFinal;
                        pendingFinal.clear();
                        MessageManager::callAsync ([this, aliveCopy, out]
                        {
                            if (! aliveCopy->load()) return;
                            appendStreamChunk (out);
                        });
                    }
                    if (finalError.isEmpty())
                    {
                        if (auto* fm = message.getDynamicObject())
                        {
                            const auto answer = fm->getProperty ("content").toString().trim();
                            auto historyCopy = conversation;
                            historyCopy.add (message);
                            MessageManager::callAsync ([this, aliveCopy, historyCopy, answer, streamedFinal]() mutable
                            {
                                if (! aliveCopy->load()) return;
                                history = historyCopy;
                                if (streamedFinal) finishAssistantStream();
                                else if (answer.isNotEmpty()) append ("IA", answer);
                                else append ("IA", "Não houve resposta."_t);
                                busy = false;
                                sendBtn.setEnabled (true);
                                refreshStatus();
                            });
                            return;
                        }
                    }
                    error = finalError.isNotEmpty() ? finalError : "O chat não terminou a resposta."_t;
                }
                MessageManager::callAsync ([this, aliveCopy, error]()
                {
                    if (! aliveCopy->load()) return;
                    finishAssistantStream();
                    append ("Erro", error.isNotEmpty() ? error : "O chat não terminou a resposta."_t);
                    busy = false;
                    sendBtn.setEnabled (true);
                    refreshStatus();
                });
            }).detach();
        }

        MainComponent& owner;
        File settings;
        ChatConfig config;
        AudioDeviceManager& audio;
        VoiceCapture capture;
        File sttScript;
        TextEditor transcript;
        CentredTextEditor input;
        TextButton sendBtn { "Enviar" }, configBtn { "Config" }, clearBtn { "Limpar" };
        TextButton ptt;
        InputVu vu;
        SpinnerOverlay spinner;
        ComboBox inputChoice;
        Label status;
        Array<var> history;
        bool busy = false, pttDown = false, pttBusy = false, streamOpen = false;
        std::shared_ptr<std::atomic<bool>> sttCancel;
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    };
}

void MainComponent::showChat()
{
    auto panel = std::make_unique<ChatPanel> (*this, engine.dataDir.getChildFile ("chat.json"), engine.deviceManager);
    auto* o = Overlay::panel ("Chat LiveRig - OpenCode Go", std::move (panel), 900, 680);
    if (o != nullptr && touchUi()) o->setFillScreen();
}

void MainComponent::chatSend (const String& text)
{
    std::function<ChatPanel* (Component*)> find = [&] (Component* c) -> ChatPanel*
    {
        if (auto* p = dynamic_cast<ChatPanel*> (c)) return p;
        for (auto* child : c->getChildren())
            if (auto* p = find (child)) return p;
        return nullptr;
    };
    if (auto* p = find (this)) p->testSend (text);
}

void MainComponent::chatPtt (bool down)
{
    std::function<ChatPanel* (Component*)> find = [&] (Component* c) -> ChatPanel*
    {
        if (auto* p = dynamic_cast<ChatPanel*> (c)) return p;
        for (auto* child : c->getChildren())
            if (auto* p = find (child)) return p;
        return nullptr;
    };
    if (auto* p = find (this))
    {
        if (down) p->testPttDown();
        else p->testPttUp();
    }
}
