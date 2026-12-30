#pragma once
// Small DSP building blocks shared by LiveRig's plugins: RBJ biquads, Butterworth high/low-pass
// cascades (12/24/36/48 dB per octave), parameter mappings and level helpers. Plain C++.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <array>
#include <atomic>
#include <string>
#include <cstdint>
#include <type_traits>

namespace lr
{
constexpr double pi = 3.14159265358979323846;

// a parameter as a plugin describes it (the VST3 wrapper and LiveRig's built-in hosting read these)
struct ParamInfo
{
    const char* name;
    const char* units;
    double defaultValue;   // normalised
    int steps = 0;         // 0 = continuous; n = n+1 positions (switches, choices)
};

inline double clamp01 (double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
inline double gainToDb (double g) { return g > 1e-9 ? 20.0 * std::log10 (g) : -180.0; }

// mappings between a normalised 0..1 value and a range
inline double linFrom (double n, double lo, double hi) { return lo + (hi - lo) * n; }
inline double linTo (double v, double lo, double hi) { return clamp01 ((v - lo) / (hi - lo)); }
inline double logFrom (double n, double lo, double hi) { return lo * std::pow (hi / lo, n); }
inline double logTo (double v, double lo, double hi) { return clamp01 (std::log (std::max (v, lo) / lo) / std::log (hi / lo)); }

inline std::string fmt (const char* f, double v) { char t[64]; std::snprintf (t, sizeof (t), f, v); return t; }
inline std::string hzText (double hz) { return hz >= 10000.0 ? fmt ("%.1f kHz", hz / 1000.0) : hz >= 1000.0 ? fmt ("%.2f kHz", hz / 1000.0) : fmt ("%.0f Hz", hz); }
inline std::string dbText (double db) { return db <= -79.95 ? std::string ("-inf dB") : fmt ("%+.1f dB", db); }
inline std::string msText (double ms) { return ms < 10.0 ? fmt ("%.2f ms", ms) : fmt ("%.0f ms", ms); }

// a plugin's saved state: version 1 unless the DSP class says otherwise (static constexpr uint32_t stateVersion), and
// a state saved by an older version is passed through its migrate (int id, double normalised, uint32_t from) -- e.g.
// a range that grew, so an old setting keeps its value in dB
template <class T, class = void> struct StateVersion { static constexpr uint32_t value = 1; };
template <class T> struct StateVersion<T, std::void_t<decltype (T::stateVersion)>> { static constexpr uint32_t value = T::stateVersion; };
template <class T, class = void> struct HasMigrate : std::false_type {};
template <class T> struct HasMigrate<T, std::void_t<decltype (T::migrate (0, 0.0, 1u))>> : std::true_type {};
template <class T> double loadedValue (int id, double n, uint32_t from)
{
    if constexpr (HasMigrate<T>::value) { if (from < StateVersion<T>::value) return T::migrate (id, n, from); }
    return n;
}

// what a panel shows: gain reduction and output level in dB, written by the audio thread
struct Meters
{
    std::atomic<float> gr { 0.0f }, out { -100.0f }, in { -100.0f };

    // the output's latest samples (left and right averaged), for a panel's spectrum (RTA): the audio thread writes
    // them round a ring, the panel reads the last scopeSize; scopeAt counts every sample written
    static constexpr int scopeSize = 4096;
    std::array<std::atomic<float>, scopeSize> scope {};
    std::atomic<uint32_t> scopeAt { 0 };
    void pushScope (const float* const* io, int channels, int n)
    {
        uint32_t at = scopeAt.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i, ++at)
            scope[at % (uint32_t) scopeSize].store (channels > 1 ? 0.5f * (io[0][i] + io[1][i]) : io[0][i], std::memory_order_relaxed);
        scopeAt.store (at, std::memory_order_release);
    }

    // notches a plugin has placed (DeFeedback), marked on the RTA: frequency and depth in dB
    static constexpr int maxNotches = 24;
    std::array<std::atomic<float>, maxNotches> notchHz {}, notchDb {};
    std::atomic<int> notchCount { 0 };
};

// peak follower on a block, for the output/input meters
inline float blockPeakDb (const float* const* io, int channels, int n)
{
    float m = 0.0f;
    for (int ch = 0; ch < channels && ch < 2; ++ch)
        for (int i = 0; i < n; ++i) m = std::max (m, std::abs (io[ch][i]));
    return (float) gainToDb (m);
}

// one-pole smoothing coefficient for a time constant
inline double timeCoeff (double ms, double rate) { return ms <= 0.0 ? 0.0 : std::exp (-1.0 / (ms * 0.001 * rate)); }

//==============================================================================
struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

enum class Shape { peak, lowShelf, highShelf, lowPass, highPass };

inline Coeffs design (Shape s, double rate, double freq, double gainDb, double q)
{
    freq = std::min (freq, rate * 0.49);
    const double A = std::pow (10.0, gainDb / 40.0), w0 = 2.0 * pi * freq / rate, cw = std::cos (w0), sw = std::sin (w0);
    double b0, b1, b2, a0, a1, a2;
    switch (s)
    {
        case Shape::peak:
        {
            const double alpha = sw / (2.0 * q);
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A; a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        }
        case Shape::lowPass:
        case Shape::highPass:
        {
            const double alpha = sw / (2.0 * q);
            const double k = s == Shape::lowPass ? (1 - cw) / 2 : (1 + cw) / 2;
            b0 = k; b1 = s == Shape::lowPass ? 1 - cw : -(1 + cw); b2 = k;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        }
        default:
        {
            const double S = std::clamp (q, 0.1, 1.0);
            const double alpha = sw / 2.0 * std::sqrt ((A + 1 / A) * (1 / S - 1) + 2), sa = 2 * std::sqrt (A) * alpha;
            if (s == Shape::lowShelf)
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
    }
    return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
}

// magnitude of a biquad in dB at a frequency
inline double magnitudeDb (const Coeffs& c, double freq, double rate)
{
    const double w = 2.0 * pi * freq / rate;
    const double cr = std::cos (w), ci = -std::sin (w), c2r = std::cos (2 * w), c2i = -std::sin (2 * w);
    const double nr = c.b0 + c.b1 * cr + c.b2 * c2r, ni = c.b1 * ci + c.b2 * c2i;
    const double dr = 1 + c.a1 * cr + c.a2 * c2r, di = c.a1 * ci + c.a2 * c2i;
    return 10.0 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
}

// transposed direct form II, per channel state
struct Biquad
{
    Coeffs c;
    double z1[2] {}, z2[2] {};
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0; }
    void run (float* x, int n, int ch)
    {
        double a = z1[ch], b = z2[ch];
        for (int i = 0; i < n; ++i)
        {
            const double in = x[i], out = c.b0 * in + a;
            a = c.b1 * in - c.a1 * out + b;
            b = c.b2 * in - c.a2 * out;
            x[i] = (float) out;
        }
        z1[ch] = std::abs (a) < 1e-20 ? 0.0 : a;
        z2[ch] = std::abs (b) < 1e-20 ? 0.0 : b;
    }
    double tick (double in, int ch)
    {
        const double out = c.b0 * in + z1[ch];
        z1[ch] = c.b1 * in - c.a1 * out + z2[ch];
        z2[ch] = c.b2 * in - c.a2 * out;
        return out;
    }
};

// Butterworth high- or low-pass of order 2, 4, 6 or 8 (12/24/36/48 dB per octave) as cascaded biquads
struct Butterworth
{
    Biquad stage[4];
    int stages = 1;
    void set (bool highPass, double rate, double freq, int order)
    {
        stages = std::clamp (order / 2, 1, 4);
        const int N = stages * 2;
        for (int k = 0; k < stages; ++k)
        {
            const double q = 1.0 / (2.0 * std::cos ((2.0 * k + 1.0) * pi / (2.0 * N)));
            stage[k].c = design (highPass ? Shape::highPass : Shape::lowPass, rate, freq, 0.0, q);
        }
    }
    void reset() { for (auto& s : stage) s.reset(); }
    void run (float* x, int n, int ch) { for (int k = 0; k < stages; ++k) stage[k].run (x, n, ch); }
    double tick (double in, int ch) { for (int k = 0; k < stages; ++k) in = stage[k].tick (in, ch); return in; }
    double magnitudeDb (double freq, double rate) const
    {
        double db = 0.0;
        for (int k = 0; k < stages; ++k) db += lr::magnitudeDb (stage[k].c, freq, rate);
        return db;
    }
};
}
