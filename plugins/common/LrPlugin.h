#pragma once
// The VST3 side of every LiveRig plugin: one SingleComponentEffect (processor and controller in
// one object) around a plain C++ DSP class, written against the VST3 SDK only (no JUCE inside), so
// the same plugin builds for Windows and for Android.
//
// A DSP class provides:
//   static constexpr int numParams;          normalised 0..1 parameters, ids 0..numParams-1
//   static constexpr bool hasSidechain;      adds a stereo "Sidechain" aux input
//   static constexpr char stateTag[5];       4 characters at the start of the saved state
//   static ParamInfo info (int id);          name, units, default (normalised), step count
//   static std::string toText (int id, double normalised);
//   static double fromText (int id, double typedValue);   -> normalised
//   void prepare (double sampleRate, int maxBlock);  void reset();
//   void setParam (int id, double normalised);
//   void process (float* const* io, int numChannels, const float* const* side, int numSideChannels, int numSamples);
//
// State: stateTag, uint32 version 1, then every parameter as a float (normalised). Loading reads
// as many as are saved, so adding parameters at the end keeps old settings working.
#include "LrDsp.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "public.sdk/source/vst/vstparameters.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace lr
{
template <class Dsp>
class Plugin : public Steinberg::Vst::SingleComponentEffect
{
public:
    using ParamValue = Steinberg::Vst::ParamValue;
    static Steinberg::FUnknown* createInstance (void*) { return (Steinberg::Vst::IAudioProcessor*) new Plugin; }

    Plugin()
    {
        for (int i = 0; i < Dsp::numParams; ++i)
            values[(size_t) i] = Dsp::info (i).defaultValue;
    }

    Steinberg::tresult PLUGIN_API initialize (Steinberg::FUnknown* context) SMTG_OVERRIDE
    {
        using namespace Steinberg;
        using namespace Steinberg::Vst;
        const tresult r = SingleComponentEffect::initialize (context);
        if (r != kResultOk)
            return r;
        addAudioInput (STR16 ("Input"), SpeakerArr::kStereo);
        if (Dsp::hasSidechain)
            addAudioInput (STR16 ("Sidechain"), SpeakerArr::kStereo, kAux, 0);   // off until the host turns it on
        addAudioOutput (STR16 ("Output"), SpeakerArr::kStereo);
        for (int id = 0; id < Dsp::numParams; ++id)
        {
            const auto in = Dsp::info (id);
            TChar title[128], units[32];
            UString (title, 128).fromAscii (in.name);
            UString (units, 32).fromAscii (in.units);
            parameters.addParameter (new Param (id, title, units, in.defaultValue, in.steps));
        }
        return kResultOk;
    }

    // main bus mono or stereo (in = out); the sidechain mono or stereo
    Steinberg::tresult PLUGIN_API setBusArrangements (Steinberg::Vst::SpeakerArrangement* ins, Steinberg::int32 numIns,
                                                      Steinberg::Vst::SpeakerArrangement* outs, Steinberg::int32 numOuts) SMTG_OVERRIDE
    {
        using namespace Steinberg::Vst;
        auto monoOrStereo = [] (SpeakerArrangement a) { return a == SpeakerArr::kMono || a == SpeakerArr::kStereo; };
        if (numOuts != 1 || numIns < 1 || numIns > (Dsp::hasSidechain ? 2 : 1) || ins[0] != outs[0] || ! monoOrStereo (ins[0]))
            return Steinberg::kResultFalse;
        if (numIns == 2 && ! monoOrStereo (ins[1]))
            return Steinberg::kResultFalse;
        return SingleComponentEffect::setBusArrangements (ins, numIns, outs, numOuts);
    }

    Steinberg::tresult PLUGIN_API canProcessSampleSize (Steinberg::int32 size) SMTG_OVERRIDE
    {
        return size == Steinberg::Vst::kSample32 ? Steinberg::kResultTrue : Steinberg::kResultFalse;
    }

    Steinberg::tresult PLUGIN_API setupProcessing (Steinberg::Vst::ProcessSetup& setup) SMTG_OVERRIDE
    {
        dsp.prepare (setup.sampleRate, setup.maxSamplesPerBlock);
        for (int i = 0; i < Dsp::numParams; ++i)
            dsp.setParam (i, values[(size_t) i]);
        return SingleComponentEffect::setupProcessing (setup);
    }

    Steinberg::tresult PLUGIN_API setActive (Steinberg::TBool state) SMTG_OVERRIDE
    {
        if (state) dsp.reset();
        return SingleComponentEffect::setActive (state);
    }

    Steinberg::tresult PLUGIN_API process (Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE
    {
        using namespace Steinberg;
        using namespace Steinberg::Vst;
        // parameter changes: the last value of each block
        if (auto* changes = data.inputParameterChanges)
            for (int32 i = 0; i < changes->getParameterCount(); ++i)
                if (auto* queue = changes->getParameterData (i))
                {
                    int32 offset = 0;
                    ParamValue v = 0;
                    if (queue->getPointCount() > 0 && queue->getPoint (queue->getPointCount() - 1, offset, v) == kResultTrue)
                        apply ((int) queue->getParameterId(), v);
                }
        if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0)
            return kResultOk;

        auto& in = data.inputs[0];
        auto& out = data.outputs[0];
        const int channels = (int) (in.numChannels < out.numChannels ? in.numChannels : out.numChannels);
        for (int ch = 0; ch < channels; ++ch)
            if (in.channelBuffers32[ch] != out.channelBuffers32[ch])
                std::memcpy (out.channelBuffers32[ch], in.channelBuffers32[ch], sizeof (float) * (size_t) data.numSamples);

        const float* const* side = nullptr;
        int sideChannels = 0;
        if (Dsp::hasSidechain && data.numInputs > 1 && data.inputs[1].numChannels > 0)
        {
            side = data.inputs[1].channelBuffers32;
            sideChannels = (int) data.inputs[1].numChannels;
        }
        dsp.process (out.channelBuffers32, channels, side, sideChannels, data.numSamples);
        out.silenceFlags = 0;
        return kResultOk;
    }

    Steinberg::tresult PLUGIN_API getState (Steinberg::IBStream* state) SMTG_OVERRIDE
    {
        if (state == nullptr)
            return Steinberg::kResultFalse;
        std::vector<uint8_t> buf (8 + (size_t) Dsp::numParams * 4);
        std::memcpy (buf.data(), Dsp::stateTag, 4);
        const uint32_t version = lr::StateVersion<Dsp>::value;
        std::memcpy (buf.data() + 4, &version, 4);
        for (int i = 0; i < Dsp::numParams; ++i)
        {
            const float v = (float) values[(size_t) i];
            std::memcpy (buf.data() + 8 + i * 4, &v, 4);
        }
        Steinberg::int32 written = 0;
        return state->write (buf.data(), (Steinberg::int32) buf.size(), &written);
    }

    Steinberg::tresult PLUGIN_API setState (Steinberg::IBStream* state) SMTG_OVERRIDE
    {
        if (state == nullptr)
            return Steinberg::kResultFalse;
        std::vector<uint8_t> buf (8 + (size_t) Dsp::numParams * 4 + 64, 0);
        Steinberg::int32 got = 0;
        state->read (buf.data(), (Steinberg::int32) buf.size(), &got);
        if (got < 8 || std::memcmp (buf.data(), Dsp::stateTag, 4) != 0)
            return Steinberg::kResultFalse;
        const int n = (got - 8) / 4;
        uint32_t from = 1;
        std::memcpy (&from, buf.data() + 4, 4);
        for (int i = 0; i < n && i < Dsp::numParams; ++i)
        {
            float v;
            std::memcpy (&v, buf.data() + 8 + i * 4, 4);
            v = (float) lr::loadedValue<Dsp> (i, v, from);
            apply (i, v);
            SingleComponentEffect::setParamNormalized ((Steinberg::Vst::ParamID) i, values[(size_t) i]);
        }
        return Steinberg::kResultOk;
    }

    Steinberg::tresult PLUGIN_API setParamNormalized (Steinberg::Vst::ParamID tag, ParamValue value) SMTG_OVERRIDE
    {
        apply ((int) tag, value);   // one object: the controller's value is the processor's value
        return SingleComponentEffect::setParamNormalized (tag, value);
    }

private:
    void apply (int id, double v)
    {
        if (id < 0 || id >= Dsp::numParams)
            return;
        v = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
        values[(size_t) id] = v;
        dsp.setParam (id, v);
    }

    // shows the DSP's own text for a value, and reads typed values back
    class Param : public Steinberg::Vst::Parameter
    {
    public:
        Param (int id, const Steinberg::Vst::TChar* title, const Steinberg::Vst::TChar* units, double def, int steps)
            : Parameter (title, (Steinberg::Vst::ParamID) id, units, def, steps, Steinberg::Vst::ParameterInfo::kCanAutomate), paramId (id) {}

        void toString (ParamValue n, Steinberg::Vst::String128 string) const SMTG_OVERRIDE
        {
            Steinberg::UString (string, 128).fromAscii (Dsp::toText (paramId, n).c_str());
        }
        bool fromString (const Steinberg::Vst::TChar* string, ParamValue& n) const SMTG_OVERRIDE
        {
            char text[64] {};
            Steinberg::UString (const_cast<Steinberg::Vst::TChar*> (string), 64).toAscii (text, 64);
            const double v = Dsp::fromText (paramId, std::atof (text));
            n = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
            return true;
        }

    private:
        int paramId;
    };

    Dsp dsp;
    std::array<double, Dsp::numParams> values {};
};
}

// One plugin per library. vendor/url/email are LiveRig's; the 4 uint32s are the class ID (never change it).
#define LR_PLUGIN_FACTORY(DspType, a, b, c, d, pluginName, subCategories, version)                                         \
    BEGIN_FACTORY_DEF ("LiveRig", "https://www.instagram.com/lucas.silva.audio", "mailto:pix@lucas-audio.online")        \
        DEF_CLASS2 (INLINE_UID (a, b, c, d), Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, pluginName,     \
                    0, subCategories, version, kVstVersionString, lr::Plugin<DspType>::createInstance)                   \
    END_FACTORY
