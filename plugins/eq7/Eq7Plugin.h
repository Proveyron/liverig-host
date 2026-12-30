#pragma once
// LiveRig EQ15 as a VST3 (the shared LiveRig wrapper, plugins/common/LrPlugin.h) around Eq7Dsp.h,
// which the standalone app shares. Same class ID and state format as 1.0, so old settings load.
#include "Eq7Dsp.h"
#include "../common/LrDsp.h"

struct Eq15Vst
{
    static constexpr int numParams = eq15::numParams;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "EQ7 ";

    static int bandComponent (int id) { return id >= eq15::newBandsParam ? (id - eq15::newBandsParam) % 3 : id % 3; }

    static lr::ParamInfo info (int id)
    {
        const auto def = eq15::defaults();
        if (id == eq15::hpOnParam || id == eq15::lpOnParam || id == eq15::lowTypeParam || id == eq15::highTypeParam) return { eq15::paramName (id), "", def[(size_t) id], 1 };
        if (id == eq15::hpSlopeParam || id == eq15::lpSlopeParam || id == eq15::lowCutSlopeParam || id == eq15::highCutSlopeParam) return { eq15::paramName (id), "dB/oct", def[(size_t) id], 3 };
        if (id == eq15::hpFreqParam || id == eq15::lpFreqParam) return { eq15::paramName (id), "Hz", def[(size_t) id] };
        if (id == eq15::outputParam) return { eq15::paramName (id), "dB", def[(size_t) id] };
        const int kind = bandComponent (id);
        return { eq15::paramName (id), kind == 0 ? "Hz" : (kind == 1 ? "dB" : ""), def[(size_t) id] };
    }

    static std::string toText (int id, double n)
    {
        if (id == eq15::hpOnParam || id == eq15::lpOnParam) return n > 0.5 ? "On" : "Off";
        if (id == eq15::lowTypeParam) return n > 0.5 ? "HPF" : "Shelf";
        if (id == eq15::highTypeParam) return n > 0.5 ? "LPF" : "Shelf";
        if (id == eq15::hpSlopeParam || id == eq15::lpSlopeParam || id == eq15::lowCutSlopeParam || id == eq15::highCutSlopeParam) return std::to_string (eq15::slopeDb (n)) + " dB/oct";
        if (id == eq15::hpFreqParam) return lr::hzText (lr::logFrom (n, eq15::minHp, eq15::maxHp));
        if (id == eq15::lpFreqParam) return lr::hzText (lr::logFrom (n, eq15::minLp, eq15::maxLp));
        if (id == eq15::outputParam) return lr::fmt ("%+.1f dB", eq15::outFromNorm (n));
        const int kind = bandComponent (id);
        if (kind == 0) return lr::hzText (eq15::freqFromNorm (n));
        if (kind == 1) return lr::fmt ("%+.1f dB", eq15::gainFromNorm (n));
        return lr::fmt ("%.2f", eq15::qFromNorm (n));
    }

    static double fromText (int id, double v)
    {
        if (id == eq15::hpOnParam || id == eq15::lpOnParam || id == eq15::lowTypeParam || id == eq15::highTypeParam) return v > 0.5 ? 1.0 : 0.0;
        if (id == eq15::hpSlopeParam || id == eq15::lpSlopeParam || id == eq15::lowCutSlopeParam || id == eq15::highCutSlopeParam) return lr::clamp01 ((v / 12.0 - 1.0) / 3.0);
        if (id == eq15::hpFreqParam) return lr::logTo (v, eq15::minHp, eq15::maxHp);
        if (id == eq15::lpFreqParam) return lr::logTo (v < 100.0 ? v * 1000.0 : v, eq15::minLp, eq15::maxLp);
        if (id == eq15::outputParam) return eq15::clamp01 (eq15::outToNorm (v));
        const int kind = bandComponent (id);
        if (kind == 0) return eq15::clamp01 (eq15::freqToNorm (v < 20.0 ? v * 1000.0 : v));   // "2.5" means 2.5 kHz
        if (kind == 1) return eq15::clamp01 (eq15::gainToNorm (v));
        return eq15::clamp01 (eq15::qToNorm (v));
    }

    void prepare (double rate, int) { eq.prepare (rate); }
    void reset() { eq.reset(); }
    void setParam (int id, double n) { eq.setParam (id, n); }
    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        eq.process (io, channels, n);
        meters.out = lr::blockPeakDb (io, channels, n);
        meters.pushScope (io, channels, n);   // the panel's RTA
    }

    eq15::Processor eq;
    lr::Meters meters;   // for LiveRig's panel: the output's level and spectrum
};
