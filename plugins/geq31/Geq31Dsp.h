#pragma once
// LiveRig GEQ31: a 31-band graphic EQ on the ISO third-octave centres (20 Hz - 20 kHz), each band
// a peaking biquad of +-30 dB, with a shared bandwidth and an output gain. Flat bands cost nothing.
#include "../common/LrDsp.h"

struct Geq31
{
    static constexpr int numBands = 31;
    static constexpr int widthParam = numBands, outputParam = numBands + 1;
    static constexpr int numParams = numBands + 2;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "GQ31";
    static constexpr double maxGain = 30.0;
    // state version 2: the bands went from +-12 to +-30 dB; a version 1 setting keeps its value in dB
    static constexpr uint32_t stateVersion = 2;
    static double migrate (int id, double n, uint32_t from)
    {
        if (from < 2 && id < numBands) return lr::linTo (lr::linFrom (n, -12.0, 12.0), -maxGain, maxGain);
        return n;
    }

    static double freq (int b)
    {
        static const double f[numBands] = { 20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630,
                                             800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000,
                                             12500, 16000, 20000 };
        return f[b];
    }
    // bandwidth: Q 1.5 (wide) .. 9 (narrow); third-octave constant Q is about 4.32
    static double qOf (double n) { return lr::logFrom (n, 1.5, 9.0); }

    static lr::ParamInfo info (int id)
    {
        static std::string names[numParams];
        if (names[0].empty())
        {
            for (int b = 0; b < numBands; ++b)
                names[b] = freq (b) >= 1000.0 ? lr::fmt ("%.3gk", freq (b) / 1000.0) + "Hz" : lr::fmt ("%.3g", freq (b)) + " Hz";
            names[widthParam] = "Width Q";
            names[outputParam] = "Output";
        }
        if (id == widthParam) return { names[id].c_str(), "", lr::logTo (4.32, 1.5, 9.0) };
        if (id == outputParam) return { names[id].c_str(), "dB", lr::linTo (0.0, -24.0, 12.0) };
        return { names[id].c_str(), "dB", 0.5 };
    }

    static std::string toText (int id, double n)
    {
        if (id == widthParam) return lr::fmt ("%.2f", qOf (n));
        if (id == outputParam) return lr::fmt ("%+.1f dB", lr::linFrom (n, -24.0, 12.0));
        return lr::fmt ("%+.1f dB", lr::linFrom (n, -maxGain, maxGain));
    }

    static double fromText (int id, double v)
    {
        if (id == widthParam) return lr::logTo (v, 1.5, 9.0);
        if (id == outputParam) return lr::linTo (v, -24.0, 12.0);
        return lr::linTo (v, -maxGain, maxGain);
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; dirty = true; reset(); }
    void reset() { for (auto& b : bands) b.reset(); }
    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (dirty) update();
        for (int ch = 0; ch < channels && ch < 2; ++ch)
        {
            for (int b = 0; b < numBands; ++b)
                if (on[b]) bands[b].run (io[ch], n, ch);
            if (out != 1.0f)
                for (int i = 0; i < n; ++i) io[ch][i] *= out;
        }
        meters.out = lr::blockPeakDb (io, channels, n);
        meters.pushScope (io, channels, n);   // the panel's RTA
    }

    lr::Meters meters;   // for LiveRig's panel: the output's level and spectrum

private:
    void update()
    {
        const double q = qOf (params[widthParam]);
        for (int b = 0; b < numBands; ++b)
        {
            const double db = lr::linFrom (params[(size_t) b], -maxGain, maxGain);
            const bool now = std::abs (db) > 0.01 && freq (b) < rate * 0.45;
            if (now && ! on[b]) bands[b].reset();
            on[b] = now;
            bands[b].c = lr::design (lr::Shape::peak, rate, freq (b), db, q);
        }
        out = (float) lr::dbToGain (lr::linFrom (params[outputParam], -24.0, 12.0));
        dirty = false;
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    lr::Biquad bands[numBands];
    bool on[numBands] {};
    double rate = 48000.0;
    float out = 1.0f;
    bool dirty = true;
};
