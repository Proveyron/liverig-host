#pragma once
// LiveRig EQ15: a 15-band equaliser in plain C++ (no framework), shared by the VST3 plugin and the
// standalone app so both sound and save exactly the same.
//
// Bands: 1 low shelf, 2-14 peaks, 15 high shelf. Each band has frequency, gain and Q (slope for the
// shelves). Band 1 can be a high-pass instead and band 15 a low-pass (Butterworth, 12-48 dB/oct, at the
// band's frequency; its gain unused). Plus an output gain, and a high-pass and a low-pass filter (Butterworth, 12/24/36/48 dB
// per octave, each switchable). Filters are RBJ "Audio EQ Cookbook" biquads, transposed direct
// form II, one set per channel.
//
// The eight extra bands are stored after the original seven bands' parameters (and after the filters),
// so a preset saved by EQ7 loads unchanged, with the new bands flat.
//
// Parameters are kept normalised (0..1), the way VST3 hosts send them; the ranges below turn them
// into Hz, dB and Q.
#include "../common/LrDsp.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace eq15
{
constexpr int numBands = 15;
constexpr int oldBands = 7;
constexpr int newBandsParam = oldBands * 3 + 1 + 6 + 4;   // the appended extra bands start here
constexpr int numParams = newBandsParam + (numBands - oldBands) * 3;
constexpr int maxChannels = 2;

enum class Kind { lowShelf, peak, highShelf };
inline Kind kindOf (int band) { return band == 0 ? Kind::lowShelf : (band == numBands - 1 ? Kind::highShelf : Kind::peak); }

// display order (low to high) -> the stored band slot: the original seven keep their slots (and their
// saved parameter ids), the eight new bands take the appended slots
inline int slotOf (int band)
{
    static const int slots[numBands] = { 7, 8, 0, 9, 1, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14 };
    return band >= 0 && band < numBands ? slots[band] : 0;
}
inline int paramId (int slot, int component)
{
    return slot < oldBands ? slot * 3 + component
                           : newBandsParam + (slot - oldBands) * 3 + component;
}
inline int freqParam (int band) { return paramId (slotOf (band), 0); }
inline int gainParam (int band) { return paramId (slotOf (band), 1); }
inline int qParam (int band) { return paramId (slotOf (band), 2); }
constexpr int outputParam = oldBands * 3;
constexpr int hpOnParam = outputParam + 1, hpFreqParam = outputParam + 2, hpSlopeParam = outputParam + 3;
constexpr int lpOnParam = outputParam + 4, lpFreqParam = outputParam + 5, lpSlopeParam = outputParam + 6;
constexpr int lowTypeParam = lpSlopeParam + 1, lowCutSlopeParam = lpSlopeParam + 2;     // band 1: shelf / high-pass
constexpr int highTypeParam = lpSlopeParam + 3, highCutSlopeParam = lpSlopeParam + 4;   // band 15: shelf / low-pass
constexpr double minHp = 20.0, maxHp = 2000.0, minLp = 1000.0, maxLp = 20000.0;
inline int slopeOrder (double n) { return 2 * (1 + (int) std::lround (lr::clamp01 (n) * 3.0)); }   // 2, 4, 6, 8 = 12..48 dB/oct
inline int slopeDb (double n) { return 6 * slopeOrder (n); }

// ranges
constexpr double minFreq = 20.0, maxFreq = 20000.0, maxGain = 18.0, minQ = 0.3, maxQ = 10.0, minOut = -24.0, maxOut = 12.0;
inline double freqFromNorm (double n) { return minFreq * std::pow (maxFreq / minFreq, n); }
inline double freqToNorm (double hz) { return std::log (hz / minFreq) / std::log (maxFreq / minFreq); }
inline double gainFromNorm (double n) { return -maxGain + 2.0 * maxGain * n; }
inline double gainToNorm (double db) { return (db + maxGain) / (2.0 * maxGain); }
inline double qFromNorm (double n) { return minQ * std::pow (maxQ / minQ, n); }
inline double qToNorm (double q) { return std::log (q / minQ) / std::log (maxQ / minQ); }
inline double outFromNorm (double n) { return minOut + (maxOut - minOut) * n; }
inline double outToNorm (double db) { return (db - minOut) / (maxOut - minOut); }

inline double clamp01 (double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

inline const char* paramName (int id)
{
    static std::string names[numParams];
    if (names[0].empty())
    {
        for (int b = 0; b < numBands; ++b)
        {
            const std::string prefix = b == 0 ? "Low" : (b == numBands - 1 ? "High" : "B" + std::to_string (b + 1));
            const bool shelf = b == 0 || b == numBands - 1;
            names[(size_t) freqParam (b)] = prefix + " Freq";
            names[(size_t) gainParam (b)] = prefix + " Gain";
            names[(size_t) qParam (b)] = prefix + (shelf ? " Slope" : " Q");
        }
        names[(size_t) outputParam] = "Output";
        names[(size_t) hpOnParam] = "HPF On"; names[(size_t) hpFreqParam] = "HPF Freq"; names[(size_t) hpSlopeParam] = "HPF Slope";
        names[(size_t) lpOnParam] = "LPF On"; names[(size_t) lpFreqParam] = "LPF Freq"; names[(size_t) lpSlopeParam] = "LPF Slope";
        names[(size_t) lowTypeParam] = "Low Type"; names[(size_t) lowCutSlopeParam] = "Low Cut Slope";
        names[(size_t) highTypeParam] = "High Type"; names[(size_t) highCutSlopeParam] = "High Cut Slope";
    }
    return id >= 0 && id < numParams ? names[(size_t) id].c_str() : "";
}

// the defaults, normalised
inline std::array<double, numParams> defaults()
{
    // in display order, low to high: the seven original bands keep their frequencies
    const double freqs[15] = { 25, 40, 60, 90, 150, 400, 630, 1000, 1600, 2500, 4000, 6000, 8000, 12000, 16000 };
    std::array<double, numParams> p {};
    for (int b = 0; b < numBands; ++b)
    {
        const int slot = slotOf (b);
        p[(size_t) paramId (slot, 0)] = freqToNorm (freqs[b]);
        p[(size_t) paramId (slot, 1)] = gainToNorm (0.0);
        p[(size_t) paramId (slot, 2)] = qToNorm (kindOf (b) == Kind::peak ? 1.0 : 0.7);
    }
    p[outputParam] = outToNorm (0.0);
    p[hpOnParam] = 1.0;
    p[hpFreqParam] = lr::logTo (20.0, minHp, maxHp);
    p[hpSlopeParam] = 1.0 / 3.0;   // 24 dB/oct
    p[lpOnParam] = 1.0;
    p[lpFreqParam] = lr::logTo (20000.0, minLp, maxLp);
    p[lpSlopeParam] = 1.0 / 3.0;
    p[lowTypeParam] = 0.0;   // shelf
    p[lowCutSlopeParam] = 1.0 / 3.0;
    p[highTypeParam] = 0.0;
    p[highCutSlopeParam] = 1.0 / 3.0;
    return p;
}

//==============================================================================
struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

inline Coeffs design (Kind kind, double sampleRate, double freq, double gainDb, double q)
{
    freq = freq < sampleRate * 0.49 ? freq : sampleRate * 0.49;
    const double A = std::pow (10.0, gainDb / 40.0);
    const double w0 = 2.0 * 3.14159265358979323846 * freq / sampleRate;
    const double cw = std::cos (w0), sw = std::sin (w0);
    double b0, b1, b2, a0, a1, a2;
    if (kind == Kind::peak)
    {
        const double alpha = sw / (2.0 * q);
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
    }
    else
    {
        // shelf: q acts as the slope (S), clamped to where the cookbook formula stays valid
        const double S = q < 0.1 ? 0.1 : (q > 1.0 ? 1.0 : q);
        const double alpha = sw / 2.0 * std::sqrt ((A + 1 / A) * (1 / S - 1) + 2);
        const double sa = 2 * std::sqrt (A) * alpha;
        if (kind == Kind::lowShelf)
        {
            b0 = A * ((A + 1) - (A - 1) * cw + sa); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - sa);
            a0 = (A + 1) + (A - 1) * cw + sa;       a1 = -2 * ((A - 1) + (A + 1) * cw);    a2 = (A + 1) + (A - 1) * cw - sa;
        }
        else
        {
            b0 = A * ((A + 1) + (A - 1) * cw + sa); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - sa);
            a0 = (A + 1) - (A - 1) * cw + sa;       a1 = 2 * ((A - 1) - (A + 1) * cw);      a2 = (A + 1) - (A - 1) * cw - sa;
        }
    }
    return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
}

// magnitude of one band in dB at a frequency (for drawing the curve)
inline double magnitudeDb (const Coeffs& c, double freq, double sampleRate)
{
    const double w = 2.0 * 3.14159265358979323846 * freq / sampleRate;
    const double cr = std::cos (w), ci = -std::sin (w), c2r = std::cos (2 * w), c2i = -std::sin (2 * w);
    const double nr = c.b0 + c.b1 * cr + c.b2 * c2r, ni = c.b1 * ci + c.b2 * c2i;
    const double dr = 1 + c.a1 * cr + c.a2 * c2r, di = c.a1 * ci + c.a2 * c2i;
    return 10.0 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
}

//==============================================================================
class Processor
{
public:
    Processor() { params = defaults(); }

    void prepare (double rate) { sampleRate = rate > 0 ? rate : 48000.0; reset(); dirty = true; }
    void reset() { std::memset (state, 0, sizeof (state)); hp.reset(); lp.reset(); lowFilter.reset(); highFilter.reset(); }

    void setParam (int id, double normalised)
    {
        if (id < 0 || id >= numParams) return;
        params[(size_t) id] = clamp01 (normalised);
        dirty = true;
    }
    double getParam (int id) const { return id >= 0 && id < numParams ? params[(size_t) id] : 0.0; }
    const std::array<double, numParams>& all() const { return params; }

    Coeffs bandCoeffs (int b) const
    {
        return design (kindOf (b), sampleRate, freqFromNorm (params[(size_t) freqParam (b)]),
                       gainFromNorm (params[(size_t) gainParam (b)]), qFromNorm (params[(size_t) qParam (b)]));
    }

    bool hpOn() const { return true; }   // the filters are always in the path, at their own frequency
    bool lpOn() const { return true; }
    // band 1 as a high-pass, band 7 as a low-pass
    bool lowCut() const { return params[lowTypeParam] > 0.5; }
    bool highCut() const { return params[highTypeParam] > 0.5; }
    bool bandCut (int b) const { return (b == 0 && lowCut()) || (b == numBands - 1 && highCut()); }

    // whole-EQ response in dB at a frequency, including the output gain and the filters
    double responseDb (double freq) const
    {
        double db = outFromNorm (params[outputParam]);
        if (hpOn() || lpOn())
        {
            lr::Butterworth f;
            if (hpOn()) { f.set (true, sampleRate, lr::logFrom (params[hpFreqParam], minHp, maxHp), slopeOrder (params[hpSlopeParam])); db += f.magnitudeDb (freq, sampleRate); }
            if (lpOn()) { f.set (false, sampleRate, lr::logFrom (params[lpFreqParam], minLp, maxLp), slopeOrder (params[lpSlopeParam])); db += f.magnitudeDb (freq, sampleRate); }
        }
        for (int b = 0; b < numBands; ++b)
            if (bandCut (b))
            {
                lr::Butterworth f;
                const bool low = b == 0;
                f.set (low, sampleRate, freqFromNorm (params[(size_t) freqParam (b)]), slopeOrder (params[low ? lowCutSlopeParam : highCutSlopeParam]));
                db += f.magnitudeDb (freq, sampleRate);
            }
            else if (std::abs (gainFromNorm (params[(size_t) gainParam (b)])) > 0.01)
                db += magnitudeDb (bandCoeffs (b), freq, sampleRate);
        return db;
    }

    // in place; channels beyond maxChannels pass through
    void process (float* const* channels, int numChannels, int numSamples)
    {
        if (dirty)
            update();
        for (int ch = 0; ch < numChannels && ch < maxChannels; ++ch)
        {
            float* x = channels[ch];
            if (x == nullptr) continue;
            for (int b = 0; b < numBands; ++b)
            {
                if (b == 0 && lowCut()) { lowFilter.run (x, numSamples, ch); continue; }
                if (b == numBands - 1 && highCut()) { highFilter.run (x, numSamples, ch); continue; }
                if (! active[b]) continue;
                const Coeffs& c = coeffs[b];
                double z1 = state[ch][b][0], z2 = state[ch][b][1];
                for (int i = 0; i < numSamples; ++i)
                {
                    const double in = x[i];
                    const double out = c.b0 * in + z1;
                    z1 = c.b1 * in - c.a1 * out + z2;
                    z2 = c.b2 * in - c.a2 * out;
                    x[i] = (float) out;
                }
                // flush denormals
                state[ch][b][0] = std::abs (z1) < 1e-20 ? 0.0 : z1;
                state[ch][b][1] = std::abs (z2) < 1e-20 ? 0.0 : z2;
            }
            if (hpOn()) hp.run (x, numSamples, ch);
            if (lpOn()) lp.run (x, numSamples, ch);
            if (outGain != 1.0f)
                for (int i = 0; i < numSamples; ++i)
                    x[i] *= outGain;
        }
    }

    // state: "EQ7 " + version + the normalised parameters, little-endian floats
    static constexpr int stateSize = 8 + numParams * 4;
    void save (uint8_t* out) const
    {
        std::memcpy (out, "EQ7 ", 4);
        const uint32_t version = 1;
        std::memcpy (out + 4, &version, 4);
        for (int i = 0; i < numParams; ++i)
        {
            const float v = (float) params[(size_t) i];
            std::memcpy (out + 8 + i * 4, &v, 4);
        }
    }
    bool load (const uint8_t* in, int size)
    {
        if (size < 8 || std::memcmp (in, "EQ7 ", 4) != 0) return false;
        const int n = (size - 8) / 4;
        for (int i = 0; i < n && i < numParams; ++i)
        {
            float v;
            std::memcpy (&v, in + 8 + i * 4, 4);
            params[(size_t) i] = clamp01 (v);
        }
        dirty = true;
        return true;
    }

private:
    void update()
    {
        for (int b = 0; b < numBands; ++b)
        {
            // a flat band costs nothing; switching it back on starts from silence-free state
            const bool on = std::abs (gainFromNorm (params[(size_t) gainParam (b)])) > 0.01;
            if (on && ! active[b])
                for (auto& ch : state) ch[b][0] = ch[b][1] = 0.0;
            active[b] = on;
            coeffs[b] = bandCoeffs (b);
        }
        outGain = (float) std::pow (10.0, outFromNorm (params[outputParam]) / 20.0);
        // a filter switched on starts from rest
        if (hpOn() && ! wasHp) hp.reset();
        if (lpOn() && ! wasLp) lp.reset();
        wasHp = hpOn();
        wasLp = lpOn();
        if (lowCut() && ! wasLowCut) lowFilter.reset();
        if (highCut() && ! wasHighCut) highFilter.reset();
        wasLowCut = lowCut();
        wasHighCut = highCut();
        lowFilter.set (true, sampleRate, freqFromNorm (params[(size_t) freqParam (0)]), slopeOrder (params[lowCutSlopeParam]));
        highFilter.set (false, sampleRate, freqFromNorm (params[(size_t) freqParam (numBands - 1)]), slopeOrder (params[highCutSlopeParam]));
        hp.set (true, sampleRate, lr::logFrom (params[hpFreqParam], minHp, maxHp), slopeOrder (params[hpSlopeParam]));
        lp.set (false, sampleRate, lr::logFrom (params[lpFreqParam], minLp, maxLp), slopeOrder (params[lpSlopeParam]));
        dirty = false;
    }

    std::array<double, numParams> params;
    Coeffs coeffs[numBands];
    bool active[numBands] {};
    double state[maxChannels][numBands][2] {};
    double sampleRate = 48000.0;
    float outGain = 1.0f;
    bool dirty = true, wasHp = false, wasLp = false, wasLowCut = false, wasHighCut = false;
    lr::Butterworth hp, lp, lowFilter, highFilter;
};
}
