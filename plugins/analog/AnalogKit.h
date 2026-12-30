#pragma once
// Shared pieces of LiveRig's analog-style processors: a declarative parameter table (so each unit only
// lists its controls), detectors and ballistics, tube/transformer/tape saturation, delay lines and the
// meters the panels read. Plain C++, no framework.
#include "../common/LrDsp.h"
#include <atomic>
#include <vector>
#include <cstring>

namespace lr
{
//==============================================================================
// a control as the unit lists it: a range with a curve, or a list of choices
struct Param
{
    const char* name;
    const char* units;     // "dB", "ms", "s", "Hz", "%", ":1", "" ...
    double lo, hi, def;    // for choices: def is the index; lo/hi unused
    enum Curve { lin, log, choice } curve = lin;
    std::vector<const char*> choices {};
};

// Gives a unit the static interface LiveRig's built-in hosting reads (info, value, toText, fromText)
// from its table. Derived declares: static const std::vector<Param>& table();
template <class Derived>
struct Unit
{
    static const Param& p (int id) { return Derived::table()[(size_t) id]; }

    static double norm (const Param& q, double v)
    {
        if (q.curve == Param::choice)
            return q.choices.size() > 1 ? clamp01 (std::round (v) / (double) (q.choices.size() - 1)) : 0.0;
        return q.curve == Param::log ? logTo (v, q.lo, q.hi) : linTo (v, q.lo, q.hi);
    }

    static ParamInfo info (int id)
    {
        const auto& q = p (id);
        return { q.name, q.units, norm (q, q.def), q.curve == Param::choice ? (int) q.choices.size() - 1 : 0 };
    }

    static double value (int id, double n)
    {
        const auto& q = p (id);
        if (q.curve == Param::choice)
            return std::round (clamp01 (n) * (double) (q.choices.size() - 1));
        return q.curve == Param::log ? logFrom (clamp01 (n), q.lo, q.hi) : linFrom (clamp01 (n), q.lo, q.hi);
    }

    static std::string toText (int id, double n)
    {
        const auto& q = p (id);
        const double v = value (id, n);
        if (q.curve == Param::choice) return q.choices[(size_t) v];
        const std::string u = q.units;
        if (u == "dB") return fmt (std::abs (v) < 0.05 ? "%.1f dB" : "%+.1f dB", std::abs (v) < 0.05 ? 0.0 : v);
        if (u == "ms") return msText (v);
        if (u == "s")  return fmt ("%.2f s", v);
        if (u == "Hz") return hzText (v);
        if (u == "%")  return fmt ("%.0f %%", v);
        if (u == ":1") return fmt ("%.1f:1", v);
        return fmt ("%.1f", v);   // dial positions (0-10)
    }

    static double fromText (int id, double v) { return norm (p (id), v); }
};


// attack/release smoother of a level (or of a gain reduction in dB)
struct Ballistics
{
    double a = 0.0, r = 0.0, v = 0.0;
    void set (double attackMs, double releaseMs, double rate) { a = timeCoeff (attackMs, rate); r = timeCoeff (releaseMs, rate); }
    double run (double x) { v = x > v ? x + a * (v - x) : x + r * (v - x); return v; }
    void reset (double to = 0.0) { v = to; }
};

// static curve: dB above threshold to gain reduction in dB, soft knee
inline double reduction (double levelDb, double thrDb, double ratio, double kneeDb)
{
    const double over = levelDb - thrDb, slope = 1.0 - 1.0 / std::max (1.0, ratio);
    if (kneeDb > 0.0 && std::abs (over) <= kneeDb / 2.0)
    {
        const double x = over + kneeDb / 2.0;
        return slope * x * x / (2.0 * kneeDb);
    }
    return over > 0.0 ? over * slope : 0.0;
}

// RMS detector (mean square with a time constant)
struct Rms
{
    double c = 0.0, ms = 0.0;
    void set (double timeMs, double rate) { c = timeCoeff (timeMs, rate); }
    double run (double x) { ms = x * x + c * (ms - x * x); return std::sqrt (ms); }
    void reset() { ms = 0.0; }
};

//==============================================================================
// saturation

// tube triode: asymmetric soft clip (even harmonics), unity small-signal gain, DC removed by the caller's high-pass
inline double triode (double x, double drive, double bias = 0.12)
{
    if (drive <= 1e-6) return x;
    const double k = drive;
    return (std::tanh (k * (x + bias)) - std::tanh (k * bias)) / (k * (1.0 - std::tanh (k * bias) * std::tanh (k * bias)));
}
// symmetric soft clip (odd harmonics): transformers, diode bridges, tape
inline double soft (double x, double drive)
{
    if (drive <= 1e-6) return x;
    return std::tanh (drive * x) / drive;
}
// 3rd-harmonic-ish cubic shaper, smooth up to |x| = 1.5
inline double cubic (double x, double amount)
{
    x = std::clamp (x, -1.5, 1.5);
    return x - amount * x * x * x / 3.0;
}

// one-pole filters
struct OnePole
{
    double a = 0.0, z[2] {};
    void setLowPass (double hz, double rate) { a = std::exp (-2.0 * pi * std::min (hz, rate * 0.49) / rate); }
    double lp (double x, int ch) { z[ch] = x + a * (z[ch] - x); return z[ch]; }
    double hp (double x, int ch) { return x - lp (x, ch); }
    void reset() { z[0] = z[1] = 0.0; }
};

// DC blocker
struct DcBlock
{
    double x1[2] {}, y1[2] {}, R = 0.9995;
    void set (double rate) { R = 1.0 - 2.0 * pi * 8.0 / rate; }
    double run (double x, int ch) { const double y = x - x1[ch] + R * y1[ch]; x1[ch] = x; y1[ch] = y; return y; }
    void reset() { x1[0] = x1[1] = y1[0] = y1[1] = 0.0; }
};

// circular delay line with a fractional (cubic) read
struct Delay
{
    std::vector<float> buf;
    int w = 0, mask = 0;
    void setMax (int samples)
    {
        int size = 1;
        while (size < samples + 4) size <<= 1;
        buf.assign ((size_t) size, 0.0f);
        mask = size - 1;
        w = 0;
    }
    void reset() { std::fill (buf.begin(), buf.end(), 0.0f); }
    void push (double x) { buf[(size_t) w] = (float) x; w = (w + 1) & mask; }
    double tap (int d) const { return buf[(size_t) ((w - 1 - d) & mask)]; }
    double read (double d) const   // d samples behind the newest, d >= 1
    {
        const int i = (int) d;
        const double f = d - i;
        const double y0 = tap (i - 1), y1 = tap (i), y2 = tap (i + 1), y3 = tap (i + 2);
        const double c1 = 0.5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3, c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }
};

// Schroeder allpass on a delay line
struct Allpass
{
    Delay d;
    int len = 1;
    double g = 0.5;
    void set (int samples, double gain) { len = std::max (1, samples); g = gain; if ((int) d.buf.size() < len + 8) d.setMax (len + 8); }
    double run (double x)
    {
        const double v = d.tap (len - 1);
        const double in = x + g * v;
        d.push (in);
        return v - g * in;
    }
    void reset() { d.reset(); }
};

// cheap pseudo-random noise in -1..1
struct Noise
{
    uint32_t s = 22222;
    double next() { s = s * 1664525u + 1013904223u; return (double) (int32_t) s / 2147483648.0; }
};

// parameter storage every unit uses: the normalised values plus a dirty flag
template <class Derived, int N>
struct Store
{
    std::array<double, N> n = [] { std::array<double, N> a {}; for (int i = 0; i < N; ++i) a[(size_t) i] = Derived::info (i).defaultValue; return a; }();
    bool dirty = true;
    double v (int id) const { return Derived::value (id, n[(size_t) id]); }
    int choice (int id) const { return (int) Derived::value (id, n[(size_t) id]); }
};
}
